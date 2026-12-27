// Regression test for OcclusionOff callsite patching (0x555859 -> 0x7201C0):
// ensures COcclusion::ProcessBeforeRendering (0x7201C0) prologue is never clobbered
// so external 1-byte toggles (MTA:SA CWorldSA::SetOcclusionsEnabled, MixSets, CLEO)
// restoring 0x51 at 0x7201C0 cannot jump into mid-instruction garbage at 0x7201C1.
#include "../src/sim/cpu_opt_gta.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

namespace {

int g_failures = 0;

void Check(bool cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

int g_hookCalls = 0;
void __cdecl FakeOcclusionHook()
{
	++g_hookCalls;
}

void TestGta10UsCallsiteBytes()
{
	// Exact bytes at 0x00555859 in GTA:SA 1.0 US: E8 62 A9 1C 00 (call 0x007201C0).
	const uint8_t gtaCall[5] = { 0xE8u, 0x62u, 0xA9u, 0x1Cu, 0x00u };
	uint8_t patch[5]{};
	const uintptr_t hookAddr = 0x6C123456u;
	Check(mc::sim::BuildCallsitePatch(gtaCall, 0x00555859u, 0x007201C0u, hookAddr, patch),
	      "BuildCallsitePatch accepts GTA 1.0 US 0x555859 -> 0x7201C0 callsite");
	Check(patch[0] == 0xE8u, "patched opcode stays CALL (0xE8)");
	int32_t rel = 0;
	memcpy(&rel, patch + 1, 4);
	const uintptr_t decoded = (0x00555859u + 5u) + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
	Check(decoded == hookAddr, "patched CALL decodes to exact hook target");

	// Reject already-hooked callsite pointing elsewhere.
	Check(!mc::sim::BuildCallsitePatch(patch, 0x00555859u, 0x007201C0u, hookAddr, patch),
	      "BuildCallsitePatch rejects already-redirected callsite");

	// Reject non-CALL instruction (e.g. NOP or JMP).
	const uint8_t nopBytes[5] = { 0x90u, 0x90u, 0x90u, 0x90u, 0x90u };
	Check(!mc::sim::BuildCallsitePatch(nopBytes, 0x00555859u, 0x007201C0u, hookAddr, patch),
	      "BuildCallsitePatch rejects non-CALL bytes");
}

void TestExternalOneByteToggleSurvives()
{
	// Allocate executable page containing:
	//   [0x00] callsite stub: E8 <rel to target> ; C3 (ret)
	//   [0x40] fake 0x7201C0 prologue: 51 (push ecx) ; 59 (pop ecx) ; B8 2A 00 00 00 (mov eax, 42) ; C3 (ret)
	auto *page = static_cast<uint8_t *>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	Check(page != nullptr, "VirtualAlloc RWX test page");
	if (!page) return;

	uint8_t *callsite = page + 0x00u;
	uint8_t *target   = page + 0x40u;

	const uint8_t origTarget[8] = { 0x51u, 0x59u, 0xB8u, 0x2Au, 0x00u, 0x00u, 0x00u, 0xC3u };
	memcpy(target, origTarget, sizeof(origTarget));

	const int32_t origRel = static_cast<int32_t>(reinterpret_cast<intptr_t>(target) - reinterpret_cast<intptr_t>(callsite + 5));
	callsite[0] = 0xE8u;
	memcpy(callsite + 1, &origRel, 4);
	callsite[5] = 0xC3u;

	uint8_t patchedCall[5]{};
	Check(mc::sim::BuildCallsitePatch(callsite, reinterpret_cast<uintptr_t>(callsite),
	                                  reinterpret_cast<uintptr_t>(target),
	                                  reinterpret_cast<uintptr_t>(&FakeOcclusionHook), patchedCall),
	      "BuildCallsitePatch builds executable callsite redirect");
	memcpy(callsite, patchedCall, 5);
	FlushInstructionCache(GetCurrentProcess(), page, 128);

	// Target prologue must remain byte-for-byte identical.
	Check(memcmp(target, origTarget, sizeof(origTarget)) == 0,
	      "target prologue at 0x7201C0 is untouched by callsite patch");

	// Simulate MTA:SA CWorldSA::SetOcclusionsEnabled(false) then (true): 0xC3 -> 0x51 on byte 0.
	target[0] = 0xC3u;
	target[0] = 0x51u;
	FlushInstructionCache(GetCurrentProcess(), target, 8);

	// Executing the callsite invokes our hook.
	g_hookCalls = 0;
	using VoidFn = void(__cdecl *)();
	reinterpret_cast<VoidFn>(callsite)();
	Check(g_hookCalls == 1, "patched callsite invokes FakeOcclusionHook after external toggle");

	// Calling target directly after external 0x51 restore executes valid prologue instead of crashing at +1.
	using IntFn = int(__cdecl *)();
	const int directRet = reinterpret_cast<IntFn>(target)();
	Check(directRet == 42, "direct call to target after 0x51 restore runs cleanly without crashing at +1");

	VirtualFree(page, 0, MEM_RELEASE);
}

} // namespace

int main()
{
	TestGta10UsCallsiteBytes();
	TestExternalOneByteToggleSurvives();
	if (g_failures != 0) {
		fprintf(stderr, "occlusion_callsite_patch: %d failure(s)\n", g_failures);
		return 1;
	}
	printf("occlusion_callsite_patch: ALL OK\n");
	return 0;
}
