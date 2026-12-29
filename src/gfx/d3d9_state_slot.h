// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3D9 answers a query about a state slot it does not know with D3DERR_INVALIDCALL. The bridge used
// to answer D3D_OK and write 0, so a mod that mistyped an enum (or queried a stage it never set) read
// a believable "0" and fed it straight back into Set*State.
inline constexpr uint32_t kRenderStateSlots       = 256u;
inline constexpr uint32_t kSamplerStateTypes      = 16u;
inline constexpr uint32_t kTextureStageStateTypes = 33u;

inline bool IsValidRenderStateSlot(uint32_t state) noexcept
{
	return state < kRenderStateSlots;
}

// stageCount is the number of recorded stages (pixel + vertex samplers after SamplerSlot mapping,
// or the four fixed-function texture stages) so the header stays free of renderer constants.
inline bool IsValidSamplerStateSlot(uint32_t stage, uint32_t type, uint32_t stageCount) noexcept
{
	return stage < stageCount && type < kSamplerStateTypes;
}

inline bool IsValidTextureStageStateSlot(uint32_t stage, uint32_t type, uint32_t stageCount) noexcept
{
	return stage < stageCount && type < kTextureStageStateTypes;
}

} // namespace mc::gfx
