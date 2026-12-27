// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")

#include "core/patch.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"
#include "sim/cpu_opt_gta.h"
#include "sim/renderer_opt.h"

#include <cstdio>
#include <cstring>
#include <windows.h>

namespace {

int g_failures = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		std::printf("FAIL: %s\n", msg);
		++g_failures;
	}
}

void TestRoDataPageCache()
{
	using mc::sim::RoDataPageCache;
	RoDataPageCache cache{};
	uintptr_t page = 0u;
	Check(!RoDataPageCache::IsEligible(0u, 8u, page), "null addr rejected");
	Check(!RoDataPageCache::IsEligible(0x63550144u, 0u, page), "zero size rejected");
	Check(!RoDataPageCache::IsEligible(0x63550144u, 65u, page), ">64B range rejected");
	Check(!RoDataPageCache::IsEligible(0x63550FFCu, 8u, page), "cross-page range rejected");
	Check(RoDataPageCache::IsEligible(0x63550144u, 8u, page) && page == 0x63550000u, "8B vtable patch eligible");

	uint32_t prot = 0u;
	Check(!cache.Lookup(page, prot), "empty cache misses");
	cache.Insert(page, PAGE_READONLY);
	Check(cache.Lookup(page, prot) && prot == PAGE_READONLY, "inserted PAGE_READONLY found");

	// Updating an existing page overwrites origProt in place without duplicating slots.
	cache.Insert(page, PAGE_READWRITE);
	Check(cache.Lookup(page, prot) && prot == PAGE_READWRITE, "updated origProt found");

	// Fill all 16 slots and verify FIFO eviction on the 17th unique page.
	cache.Clear();
	for (uint32_t i = 0u; i < RoDataPageCache::kCap; ++i)
		cache.Insert(0x10000000u + static_cast<uintptr_t>(i) * 0x1000u, PAGE_READONLY);
	Check(cache.Lookup(0x10000000u, prot), "slot 0 present before overflow");
	cache.Insert(0x20000000u, PAGE_READONLY);
	Check(!cache.Lookup(0x10000000u, prot), "slot 0 evicted on overflow");
	Check(cache.Lookup(0x20000000u, prot), "new page inserted on overflow");

	// Multi-page eviction clears every overlapping page and preserves others.
	cache.EvictRange(0x10001F00u, 0x1200u); // spans 0x10001000 and 0x10002000 and 0x10003000
	Check(!cache.Lookup(0x10001000u, prot), "evict start page");
	Check(!cache.Lookup(0x10002000u, prot), "evict middle page");
	Check(!cache.Lookup(0x10003000u, prot), "evict end page");
	Check(cache.Lookup(0x10004000u, prot), "unrelated page retained");
}

