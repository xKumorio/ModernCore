// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// IDirect3DDevice9::GetAvailableTextureMem answers a fixed 1 GiB in the bridge. Games use that
// number to size texture budgets, so it stays fixed until someone has in-game data to justify
// changing it (issue: a constant answer is also the only one that behaves the same on every card).
// What the log can do meanwhile is show how far that constant is from what DXGI reports.
inline constexpr uint32_t kTextureMemAnswerMB = 1024u;

// Upper bound of a plausible answer: past 4 GiB a 32-bit process sizes budgets it cannot fill.
inline constexpr uint32_t kTextureMemMaxMB = 4096u;

// Floor: below 256 MiB every caller starts evicting everything, which is the worst of both worlds.
inline constexpr uint32_t kTextureMemMinMB = 256u;

struct TextureMemSample {
	uint64_t budgetMB;    // DXGI budget for the local segment, 0 when the adapter does not report one
	uint64_t usageMB;     // what the process already uses in that segment
	uint64_t dedicatedMB; // VRAM the adapter owns
};

// What the answer would be if the constant were replaced by the DXGI numbers: the headroom the
// process actually has, clamped to a range a 32-bit game can act on. Bring-up and WARP report
// budget 0, and there the dedicated/2 fallback is used - it is a guess, and the log says so.
inline uint32_t CandidateTextureMemMB(const TextureMemSample &s)
{
	uint64_t freeMB = (s.budgetMB > s.usageMB) ? s.budgetMB - s.usageMB : 0u;
	if (s.budgetMB == 0u)
		freeMB = s.dedicatedMB / 2u;
	if (freeMB < kTextureMemMinMB)
		freeMB = kTextureMemMinMB;
	if (freeMB > kTextureMemMaxMB)
		freeMB = kTextureMemMaxMB;
	return static_cast<uint32_t>(freeMB);
}

// True when the constant is off by more than a factor of two in either direction: that is the
// threshold worth a line in the log, since below it no game budget decision would change.
inline bool TextureMemAnswerIsMisleading(const TextureMemSample &s)
{
	const uint64_t candidate = CandidateTextureMemMB(s);
	const uint64_t answer = kTextureMemAnswerMB;
	return (candidate > answer * 2u) || (answer > candidate * 2u);
}

} // namespace mc::gfx
