// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdint.h>

namespace mc {

struct RecentLoadSum {
	uint32_t creates = 0, createUs = 0, readbacks = 0, worstTickMs = 0;
};

// Work of the last seconds, kept for the moment the driver resets.
// [Atomic: SimThread->Any] A reader racing with a new second may miss one tick, which a log line can afford.
class RecentLoad {
public:
	static constexpr uint32_t kSeconds = 8u;

	void Add(uint32_t nowMs, uint32_t creates, uint32_t createUs, uint32_t readbacks, uint32_t tickMs)
	{
		const uint32_t second = nowMs / 1000u;
		Bucket &b = m_buckets[second % kSeconds];
		if (b.second.load(std::memory_order_relaxed) != second) {
			b.creates.store(0u, std::memory_order_relaxed);
			b.createUs.store(0u, std::memory_order_relaxed);
			b.readbacks.store(0u, std::memory_order_relaxed);
			b.worstTickMs.store(0u, std::memory_order_relaxed);
			b.second.store(second, std::memory_order_release);
		}
		// Single-writer (SimThread): avoid 3x lock xadd per tick on steady-state frames.
		if (creates)   b.creates.store(b.creates.load(std::memory_order_relaxed) + creates, std::memory_order_relaxed);
		if (createUs)  b.createUs.store(b.createUs.load(std::memory_order_relaxed) + createUs, std::memory_order_relaxed);
		if (readbacks) b.readbacks.store(b.readbacks.load(std::memory_order_relaxed) + readbacks, std::memory_order_relaxed);
		if (tickMs > b.worstTickMs.load(std::memory_order_relaxed)) b.worstTickMs.store(tickMs, std::memory_order_relaxed);
	}

	// The current second and the ones before it.
	RecentLoadSum Sum(uint32_t nowMs, uint32_t seconds) const
	{
		RecentLoadSum sum{};
		const uint32_t second = nowMs / 1000u;
		for (const Bucket &b : m_buckets) {
			if (second - b.second.load(std::memory_order_acquire) >= seconds) continue;
			sum.creates += b.creates.load(std::memory_order_relaxed);
			sum.createUs += b.createUs.load(std::memory_order_relaxed);
			sum.readbacks += b.readbacks.load(std::memory_order_relaxed);
			const uint32_t worst = b.worstTickMs.load(std::memory_order_relaxed);
			if (worst > sum.worstTickMs) sum.worstTickMs = worst;
		}
		return sum;
	}

private:
	struct Bucket {
		std::atomic<uint32_t> second{ 0u }, creates{ 0u }, createUs{ 0u }, readbacks{ 0u }, worstTickMs{ 0u };
	};
	Bucket m_buckets[kSeconds];
};

inline RecentLoad g_recentLoad;

} // namespace mc
