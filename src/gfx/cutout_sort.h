// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

// Back-to-front ref ordering for the transparent and alpha-cutout passes.
//
// Both passes sort draw refs by (distance to camera, descending) with `sortOrder` as the tie-break.
// The comparator form is indirection bound on big scenes: every comparison chases refs[] through
// memory, which is why the cutout pass moved `sortOrder` into the key. What remains is the sort
// algorithm itself - O(n log n) branchy comparisons on scenes that carry thousands of refs every
// frame, even though the key is a plain integer pair.
//
// SortRefsBackToFront() packs the reference into one 64-bit key and runs a stable LSD radix sort:
//   high 32 bits - bit-inverted monotone distance bits, so "larger key" == "closer to the camera"
//   low  32 bits - the ref's sortOrder, so distant ties keep the scene's original ordering
// The result is byte-for-byte the same order the comparison sort produced, without the branches.

#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <vector>

namespace mc::gfx {

// Monotone float -> uint32 map: a > b  <=>  FloatSortBits(a) > FloatSortBits(b) for non-NaN inputs.
// Positive floats get the sign bit set, negative floats are fully inverted (IEEE-754 magnitudes are
// ordered, only the sign split needs fixing).
inline uint32_t FloatSortBits(float f)
{
	uint32_t b = 0u;
	memcpy(&b, &f, sizeof(b));
	// -0.0f compares equal to 0.0f, so both must land on the same key or the sort would invent an
	// ordering the game's distance comparison never had.
	if (b == 0x80000000u) b = 0u;
	return (b & 0x80000000u) ? ~b : (b | 0x80000000u);
}

// Strictly increasing distance means "farther away", and the pass draws far-to-near, so the packed
// key inverts the distance part: sorting ascending ends up ordering near-to-far as descending.
inline uint64_t BackToFrontKey(float distSq, uint32_t sortOrder)
{
	// Invert in 32-bit and widen afterwards: `~` on an expression that is then widened trips MSVC
	// C4319 ("zero extending uint32_t to uint64_t"), which /WX turns into an error.
	const uint32_t invDist = ~FloatSortBits(distSq);
	return (static_cast<uint64_t>(invDist) << 32) | static_cast<uint64_t>(sortOrder);
}

// Below this many refs the radix passes cost more than a comparison sort of an already packed key.
constexpr size_t kRadixSortMinCount = 512u;

// Stable LSD radix sort of `order` (indices into the caller's key array) by a 64-bit key.
// `keys` is read, `order` is written; `scratch` is reused as the ping-pong buffer.
inline void RadixSort64(const uint64_t *keys, uint32_t *order, uint32_t *scratch, size_t n)
{
	if (n <= 1u) return;
	for (uint32_t i = 0; i < n; ++i) order[i] = i;

	uint32_t *src = order;
	uint32_t *dst = scratch;
	for (uint32_t shift = 0; shift < 64u; shift += 8u) {
		uint32_t counts[257] = {};
		for (size_t i = 0; i < n; ++i) ++counts[((keys[src[i]] >> shift) & 0xFFu) + 1u];
		// A single bucket at this digit means the pass cannot change the order: skip the scatter.
		if (counts[((keys[src[0]] >> shift) & 0xFFu) + 1u] == n) continue;
		for (uint32_t b = 0; b < 256u; ++b) counts[b + 1u] += counts[b];
		for (size_t i = 0; i < n; ++i) {
			const uint32_t idx = src[i];
			dst[counts[(keys[idx] >> shift) & 0xFFu]++] = idx;
		}
		uint32_t *t = src; src = dst; dst = t;
	}
	if (src != order)
		memcpy(order, src, n * sizeof(uint32_t));
}

// Reusable scratch for one sort call site (thread-local at the call site, never shared across threads).
struct BackToFrontScratch {
	std::vector<uint64_t> keys;
	std::vector<uint32_t> order;
	std::vector<uint32_t> ping;
};

// Fills `outOrder` with indices into `items`, ordered far-to-near by the packed key from `keyOf`.
// `items` is only read; the caller permutes with outOrder (or writes the order straight into a batch).
template <typename T, typename KeyFn>
void SortBackToFrontOrder(const std::vector<T> &items, KeyFn keyOf, BackToFrontScratch &scratch,
                          std::vector<uint32_t> &outOrder)
{
	const size_t n = items.size();
	outOrder.resize(n);
	if (n <= 1u) {
		if (n == 1u) outOrder[0] = 0u;
		return;
	}
	scratch.keys.resize(n);
	for (size_t i = 0; i < n; ++i) scratch.keys[i] = keyOf(items[i]);

	outOrder.resize(n);
	for (size_t i = 0; i < n; ++i) outOrder[i] = static_cast<uint32_t>(i);
	if (n < kRadixSortMinCount) {
		// Stable, so both paths return the identical order for exact key ties.
		std::stable_sort(outOrder.begin(), outOrder.end(),
		                 [&](uint32_t a, uint32_t b) { return scratch.keys[a] < scratch.keys[b]; });
		return;
	}
	scratch.ping.resize(n);
	RadixSort64(scratch.keys.data(), outOrder.data(), scratch.ping.data(), n);
}

} // namespace mc::gfx
