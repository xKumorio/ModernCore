// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// Fixed-function texture stages the bridge actually stores (m_tss[4][33]). GetDeviceCaps advertised 8 on
// the fallback path while the parent-caps path said 4, so the same device described its limit two ways and
// SetTextureStageState(4..7) answered D3D_OK for a stage that was dropped on the floor.
inline constexpr uint32_t kTextureBlendStages = 4u;

inline bool IsValidTextureBlendStage(uint32_t stage) noexcept
{
	return stage < kTextureBlendStages;
}

} // namespace mc::gfx
