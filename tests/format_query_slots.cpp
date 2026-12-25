// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/format_query_slots.h"
#include <cstdio>

using mc::gfx::FormatQueryKey;
using mc::gfx::FormatQuerySlots;

// Two keys that really land in the same hash index, so the test exercises the collision path.
static bool FindCollidingPair(const FormatQueryKey &base, FormatQueryKey &first, FormatQueryKey &second)
{
	const uint32_t want = FormatQuerySlots::SlotOf(base);
	first = base;
	for (uint32_t fmt = 0u; fmt < 4096u; ++fmt) {
		FormatQueryKey probe = base;
		probe.checkFmt = fmt;
		if (probe == base) continue;
		if (FormatQuerySlots::SlotOf(probe) != want) continue;
		second = probe;
		return true;
	}
	return false;
}

int main()
{
	bool ok = true;
	FormatQuerySlots slots;
	int32_t hr = 0;

	const FormatQueryKey base{ 0u, 1u, 21u, 0u, 3u, 21u }; // adapter/devType/adapterFmt/usage/rType/checkFmt
	hr = 7;
	if (slots.Find(base, hr)) ok = false;
	if (hr != 7) ok = false; // a miss leaves the caller's value untouched

	slots.Insert(base, 0);
	if (!slots.Find(base, hr) || hr != 0) ok = false;

	// Every argument is part of the key.
	const FormatQueryKey differs[] = {
		{ 1u, 1u, 21u, 0u, 3u, 21u },
		{ 0u, 2u, 21u, 0u, 3u, 21u },
		{ 0u, 1u, 22u, 0u, 3u, 21u },
		{ 0u, 1u, 21u, 1u, 3u, 21u },
		{ 0u, 1u, 21u, 0u, 4u, 21u },
		{ 0u, 1u, 21u, 0u, 3u, 22u },
	};
	for (const auto &k : differs)
		if (slots.Find(k, hr)) ok = false;

	// The pattern that used to thrash: two keys on one index, queried alternately.
	FormatQueryKey a{}, b{};
	if (!FindCollidingPair(base, a, b)) {
		std::printf("format_query_slots: no colliding pair found\n");
		return 1;
	}
	FormatQuerySlots alt;
	alt.Insert(a, 11);
	alt.Insert(b, 22);
	for (int i = 0; i < 8; ++i) {
		int32_t v = 0;
		if (!alt.Find(a, v) || v != 11) ok = false;
		if (!alt.Find(b, v) || v != 22) ok = false;
		alt.Insert(a, 11); // re-inserting a hot key must not evict its neighbour
		alt.Insert(b, 22);
	}

	// A third colliding key is cached on its own turn (round-robin), and one of the hot keys survives.
	FormatQueryKey c = b;
	c.adapterFmt = b.adapterFmt + 1u;
	alt.Insert(c, 33);
	int32_t v = 0;
	if (!alt.Find(c, v) || v != 33) ok = false;

	// Clear() drops every way and index.
	slots.Clear();
	if (slots.Find(base, hr)) ok = false;

	if (!ok) { std::printf("format_query_slots: FAIL\n"); return 1; }
	std::printf("format_query_slots: OK\n");
	return 0;
}
