// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/texture_mem_diag.h"

#include <cstdio>

using mc::gfx::CandidateTextureMemMB;
using mc::gfx::kTextureMemAnswerMB;
using mc::gfx::kTextureMemMaxMB;
using mc::gfx::kTextureMemMinMB;
using mc::gfx::TextureMemAnswerIsMisleading;
using mc::gfx::TextureMemSample;

static int failures;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; std::printf("FAIL %s\n", message); }
}

int main()
{
	// The answer that ships: a fixed 1 GiB, unchanged by this diagnostic.
	Check(kTextureMemAnswerMB == 1024u, "the constant answer stays 1 GiB");

	// Ordinary desktop card: 8 GiB VRAM, 6 GiB budget, 1.5 GiB in use -> ~4.5 GiB headroom, capped.
	{
		const TextureMemSample s{ 6144u, 1536u, 8192u };
		Check(CandidateTextureMemMB(s) == kTextureMemMaxMB, "headroom is capped for a 32-bit process");
		Check(TextureMemAnswerIsMisleading(s), "the fixed answer is off by more than 2x there");
	}

	// A small card where the constant is already generous: 1 GiB VRAM, 900 MiB budget, 200 MiB used.
	{
		const TextureMemSample s{ 900u, 200u, 1024u };
		Check(CandidateTextureMemMB(s) == 700u, "headroom is budget minus usage");
		Check(!TextureMemAnswerIsMisleading(s), "and it is within 2x of the constant");
	}

	// Everything is used: headroom is zero, the floor keeps the answer usable.
	{
		const TextureMemSample s{ 2048u, 2048u, 8192u };
		Check(CandidateTextureMemMB(s) == kTextureMemMinMB, "no headroom falls back to the floor");
		Check(TextureMemAnswerIsMisleading(s), "a full card is worth a log line");
	}

	// Usage reported above budget (other processes took it) must not underflow into a huge number.
	{
		const TextureMemSample s{ 512u, 4096u, 8192u };
		Check(CandidateTextureMemMB(s) == kTextureMemMinMB, "usage above budget does not underflow");
	}

	// Bring-up / WARP: no budget at all, so the dedicated/2 fallback is used - and it is a guess.
	{
		const TextureMemSample s{ 0u, 0u, 8192u };
		Check(CandidateTextureMemMB(s) == kTextureMemMaxMB, "no budget falls back to dedicated/2, capped");
		const TextureMemSample small{ 0u, 0u, 512u };
		Check(CandidateTextureMemMB(small) == 256u, "and the same fallback hits the floor on a small card");
		const TextureMemSample none{ 0u, 0u, 0u };
		Check(CandidateTextureMemMB(none) == kTextureMemMinMB, "nothing reported still answers the floor");
	}

	// The 2x threshold: 2 GiB headroom against a 1 GiB answer is not "misleading" (exactly 2x).
	{
		Check(!TextureMemAnswerIsMisleading(TextureMemSample{ 2048u, 0u, 8192u }), "exactly 2x is not flagged");
		Check(TextureMemAnswerIsMisleading(TextureMemSample{ 2049u, 0u, 8192u }), "past 2x is flagged");
		Check(TextureMemAnswerIsMisleading(TextureMemSample{ 384u, 0u, 8192u }), "less than half is flagged");
		Check(!TextureMemAnswerIsMisleading(TextureMemSample{ 512u, 0u, 8192u }), "exactly half is not");
	}

	if (!failures) std::puts("Texture memory diagnostic: PASS");
	return failures ? 1 : 0;
}
