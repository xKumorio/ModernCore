// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// A load screen can create thousands of textures inside one tick. A 1.4 log shows 2041 creations and
// 126.7 ms in one frame, and the peak line only names the single slowest one, which does not say whether
// these were 2041 copies of one descriptor (a model's texture set, cacheable) or 2041 different ones
// (genuine streaming). This keeps the most frequent descriptor so the log answers that question.
// SimThread-only, like the counters it lives next to: no atomics.
struct TexCreateKind {
	uint32_t width = 0, height = 0, format = 0, mips = 0, count = 0;
};

struct TexCreateBurst {
	static constexpr unsigned kSlots = 8;
	TexCreateKind slot[kSlots]{};
	uint32_t kinds = 0;     // descriptors tracked this tick
	uint32_t total = 0;     // creations this tick
	uint32_t untracked = 0; // creations of descriptors that the fixed table could not hold

	void Add(uint32_t w, uint32_t h, uint32_t fmt, uint32_t mips)
	{
		++total;
		for (unsigned i = 0; i < kSlots; ++i) {
			TexCreateKind &k = slot[i];
			if (k.count && k.width == w && k.height == h && k.format == fmt && k.mips == mips) {
				++k.count;
				return;
			}
		}
		for (unsigned i = 0; i < kSlots; ++i) {
			if (!slot[i].count) {
				slot[i] = TexCreateKind{w, h, fmt, mips, 1};
				++kinds;
				return;
			}
		}
		++untracked;
	}

	void Reset() { *this = TexCreateBurst{}; }

	// Most frequent descriptor. False when nothing was created, so the caller can omit the field.
	bool Top(TexCreateKind &out) const
	{
		const TexCreateKind *best = nullptr;
		for (unsigned i = 0; i < kSlots; ++i)
			if (slot[i].count && (!best || slot[i].count > best->count)) best = &slot[i];
		if (!best) return false;
		out = *best;
		return true;
	}
};

} // namespace mc
