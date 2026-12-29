// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string.h>

namespace mc::sim {

// GTA:SA 1.0 US CGame::Process (0x0053BEE0) stock entry:
//   0053BEE0: 83 EC 0C       sub esp, 0Ch
//   0053BEE3: 53             push ebx
//   0053BEE4: 56             push esi
//   0053BEE5: 57             push edi
//   0053BEE6: E8 .. .. .. .. call CPad::UpdatePads (hooked by SubtickEngine g_guards[30])
// Some clients (e.g. Arizona's vorbisfile.dll -> core.asi) inline-hook 0x0053BEE0 directly.
// Renderless subticks (RunSimOnlyIdle) must execute only stock CGame::Process and bypass
// foreign entry hooks so client per-frame entity/UI hooks run solely once per real frame in origIdle().
constexpr uint8_t kStockGameProcessPrologue[6] = { 0x83u, 0xECu, 0x0Cu, 0x53u, 0x56u, 0x57u };
constexpr size_t  kGameProcessResumeOffset     = 6u;
constexpr size_t  kStockGameProcessStubSize    = 11u;

enum class GameProcessPrologueKind : uint8_t {
	Stock,
	HookedDetour5,
	HookedDetour6,
	Unknown,
};

inline GameProcessPrologueKind ClassifyGameProcessPrologue(const uint8_t bytes[11]) noexcept
{
	if (!bytes) return GameProcessPrologueKind::Unknown;
	if (memcmp(bytes, kStockGameProcessPrologue, sizeof(kStockGameProcessPrologue)) == 0)
		return GameProcessPrologueKind::Stock;
	// Resume site at +6 (0x0053BEE6) must remain an intact rel32 CALL (CPad::UpdatePads / HookedUpdatePads).
	if (bytes[kGameProcessResumeOffset] != 0xE8u)
		return GameProcessPrologueKind::Unknown;
	// 5-byte relative JMP detour (E9 rel32) leaving byte 5 as original `push edi` (0x57) or `nop` (0x90).
	if (bytes[0] == 0xE9u && (bytes[5] == 0x57u || bytes[5] == 0x90u))
		return GameProcessPrologueKind::HookedDetour5;
	// 6-byte indirect JMP detour (FF 25 imm32) covering exactly bytes 0..5.
	if (bytes[0] == 0xFFu && bytes[1] == 0x25u)
		return GameProcessPrologueKind::HookedDetour6;
	return GameProcessPrologueKind::Unknown;
}

inline uintptr_t ExtractGameProcessHookTarget(const uint8_t bytes[11], uintptr_t fnAddr) noexcept
{
	if (!bytes || bytes[0] != 0xE9u) return 0u;
	int32_t rel = 0;
	memcpy(&rel, bytes + 1, sizeof(rel));
	return fnAddr + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
}

inline void BuildStockGameProcessStub(uint8_t out[kStockGameProcessStubSize],
                                      uintptr_t stubAddr, uintptr_t resumeAddr) noexcept
{
	memcpy(out, kStockGameProcessPrologue, sizeof(kStockGameProcessPrologue));
	out[6] = 0xE9u;
	const int32_t rel = static_cast<int32_t>(
		static_cast<intptr_t>(resumeAddr) - static_cast<intptr_t>(stubAddr + kStockGameProcessStubSize));
	memcpy(out + 7, &rel, sizeof(rel));
}

} // namespace mc::sim
