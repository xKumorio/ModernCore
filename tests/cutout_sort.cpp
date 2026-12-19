// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/cutout_sort.h"

#include <stdio.h>

#include <algorithm>
#include <numeric>
#include <vector>

using namespace mc::gfx;

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

struct Ref {
	float    distSq;
	uint32_t sortOrder;
	uint32_t id;
};

uint32_t NextRand(uint32_t &s)
{
	s = s * 1664525u + 1013904223u;
	return s >> 8;
}

uint64_t KeyOf(const Ref &r)
{
	return BackToFrontKey(r.distSq, r.sortOrder);
}

// Reference implementation: the documented order (distance descending, sortOrder ascending) with the
// same stability the callers relied on, implemented with a plain comparison sort.
std::vector<uint32_t> ReferenceOrder(const std::vector<Ref> &refs)
{
	std::vector<uint32_t> idx(refs.size());
	std::iota(idx.begin(), idx.end(), 0u);
	std::stable_sort(idx.begin(), idx.end(), [&](uint32_t a, uint32_t b) {
		if (refs[a].distSq != refs[b].distSq) return refs[a].distSq > refs[b].distSq;
		return refs[a].sortOrder < refs[b].sortOrder;
	});
	std::vector<uint32_t> ids(refs.size());
	for (size_t i = 0; i < refs.size(); ++i) ids[i] = refs[idx[i]].id;
	return ids;
}

std::vector<uint32_t> RadixOrder(const std::vector<Ref> &refs)
{
	BackToFrontScratch    scratch;
	std::vector<uint32_t> order;
	SortBackToFrontOrder(refs, KeyOf, scratch, order);
	std::vector<uint32_t> ids(order.size());
	for (size_t i = 0; i < order.size(); ++i) ids[i] = refs[order[i]].id;
	return ids;
}

std::vector<Ref> MakeRefs(size_t n, uint32_t seed, uint32_t distChoices, uint32_t orderChoices)
{
	std::vector<Ref> refs(n);
	uint32_t rng = seed;
	for (size_t i = 0; i < n; ++i) {
		// Coarse buckets force plenty of exact ties on both key components.
		const float d = static_cast<float>(NextRand(rng) % distChoices) * 0.25f;
		refs[i] = { d, NextRand(rng) % orderChoices, static_cast<uint32_t>(i) };
	}
	return refs;
}

} // namespace

int main()
{
	// --- the monotone map keeps float order ------------------------------------------------------
	{
		const float samples[] = { -1.0e30f, -100.0f, -1.5f, -0.0f, 0.0f, 1e-6f, 1.5f, 100.0f, 1.0e30f };
		bool monotone = true;
		for (size_t i = 1; i < sizeof(samples) / sizeof(samples[0]); ++i)
			if (!(FloatSortBits(samples[i - 1]) <= FloatSortBits(samples[i]))) monotone = false;
		Check(monotone, "FloatSortBits is monotone across zero and both signs");
		Check(BackToFrontKey(100.0f, 0u) < BackToFrontKey(4.0f, 0u), "a nearer ref sorts after a farther one");
		Check(BackToFrontKey(4.0f, 1u) < BackToFrontKey(4.0f, 2u), "equal distance keeps sortOrder ascending");
	}

	// --- degenerate sizes ------------------------------------------------------------------------
	{
		std::vector<Ref> empty;
		Check(RadixOrder(empty).empty(), "empty input stays empty");

		const std::vector<Ref> one = { { 4.0f, 7u, 0u } };
		Check(RadixOrder(one) == std::vector<uint32_t>{ 0u }, "single ref is returned unchanged");

		const std::vector<Ref> pair = { { 4.0f, 7u, 0u }, { 9.0f, 7u, 1u } };
		Check(RadixOrder(pair) == std::vector<uint32_t>{ 1u, 0u }, "the farther of two refs comes first");
	}

	// --- exact ties keep the original order (stable) ---------------------------------------------
	{
		const std::vector<Ref> tied = { { 2.0f, 5u, 0u }, { 2.0f, 5u, 1u }, { 2.0f, 5u, 2u }, { 2.0f, 5u, 3u } };
		Check(RadixOrder(tied) == std::vector<uint32_t>{ 0u, 1u, 2u, 3u }, "identical keys preserve input order");
	}

	// --- both code paths agree with the reference order ------------------------------------------
	{
		const size_t sizes[] = { 2u, 17u, 511u, 512u, 513u, 1000u, 5000u, 20000u };
		bool allOk = true;
		for (size_t n : sizes) {
			for (uint32_t seed = 1u; seed <= 3u; ++seed) {
				const std::vector<Ref> refs = MakeRefs(n, seed * 7919u, 64u, 32u);
				if (RadixOrder(refs) != ReferenceOrder(refs)) {
					allOk = false;
					printf("  mismatch at n=%u seed=%u\n", static_cast<unsigned>(n), seed);
				}
			}
		}
		Check(allOk, "radix order matches the reference comparator for every size and seed");
	}

	// --- heavy duplicates + negative/zero distances ----------------------------------------------
	{
		bool ok = true;
		for (uint32_t seed = 1u; seed <= 8u; ++seed) {
			std::vector<Ref> refs = MakeRefs(4096u, seed * 104729u, 3u, 2u);
			uint32_t rng = seed;
			for (size_t i = 0; i < refs.size(); i += 7u) refs[i].distSq = -0.0f - static_cast<float>(NextRand(rng) % 5u);
			if (RadixOrder(refs) != ReferenceOrder(refs)) ok = false;
		}
		Check(ok, "three-distance / two-order ties with negative distances still match");
	}

	// --- the result is always a permutation ------------------------------------------------------
	{
		const std::vector<Ref> refs = MakeRefs(8000u, 424242u, 128u, 64u);
		const std::vector<uint32_t> ids = RadixOrder(refs);
		std::vector<uint32_t> sorted = ids;
		std::sort(sorted.begin(), sorted.end());
		bool permutation = sorted.size() == refs.size();
		for (size_t i = 0; permutation && i < sorted.size(); ++i)
			if (sorted[i] != static_cast<uint32_t>(i)) permutation = false;
		Check(permutation, "every ref appears exactly once");
		Check(ids.size() == refs.size(), "output size matches the input");
	}

	if (g_failures) {
		printf("cutout sort: %d failure(s)\n", g_failures);
		return 1;
	}
	printf("Cutout sort: radix order matches the distance-descending, sortOrder-ascending reference\n");
	return 0;
}
