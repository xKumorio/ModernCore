// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "sim/subtick_game_process_bypass.h"

#include <cstdio>
#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace {

int g_foreignHookCalls = 0;
int g_stockBodyCalls   = 0;

void __cdecl FakeForeignHook() { ++g_foreignHookCalls; }
void __cdecl FakeUpdatePads()  { ++g_stockBodyCalls; }

} // namespace

int main()
{
	using namespace mc::sim;
	bool ok = true;
	auto check = [&](bool cond, const char *msg) {
		if (!cond) { puts(msg); ok = false; }
	};

	// 1. Classification tests
	const uint8_t stockBytes[11] = { 0x83, 0xEC, 0x0C, 0x53, 0x56, 0x57, 0xE8, 0xE5, 0x5E, 0x00, 0x00 };
	check(ClassifyGameProcessPrologue(stockBytes) == GameProcessPrologueKind::Stock,
	      "FAIL: stock prologue not classified as Stock");

	const uint8_t detour5Push[11] = { 0xE9, 0x10, 0x20, 0x30, 0x00, 0x57, 0xE8, 0x11, 0x22, 0x33, 0x44 };
	check(ClassifyGameProcessPrologue(detour5Push) == GameProcessPrologueKind::HookedDetour5,
	      "FAIL: E9+57+E8 not classified as HookedDetour5");
	check(ExtractGameProcessHookTarget(detour5Push, 0x0053BEE0u) == 0x0053BEE0u + 5u + 0x00302010u,
	      "FAIL: ExtractGameProcessHookTarget forward mismatch");

	const uint8_t detour5Nop[11] = { 0xE9, 0xF0, 0xFF, 0xFF, 0xFF, 0x90, 0xE8, 0x00, 0x00, 0x00, 0x00 };
	check(ClassifyGameProcessPrologue(detour5Nop) == GameProcessPrologueKind::HookedDetour5,
	      "FAIL: E9+90+E8 not classified as HookedDetour5");
	check(ExtractGameProcessHookTarget(detour5Nop, 0x0053BEE0u) == 0x0053BEE0u + 5u - 16u,
	      "FAIL: ExtractGameProcessHookTarget negative mismatch");

	const uint8_t detour6[11] = { 0xFF, 0x25, 0x00, 0x10, 0x40, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00 };
	check(ClassifyGameProcessPrologue(detour6) == GameProcessPrologueKind::HookedDetour6,
	      "FAIL: FF25+E8 not classified as HookedDetour6");
	check(ExtractGameProcessHookTarget(detour6, 0x0053BEE0u) == 0u,
	      "FAIL: ExtractGameProcessHookTarget should return 0 for FF25");

	const uint8_t badByte5[11] = { 0xE9, 0x00, 0x00, 0x00, 0x00, 0xCC, 0xE8, 0x00, 0x00, 0x00, 0x00 };
	check(ClassifyGameProcessPrologue(badByte5) == GameProcessPrologueKind::Unknown,
	      "FAIL: corrupted byte 5 must be Unknown");

	const uint8_t badByte6[11] = { 0xE9, 0x00, 0x00, 0x00, 0x00, 0x90, 0x90, 0x00, 0x00, 0x00, 0x00 };
	check(ClassifyGameProcessPrologue(badByte6) == GameProcessPrologueKind::Unknown,
	      "FAIL: clobbered +6 CALL site must be Unknown");

	const uint8_t unknownOp[11] = { 0xCC, 0xEC, 0x0C, 0x53, 0x56, 0x57, 0xE8, 0x00, 0x00, 0x00, 0x00 };
	check(ClassifyGameProcessPrologue(unknownOp) == GameProcessPrologueKind::Unknown,
	      "FAIL: unknown opcode must be Unknown");

	// 2. Live x86 execution test: synthetic CGame::Process hooked at +0 by foreign E9 detour
	auto *fakeFn = static_cast<uint8_t *>(VirtualAlloc(nullptr, 64u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	auto *stub   = static_cast<uint8_t *>(VirtualAlloc(nullptr, 64u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
	check(fakeFn != nullptr && stub != nullptr, "FAIL: VirtualAlloc failed");
	if (fakeFn && stub) {
		const uintptr_t fnAddr   = reinterpret_cast<uintptr_t>(fakeFn);
		const uintptr_t stubAddr = reinterpret_cast<uintptr_t>(stub);

		// Simulate foreign hook (like Arizona vorbisfile.dll) overwriting bytes 0..5 with E9 + NOP,
		// while +6 keeps `call FakeUpdatePads` + matching epilogue `pop edi; pop esi; pop ebx; add esp, 0Ch; ret`.
		fakeFn[0] = 0xE9u;
		const int32_t hookRel = static_cast<int32_t>(
			static_cast<intptr_t>(reinterpret_cast<uintptr_t>(&FakeForeignHook)) - static_cast<intptr_t>(fnAddr + 5u));
		memcpy(fakeFn + 1, &hookRel, sizeof(hookRel));
		fakeFn[5] = 0x90u;

		fakeFn[6] = 0xE8u;
		const int32_t bodyRel = static_cast<int32_t>(
			static_cast<intptr_t>(reinterpret_cast<uintptr_t>(&FakeUpdatePads)) - static_cast<intptr_t>(fnAddr + 11u));
		memcpy(fakeFn + 7, &bodyRel, sizeof(bodyRel));

		const uint8_t epilogue[7] = { 0x5Fu, 0x5Eu, 0x5Bu, 0x83u, 0xC4u, 0x0Cu, 0xC3u };
		memcpy(fakeFn + 11, epilogue, sizeof(epilogue));

		check(ClassifyGameProcessPrologue(fakeFn) == GameProcessPrologueKind::HookedDetour5,
		      "FAIL: synthetic hooked CGame::Process not classified as HookedDetour5");
		check(ExtractGameProcessHookTarget(fakeFn, fnAddr) == reinterpret_cast<uintptr_t>(&FakeForeignHook),
		      "FAIL: synthetic hook target mismatch");

		BuildStockGameProcessStub(stub, stubAddr, fnAddr + kGameProcessResumeOffset);

		DWORD old1 = 0, old2 = 0;
		check(VirtualProtect(fakeFn, 64u, PAGE_EXECUTE_READ, &old1) != 0, "FAIL: protect fakeFn RX");
		check(VirtualProtect(stub, 64u, PAGE_EXECUTE_READ, &old2) != 0, "FAIL: protect stub RX");
		FlushInstructionCache(GetCurrentProcess(), fakeFn, 64u);
		FlushInstructionCache(GetCurrentProcess(), stub, 64u);

		// Full-frame call enters foreign hook normally
		reinterpret_cast<void(__cdecl *)()>(fakeFn)();
		check(g_foreignHookCalls == 1 && g_stockBodyCalls == 0,
		      "FAIL: full-frame call did not invoke foreign hook");

		// Renderless subtick call enters bypass stub: executes stock prologue + body without foreign hook
		reinterpret_cast<void(__cdecl *)()>(stub)();
		check(g_foreignHookCalls == 1 && g_stockBodyCalls == 1,
		      "FAIL: bypass stub failed to skip foreign hook and run stock body");
	}
	if (fakeFn) VirtualFree(fakeFn, 0u, MEM_RELEASE);
	if (stub)   VirtualFree(stub, 0u, MEM_RELEASE);

	if (ok) puts("PASS: subtick_game_process_bypass");
	return ok ? 0 : 1;
}
