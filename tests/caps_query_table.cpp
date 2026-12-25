// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/caps_query_table.h"
#include <cstdio>

using mc::gfx::CapsQueryKey;
using mc::gfx::CapsQueryResult;
using mc::gfx::CapsQueryTable;

int main()
{
	bool ok = true;
	CapsQueryTable t;
	CapsQueryResult out{};

	// A key that was never inserted is a miss, so the caller asks d3d9.dll exactly once.
	if (t.Find({ 1u, 2u, 3u, 4u, 5u, 6u }, out)) ok = false;

	const CapsQueryKey msKey{ 0u, 0u, 1u, 21u, 1u, 8u };   // CheckDeviceMultiSampleType: adapter/devType/fmt/windowed/msType
	t.Insert(msKey, { 0, 7u });
	if (!t.Find(msKey, out) || out.hr != 0 || out.quality != 7u) ok = false;

	// Every argument must take part in the key: changing any single field asks a different question.
	const CapsQueryKey differs[] = {
		{ 1u, 0u, 1u, 21u, 1u, 8u },  // other query kind
		{ 0u, 1u, 1u, 21u, 1u, 8u },  // other adapter
		{ 0u, 0u, 2u, 21u, 1u, 8u },  // other device type
		{ 0u, 0u, 1u, 22u, 1u, 8u },  // other surface format
		{ 0u, 0u, 1u, 21u, 0u, 8u },  // fullscreen instead of windowed
		{ 0u, 0u, 1u, 21u, 1u, 16u }, // other multisample type
	};
	for (const auto &k : differs)
		if (t.Find(k, out)) ok = false;

	// A failed query is cached too (the device cannot gain a capability while it is alive).
	const CapsQueryKey convKey{ 1u, 0u, 1u, 21u, 22u, 0u };
	t.Insert(convKey, { static_cast<int32_t>(0x8876086Cu), 0u });
	CapsQueryResult bad{};
	if (!t.Find(convKey, bad) || bad.hr != static_cast<int32_t>(0x8876086Cu)) ok = false;

	// Keys that land in the same slot must not collide on read.
	for (uint32_t i = 0; i < CapsQueryTable::kSlots * 2u; ++i) {
		CapsQueryKey k{ 2u, 0u, i, i + 1u, i + 2u, i + 3u };
		t.Insert(k, { static_cast<int32_t>(i), i });
	}
	CapsQueryResult last{};
	if (!t.Find({ 2u, 0u, CapsQueryTable::kSlots * 2u - 1u, CapsQueryTable::kSlots * 2u,
	             CapsQueryTable::kSlots * 2u + 1u, CapsQueryTable::kSlots * 2u + 2u }, last)) ok = false;
	if (last.quality != CapsQueryTable::kSlots * 2u - 1u) ok = false;

	// Slot pressure may evict old keys, but never makes a stale answer appear for a different question.
	t.Clear();
	if (t.Find(msKey, out) || t.Find(convKey, out)) ok = false;

	if (!ok) {
		std::fprintf(stderr, "caps_query_table: FAIL\n");
		return 1;
	}
	std::printf("caps_query_table: PASS\n");
	return 0;
}
