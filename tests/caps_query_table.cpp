// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/caps_query_table.h"
#include "gfx/d3d9_caps_cache.h"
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

	// Two keys on the same index are both kept: with one slot per index they evicted each other, and an
	// alternating pair (the per-draw "is this multisample format available" pattern) missed every call.
	{
		const CapsQueryKey first{ 3u, 0u, 1u, 21u, 1u, 8u };
		CapsQueryKey second = first;
		bool collided = false;
		for (uint32_t ms = 0u; ms < 4096u; ++ms) {
			CapsQueryKey probe = first;
			probe.e = ms;
			if (probe == first) continue;
			if (CapsQueryTable::SlotOf(probe) != CapsQueryTable::SlotOf(first)) continue;
			second = probe;
			collided = true;
			break;
		}
		if (!collided) { std::fprintf(stderr, "caps_query_table: no colliding pair\n"); return 1; }
		CapsQueryTable pair;
		pair.Insert(first, { 1, 11u });
		pair.Insert(second, { 2, 22u });
		for (int i = 0; i < 8; ++i) {
			CapsQueryResult ra{}, rb{};
			if (!pair.Find(first, ra) || ra.hr != 1 || ra.quality != 11u) ok = false;
			if (!pair.Find(second, rb) || rb.hr != 2 || rb.quality != 22u) ok = false;
			pair.Insert(first, { 1, 11u });
			pair.Insert(second, { 2, 22u });
		}
		// A third colliding key is still stored on its own turn.
		CapsQueryKey third = second;
		third.kind = second.kind + 1u;
		pair.Insert(third, { 3, 33u });
		CapsQueryResult rc{};
		if (!pair.Find(third, rc) || rc.hr != 3) ok = false;
	}

	// Slot pressure may evict old keys, but never makes a stale answer appear for a different question.
	t.Clear();
	if (t.Find(msKey, out) || t.Find(convKey, out)) ok = false;

	// D3D9CapsCache conformance (#341): failed CheckDeviceMultiSampleType must leave *qualityLevels untouched,
	// and transient driver errors (e.g. D3DERR_DEVICELOST) must never poison the immutable caps cache.
	mc::gfx::D3D9CapsCache cache;
	DWORD sentinelLevels = 0xDEADBEEFu;
	int calls = 0;
	const HRESULT hrNa1 = cache.CheckDeviceMultiSampleType(
		0u, D3DDEVTYPE_HAL, D3DFMT_A8R8G8B8, TRUE, D3DMULTISAMPLE_16_SAMPLES, &sentinelLevels,
		[&](UINT, D3DDEVTYPE, D3DFORMAT, BOOL, D3DMULTISAMPLE_TYPE, DWORD *ql) {
			++calls;
			if (ql) *ql = 0u;
			return D3DERR_NOTAVAILABLE;
		});
	if (hrNa1 != D3DERR_NOTAVAILABLE || sentinelLevels != 0xDEADBEEFu || calls != 1) ok = false;
	const HRESULT hrNa2 = cache.CheckDeviceMultiSampleType(
		0u, D3DDEVTYPE_HAL, D3DFMT_A8R8G8B8, TRUE, D3DMULTISAMPLE_16_SAMPLES, &sentinelLevels,
		[&](UINT, D3DDEVTYPE, D3DFORMAT, BOOL, D3DMULTISAMPLE_TYPE, DWORD *) { ++calls; return D3D_OK; });
	if (hrNa2 != D3DERR_NOTAVAILABLE || sentinelLevels != 0xDEADBEEFu || calls != 1) ok = false;

	int lostCalls = 0;
	const HRESULT hrLost = cache.CheckDeviceFormatConversion(
		0u, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8,
		[&](UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT) { ++lostCalls; return D3DERR_DEVICELOST; });
	const HRESULT hrRec = cache.CheckDeviceFormatConversion(
		0u, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8,
		[&](UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT) { ++lostCalls; return D3D_OK; });
	const HRESULT hrHit = cache.CheckDeviceFormatConversion(
		0u, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8,
		[&](UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT) { ++lostCalls; return D3DERR_NOTAVAILABLE; });
	if (hrLost != D3DERR_DEVICELOST || hrRec != D3D_OK || hrHit != D3D_OK || lostCalls != 2) ok = false;

	// GetDeviceCaps: a transient driver error must not be cached (it was stored forever, so every later call
	// returned the failure without asking the driver again). A "not available" answer is still cached.
	{
		mc::gfx::D3D9CapsCache capsCache;
		int capsCalls = 0;
		D3DCAPS9 got{};
		const HRESULT hrCapsLost = capsCache.GetDeviceCaps(
			0u, D3DDEVTYPE_HAL, &got,
			[&](UINT, D3DDEVTYPE, D3DCAPS9 *caps) {
				++capsCalls;
				if (caps) { caps->MaxTextureWidth = 4096u; caps->MaxTextureHeight = 4096u; }
				return static_cast<HRESULT>(D3DERR_DEVICELOST);
			});
		if (hrCapsLost != static_cast<HRESULT>(D3DERR_DEVICELOST) || capsCalls != 1) ok = false;
		if (got.MaxTextureWidth != 0u) ok = false; // a failed query must not touch the caller's caps

		const HRESULT hrRecovered = capsCache.GetDeviceCaps(
			0u, D3DDEVTYPE_HAL, &got,
			[&](UINT, D3DDEVTYPE, D3DCAPS9 *caps) {
				++capsCalls;
				if (caps) { caps->MaxTextureWidth = 8192u; caps->MaxTextureHeight = 8192u; }
				return static_cast<HRESULT>(D3D_OK);
			});
		if (hrRecovered != D3D_OK || capsCalls != 2) ok = false;   // the failure was not cached
		if (got.MaxTextureWidth != 8192u) ok = false;
		if ((got.Caps2 & D3DCAPS2_FULLSCREENGAMMA) == 0u) ok = false;

		// The successful answer is cached now: no third driver call.
		const HRESULT hrCapsHit = capsCache.GetDeviceCaps(
			0u, D3DDEVTYPE_HAL, &got,
			[&](UINT, D3DDEVTYPE, D3DCAPS9 *caps) {
				++capsCalls;
				if (caps) caps->MaxTextureWidth = 1u;
				return static_cast<HRESULT>(D3D_OK);
			});
		if (hrCapsHit != D3D_OK || capsCalls != 2 || got.MaxTextureWidth != 8192u) ok = false;
	}

	if (!ok) {
		std::fprintf(stderr, "caps_query_table: FAIL\n");
		return 1;
	}
	std::printf("caps_query_table: PASS\n");
	return 0;
}
