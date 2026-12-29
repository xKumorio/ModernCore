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
#include "core/rw_types.h"
#include "sim/rw_math_opt.cpp"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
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

using SynthAddLightFn = uint32_t(__cdecl *)(uint32_t tag);
uint32_t g_fakeCameraMatrix = 0x12345600u;
SynthAddLightFn g_origSynth = nullptr;
int g_hookCalls = 0;

uint32_t __cdecl HkSynthAddLight(uint32_t tag)
{
	++g_hookCalls;
	return g_origSynth ? g_origSynth(tag) : 0u;
}

void TestPointLightMidPrologueToggle()
{
	// Synthetic AddLight matching GTA:SA 1.0 US 0x007000E0:
	//   +0: 8B 0D <addr>  mov ecx, [&g_fakeCameraMatrix]
	//   +6: 83 EC 10      sub esp, 0x10
	//   +9: 85 C9         test ecx, ecx
	//  +11: 83 C4 10      add esp, 0x10
	//  +14: 8B C1         mov eax, ecx
	//  +16: 03 44 24 04   add eax, [esp+4]
	//  +20: C3            ret
	auto *buf = reinterpret_cast<uint8_t *>(
		VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	Check(buf != nullptr, "VirtualAlloc synthetic AddLight");
	if (!buf) return;

	const uintptr_t camAddr = reinterpret_cast<uintptr_t>(&g_fakeCameraMatrix);
	uint8_t prefix[6] = { 0x8Bu, 0x0Du, 0, 0, 0, 0 };
	memcpy(prefix + 2, &camAddr, 4);
	static constexpr uint8_t kMid[5]  = { 0x83u, 0xECu, 0x10u, 0x85u, 0xC9u };
	static constexpr uint8_t kTail[10] = { 0x83u, 0xC4u, 0x10u, 0x8Bu, 0xC1u, 0x03u, 0x44u, 0x24u, 0x04u, 0xC3u };
	memcpy(buf, prefix, 6);
	memcpy(buf + 6, kMid, 5);
	memcpy(buf + 11, kTail, sizeof(kTail));
	FlushInstructionCache(GetCurrentProcess(), buf, 64);

	auto fn = reinterpret_cast<SynthAddLightFn>(buf);
	Check(fn(7u) == g_fakeCameraMatrix + 7u, "unhooked synthetic AddLight baseline");

	const bool ok = mc::PatchOffsetTrampoline(reinterpret_cast<uintptr_t>(buf), prefix, sizeof(prefix),
	                                          kMid, sizeof(kMid), reinterpret_cast<void *>(&HkSynthAddLight),
	                                          reinterpret_cast<void **>(&g_origSynth));
	Check(ok && g_origSynth != nullptr, "PatchOffsetTrampoline install succeeded");
	Check(buf[0] == 0x8Bu && memcmp(buf + 1, prefix + 1, 5) == 0, "entry prefix bytes +0..+5 left untouched");
	Check(buf[6] == 0xE9u, "JMP installed at +6");

	g_hookCalls = 0;
	Check(fn(11u) == g_fakeCameraMatrix + 11u && g_hookCalls == 1, "hooked AddLight invokes observer + original");

	// Simulate post-spawn SAMP mod (GameFixer/crashes.asi) writing 1-byte 0xC3 at +0 to disable lights.
	buf[0] = 0xC3u;
	FlushInstructionCache(GetCurrentProcess(), buf, 1);
	g_hookCalls = 0;
	(void)fn(13u);
	Check(g_hookCalls == 0, "1-byte 0xC3 toggle cleanly disables AddLight before hook");

	// Simulate SAMP mod restoring 1-byte 0x8B at +0 (this used to corrupt E9 into privileged instructions).
	buf[0] = 0x8Bu;
	FlushInstructionCache(GetCurrentProcess(), buf, 1);
	g_hookCalls = 0;
	Check(fn(19u) == g_fakeCameraMatrix + 19u && g_hookCalls == 1, "1-byte 0x8B restore keeps hook intact");

	// Verify installing while byte 0 is ALREADY 0xC3 also succeeds.
	auto *buf2 = buf + 32;
	memcpy(buf2, prefix, 6);
	buf2[0] = 0xC3u;
	memcpy(buf2 + 6, kMid, 5);
	memcpy(buf2 + 11, kTail, sizeof(kTail));
	FlushInstructionCache(GetCurrentProcess(), buf2, 32);
	SynthAddLightFn orig2 = nullptr;
	Check(mc::PatchOffsetTrampoline(reinterpret_cast<uintptr_t>(buf2), prefix, sizeof(prefix),
	                                kMid, sizeof(kMid), reinterpret_cast<void *>(&HkSynthAddLight),
	                                reinterpret_cast<void **>(&orig2)) && orig2 != nullptr,
	      "PatchOffsetTrampoline succeeds even if byte 0 is already 0xC3");

	if (g_origSynth) VirtualFree(reinterpret_cast<void *>(g_origSynth), 0, MEM_RELEASE);
	if (orig2) VirtualFree(reinterpret_cast<void *>(orig2), 0, MEM_RELEASE);
	VirtualFree(buf, 0, MEM_RELEASE);
}

struct FakeRwObj {
	uint8_t pad0[8];
	uint8_t *nextLink;
	uint8_t *prevLink;
	void(__cdecl *sync)(void *);
};

mc::rw::RwFrame *g_frameToDetach = nullptr;
int g_syncCalls = 0;

void __cdecl DetachingSync(void *)
{
	++g_syncCalls;
	if (g_frameToDetach) {
		g_frameToDetach->child = reinterpret_cast<mc::rw::RwFrame *>(0x3Fu);
		g_frameToDetach->next  = nullptr;
	}
}

void TestRwMathAndFrameGuards()
{
	// NaN / zero / negative must return 0.0f without touching FPU stack hazards.
	const float nan = std::numeric_limits<float>::quiet_NaN();
	Check(mc::sim::HkRwInvSqrt(0.0f) == 0.0f, "HkRwInvSqrt(0) == 0");
	Check(mc::sim::HkRwInvSqrt(-4.0f) == 0.0f, "HkRwInvSqrt(-4) == 0");
	Check(mc::sim::HkRwInvSqrt(nan) == 0.0f, "HkRwInvSqrt(NaN) == 0");
	Check(std::fabs(mc::sim::HkRwInvSqrt(4.0f) - 0.5f) < 1e-6f, "HkRwInvSqrt(4) == 0.5");

	// Bogus low frame pointer (0x3F -> 0x3F + 0x9C = 0xDB, #373488) must be ignored cleanly.
	mc::sim::HkRwFrameInternalUpdateObjects(reinterpret_cast<uint8_t *>(0x3Fu), 0u);

	// Callback detaching/corrupting child/sibling during obj->sync must not crash or chase stale pointers.
	mc::rw::RwFrame parent{}, child{}, sib{};
	auto initEmpty = [](mc::rw::RwFrame &f) {
		auto *raw = reinterpret_cast<uint8_t *>(&f);
		uint8_t *head = raw + 0x90;
		*reinterpret_cast<uint8_t **>(head) = head;
		*reinterpret_cast<uint8_t **>(head + 4) = head;
	};
	initEmpty(parent);
	initEmpty(child);
	initEmpty(sib);
	parent.child = &child;
	parent.next  = &sib;

	FakeRwObj obj{};
	auto *rawParent = reinterpret_cast<uint8_t *>(&parent);
	uint8_t *head = rawParent + 0x90;
	obj.nextLink = head;
	obj.prevLink = head;
	obj.sync = &DetachingSync;
	*reinterpret_cast<uint8_t **>(head) = reinterpret_cast<uint8_t *>(&obj.nextLink);

	g_frameToDetach = &parent;
	g_syncCalls = 0;
	mc::sim::HkRwFrameInternalUpdateObjects(rawParent, 0u);
	Check(g_syncCalls == 1, "HkRwFrameInternalUpdateObjects runs sync and ignores post-sync bogus child 0x3F");
}

} // namespace

int main()
{
	TestPointLightMidPrologueToggle();
	TestRwMathAndFrameGuards();
	if (g_failures == 0)
		std::puts("PASS: point_light_hook_regression");
	return g_failures ? 1 : 0;
}
