// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <Windows.h>
#include <atomic>
#include <utility>
#include <vector>

namespace mc::gfx {

inline constexpr size_t kMidFrameUploadBytes = 32u * 1024u * 1024u;

// Scales the command-arena flush watermark down under 32-bit VA pressure so a single
// streaming burst cannot hold 32 MB of arena RAM when <260 MB VA remains (#319).
constexpr size_t ComputeMidFrameArenaWatermarkBytes(uint32_t freeVaMb, bool canPreserve,
                                                    uint32_t critVaMb, uint32_t softVaMb) noexcept
{
	if (freeVaMb > 0u && freeVaMb < critVaMb)
		return canPreserve ? (2u * 1024u * 1024u) : (4u * 1024u * 1024u);
	if (freeVaMb > 0u && freeVaMb < softVaMb)
		return canPreserve ? (4u * 1024u * 1024u) : (12u * 1024u * 1024u);
	return canPreserve ? (8u * 1024u * 1024u) : kMidFrameUploadBytes;
}

template<class Op>
class AsyncUploadQueue {
public:
	bool HasPending() const { return m_hasPending.load(std::memory_order_relaxed); }

	bool Push(Op &&op, size_t textureBytes = 0)
	{
		bool accepted = false;
		AcquireSRWLockExclusive(&m_lock);
		// MSVC's runtime flags do not unwind C++ guards on an SEH fault.
		__try {
			// When recording stalls, do not buffer more than one additional mid-frame flush.
			if (m_retryActive && textureBytes && (m_pendingBytes >= kMidFrameUploadBytes ||
			    textureBytes > kMidFrameUploadBytes - m_pendingBytes ||
			    sizeof(Op) > kMidFrameUploadBytes - m_pendingBytes - textureBytes))
				__leave;
			m_pending.push_back(std::move(op));
			m_pendingBytes += sizeof(Op) + textureBytes;
			m_hasPending.store(true, std::memory_order_release);
			accepted = true;
		} __finally {
			ReleaseSRWLockExclusive(&m_lock);
		}
		return accepted;
	}

	template<class Owner>
	bool PushRetainingOwner(Op &&op, Owner &owner, size_t textureBytes = 0)
	{
		owner.AddRefPrivate();
		bool accepted = false;
		// The consumer owns the reference only after the insertion succeeds.
		__try {
			accepted = Push(std::move(op), textureBytes);
		} __finally {
			if (!accepted) owner.ReleasePrivate();
		}
		return accepted;
	}

	std::vector<Op> Take(bool *retried = nullptr, bool allowRetry = true)
	{
		std::vector<Op> batch;
		AcquireSRWLockExclusive(&m_lock);
		if (retried) *retried = !m_retry.empty();
		if (!m_retry.empty()) {
			if (allowRetry) {
				batch.swap(m_retry);
				m_hasPending.store(!m_pending.empty(), std::memory_order_release);
			}
		} else if (!m_pending.empty()) {
			batch.swap(m_pending);
			m_pending.swap(m_spare);
			m_pendingBytes = 0;
			m_hasPending.store(false, std::memory_order_release);
		}
		ReleaseSRWLockExclusive(&m_lock);
		return batch;
	}

	// A failed consumer holds the entire suffix ahead of newer producer writes without allocating.
	void Retry(std::vector<Op> &batch)
	{
		AcquireSRWLockExclusive(&m_lock);
		batch.swap(m_retry);
		m_retryActive = true;
		m_hasPending.store(true, std::memory_order_release);
		ReleaseSRWLockExclusive(&m_lock);
	}

	void Recycle(std::vector<Op> &batch, bool recovered = false)
	{
		// Destroy payloads outside the producer lock, and keep storage for the next handoff.
		batch.clear();
		AcquireSRWLockExclusive(&m_lock);
		if (recovered) m_retryActive = false;
		if (batch.capacity() > m_spare.capacity()) batch.swap(m_spare);
		ReleaseSRWLockExclusive(&m_lock);
	}

private:
	SRWLOCK m_lock = SRWLOCK_INIT; // Leaf lock, shared by upload producers and batch consumers.
	std::atomic<bool> m_hasPending{false}; // [Atomic: Producer->Consumer]
	size_t m_pendingBytes = 0; // [Producer/Consumer: m_lock]
	bool m_retryActive = false; // [Producer/Consumer: m_lock] Includes a retry executing outside the lock.
	std::vector<Op> m_retry; // [Consumer: m_lock]
	std::vector<Op> m_pending; // [Producer/Consumer: m_lock]
	std::vector<Op> m_spare; // [Consumer: m_lock]
};

} // namespace mc::gfx
