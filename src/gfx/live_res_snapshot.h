// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace mc::gfx {

constexpr uint32_t kTexRebuildFlushInterval      = 64u;
constexpr uint32_t kTexRebuildDrainInterval      = 256u;
constexpr uint32_t kTexRebuildDrainIntervalLowVa = 128u;
constexpr uint64_t kTexRebuildFlushBytes         = 16ull * 1024ull * 1024ull;
constexpr uint64_t kTexRebuildDrainBytes         = 64ull * 1024ull * 1024ull;
constexpr uint64_t kTexRebuildDrainBytesLowVa    = 32ull * 1024ull * 1024ull;
constexpr uint32_t kTexRebuildLowVaThresholdMb   = 400u;
constexpr uint32_t kTexRebuildMaxFailStreak      = 8u;

enum class TexRebuildPaceAction : uint8_t {
	None  = 0,
	Flush = 1,
	Drain = 2,
};

// Bounds both texture count and uploaded bytes between GPU drains + DXGI trims during
// post-TDR resource rebuild so large 1K/2K textures cannot flood shared GPU memory into a
// second 0x887A0020 driver reset (#319).
constexpr TexRebuildPaceAction EvaluateTexRebuildPace(uint32_t doneSinceFlush, uint64_t bytesSinceFlush,
                                                      uint32_t doneSinceDrain, uint64_t bytesSinceDrain,
                                                      uint32_t freeVaMb) noexcept
{
	const bool lowVa = (freeVaMb > 0u && freeVaMb < kTexRebuildLowVaThresholdMb);
	const uint32_t drainCount = lowVa ? kTexRebuildDrainIntervalLowVa : kTexRebuildDrainInterval;
	const uint64_t drainBytes = lowVa ? kTexRebuildDrainBytesLowVa : kTexRebuildDrainBytes;
	if (doneSinceDrain >= drainCount || bytesSinceDrain >= drainBytes)
		return TexRebuildPaceAction::Drain;
	if (doneSinceFlush >= kTexRebuildFlushInterval || bytesSinceFlush >= kTexRebuildFlushBytes)
		return TexRebuildPaceAction::Flush;
	return TexRebuildPaceAction::None;
}

// Acquires an SRWLOCK exclusively inside a pure SEH __try/__finally frame (zero C++ destructors
// in scope) so an exception (such as OOM 0xE06D7363 under /EHs-c-) can never leak the lock.
inline void RunSrwExclusiveSehSafe(SRWLOCK *lock, void (*fn)(void *), void *ctx)
{
	if (!lock || !fn) return;
	AcquireSRWLockExclusive(lock);
	__try {
		fn(ctx);
	} __finally {
		ReleaseSRWLockExclusive(lock);
	}
}

// Non-throwing pointer buffer backed by HeapAlloc so device-loss snapshots under low 32-bit VA
// never raise C++ std::bad_alloc (0xE06D7363) while holding m_liveResLock.
template <typename T>
struct LivePtrArray {
	T     **items = nullptr;
	size_t  count = 0u;

	LivePtrArray() = default;
	~LivePtrArray() { Free(); }
	LivePtrArray(const LivePtrArray &) = delete;
	LivePtrArray &operator=(const LivePtrArray &) = delete;

	void Free() noexcept
	{
		if (items) {
			HeapFree(GetProcessHeap(), 0, items);
			items = nullptr;
		}
		count = 0u;
	}

	template <typename Set>
	void SnapshotFrom(const Set &src, bool clearSrc = false) noexcept
	{
		Free();
		const size_t n = src.size();
		if (n == 0u) return;
		if (n > (SIZE_MAX / sizeof(T *))) return;
		auto *buf = static_cast<T **>(HeapAlloc(GetProcessHeap(), 0, n * sizeof(T *)));
		if (!buf) return;
		size_t idx = 0u;
		for (T *p : src) {
			if (p && idx < n) {
				p->AddRefPrivate();
				buf[idx++] = p;
			}
		}
		items = buf;
		count = idx;
		if (clearSrc) const_cast<Set &>(src).clear();
	}

	void ReleaseAll() noexcept
	{
		for (size_t i = 0u; i < count; ++i) {
			if (items[i]) items[i]->ReleasePrivate();
		}
		Free();
	}

	T **begin() const noexcept { return items; }
	T **end()   const noexcept { return items + count; }
	bool empty() const noexcept { return count == 0u; }
	size_t size() const noexcept { return count; }
};

inline bool ShouldAbortDeviceLossRebuild(HRESULT removedReason, uint32_t consecutiveFails) noexcept
{
	return FAILED(removedReason) || consecutiveFails >= kTexRebuildMaxFailStreak;
}

inline bool IsFseDeviceLossSource(const char *source) noexcept
{
	if (!source) return false;
	return strcmp(source, "YieldFSE") == 0 ||
	       strcmp(source, "EnterFSE") == 0 ||
	       strcmp(source, "ExitFSE") == 0 ||
	       strcmp(source, "VsyncExitFSE") == 0;
}

} // namespace mc::gfx