void TestBoolSkipInsertWrapper()
{
	// Exact 18-byte machine code from arizona.asi+0x1CDF0:
	//   cmp byte ptr [0x65B332F0], 0; jne +6; jmp dword ptr [0x65AF96AC]; xor eax, eax; ret
	const uint8_t valid[18] = {
		0x80, 0x3D, 0xF0, 0x32, 0xB3, 0x65, 0x00,
		0x75, 0x06,
		0xFF, 0x25, 0xAC, 0x96, 0xAF, 0x65,
		0x33, 0xC0,
		0xC3
	};
	uintptr_t flag = 0u, slot = 0u;
	Check(mc::sim::MatchBoolSkipInsertWrapper(valid, flag, slot), "valid arizona wrapper matched");
	Check(flag == 0x65B332F0u && slot == 0x65AF96ACu, "extracted exact flag & origSlot");

	uint8_t badDisp[18]{};
	std::memcpy(badDisp, valid, sizeof(valid));
	badDisp[8] = 0x04;
	Check(!mc::sim::MatchBoolSkipInsertWrapper(badDisp, flag, slot), "wrong jne disp rejected");

	uint8_t badLowFlag[18]{};
	std::memcpy(badLowFlag, valid, sizeof(valid));
	badLowFlag[2] = 0x10; badLowFlag[3] = 0x00; badLowFlag[4] = 0x00; badLowFlag[5] = 0x00;
	Check(!mc::sim::MatchBoolSkipInsertWrapper(badLowFlag, flag, slot), "low flag addr rejected");

	uint8_t badRet[18]{};
	std::memcpy(badRet, valid, sizeof(valid));
	badRet[17] = 0x90;
	Check(!mc::sim::MatchBoolSkipInsertWrapper(badRet, flag, slot), "non-ret tail rejected");
	Check(!mc::sim::MatchBoolSkipInsertWrapper(nullptr, flag, slot), "null buffer rejected");

	// Issue #339: Only samp.dll's CObject-only hook at 0x00734570 is safe to bypass;
	// arizona.asi / core.asi / FLA / Optimiser.asi hooks must never be bypassed.
	Check(mc::sim::IsSampInsertHookOwner("samp.dll+0xA1234"), "samp.dll lowercase matched");
	Check(mc::sim::IsSampInsertHookOwner("0x07741234 (samp.DLL+0x1234)"), "samp.DLL uppercase matched");
	Check(!mc::sim::IsSampInsertHookOwner("arizona.asi+0x1CDF0"), "arizona.asi rejected");
	Check(!mc::sim::IsSampInsertHookOwner("core.asi+0x1234"), "core.asi rejected");
	Check(!mc::sim::IsSampInsertHookOwner("$fastman92limitAdjuster.asi+0x5000"), "FLA rejected");
	Check(!mc::sim::IsSampInsertHookOwner("my_samp.dll_fake+0x10"), "suffix-spoofed owner rejected");
	Check(!mc::sim::IsSampInsertHookOwner(nullptr), "null owner rejected");

	Check(!mc::sim::ShouldBypassInsertEntityTarget(true, false, "stock"), "stock 0x734570 kept intact (preserves mid-function patches & arizona wrappers)");
	Check(mc::sim::ShouldBypassInsertEntityTarget(false, true, "samp.dll+0xA1234"), "samp.dll jump bypassed");
	Check(!mc::sim::ShouldBypassInsertEntityTarget(false, false, "samp.dll+0xA1234"), "non-jump samp.dll not bypassed");
	Check(!mc::sim::ShouldBypassInsertEntityTarget(false, true, "arizona.asi+0x1CDF0"), "arizona.asi jump not bypassed");
}

void TestFastReadAndAsyncBudget()
{
	uint32_t out = 0xDEADBEEFu;
	Check(!mc::FastReadGtaBytes(nullptr, &out, sizeof(out)), "FastReadGtaBytes rejects null");
	Check(!mc::FastReadGtaBytes(reinterpret_cast<const void *>(0x100u), &out, sizeof(out)), "FastReadGtaBytes rejects low addr");
	Check(!mc::FastReadGtaBytes(&out, &out, sizeof(out)), "FastReadGtaBytes requires GTA 1.0 US");

	const unsigned prewarm = mc::gfx::VertexCompileJob::PrewarmLimit();
	Check(mc::gfx::VertexCompileJob::kMaxActive >= 6u, "VertexCompileJob::kMaxActive >= 6");
	Check(prewarm >= 1u && prewarm + 2u <= mc::gfx::VertexCompileJob::kMaxActive,
	      "PrewarmLimit leaves >=2 slots for urgent live draws");
	Check(mc::gfx::D3D11Presenter::kNumSlots >= 8, "Presenter has >=8 slots for async VS cushion");
}

} // namespace

int main()
{
	TestRoDataPageCache();
	TestBoolSkipInsertWrapper();
	TestFastReadAndAsyncBudget();
	if (g_failures == 0)
		std::puts("Arizona perf pack regression: PASS");
	return g_failures ? 1 : 0;
}
