// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// Target degrade level after >=2 GPU TDRs within 60s.
// Stepping L5 -> L4 only disables WorldTextGpu (leaving Replay + RetainedGpu at 100% load),
// so skip directly to L3 (Coupled Retained, no GPU Replay) from L4/L5.
inline constexpr uint32_t ComputeTdrDemoteLevel(uint32_t currentLevel) noexcept
{
	if (currentLevel >= 4u)
		return 3u;
	return (currentLevel > 1u) ? (currentLevel - 1u) : 1u;
}

} // namespace mc::gfx
