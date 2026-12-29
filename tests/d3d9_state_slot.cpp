// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_state_slot.h"
#include <cstdio>

using mc::gfx::IsValidRenderStateSlot;
using mc::gfx::IsValidSamplerStateSlot;
using mc::gfx::IsValidTextureStageStateSlot;
using mc::gfx::kRenderStateSlots;
using mc::gfx::kSamplerStateTypes;
using mc::gfx::kTextureStageStateTypes;

int main()
{
	bool ok = true;

	// The last recorded render state is valid, one past it is a D3DERR_INVALIDCALL.
	if (!IsValidRenderStateSlot(0u) || !IsValidRenderStateSlot(kRenderStateSlots - 1u)) ok = false;
	if (IsValidRenderStateSlot(kRenderStateSlots)) ok = false;

	// Sampler queries: 8 stages and 16 sampler state types are the whole recorded range.
	if (!IsValidSamplerStateSlot(0u, 0u, 8u) || !IsValidSamplerStateSlot(7u, kSamplerStateTypes - 1u, 8u)) ok = false;
	if (IsValidSamplerStateSlot(8u, 0u, 8u)) ok = false;                       // stage past the count
	if (IsValidSamplerStateSlot(0u, kSamplerStateTypes, 8u)) ok = false;       // sampler type past the range
	if (IsValidSamplerStateSlot(0u, 0u, 0u)) ok = false;                       // no stage recorded at all

	// Texture stage states have their own type range (33 entries), not the sampler one.
	if (!IsValidTextureStageStateSlot(3u, kTextureStageStateTypes - 1u, 4u)) ok = false;
	if (IsValidTextureStageStateSlot(3u, kTextureStageStateTypes, 4u)) ok = false;
	if (IsValidTextureStageStateSlot(4u, 0u, 4u)) ok = false;

	// A stage that is valid in the sampler range must not be valid for the four texture stages.
	if (!IsValidSamplerStateSlot(4u, 0u, 8u)) ok = false;
	if (IsValidTextureStageStateSlot(4u, 0u, 4u)) ok = false;

	if (!ok) { std::printf("d3d9_state_slot: FAIL\n"); return 1; }
	std::printf("d3d9_state_slot: OK\n");
	return 0;
}
