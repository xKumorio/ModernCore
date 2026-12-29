// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// Pure decision policy for 3D camera reprojection of screen-space RHW draws during Replay frames.
// Genuine 3D RHW sprites (coronas, sun, 2dfx) are drawn with ZWRITEENABLE=0 before any 2D RHW Z-mask.
// Full-screen maps and custom radar frames (e.g. Amazing Online / GTA pause map) first write a 2D
// Z-buffer mask (isRhw && ZENABLE && ZWRITEENABLE) and then clip map tiles with Z=(1,0,LESSEQUAL).
// Once a 2D RHW Z-mask is active on the main target (until the next 3D Z-write pass or Z-clear),
// RHW draws MUST NOT be 3D-reprojected.
inline constexpr uint32_t kD3dCmpAlways = 8u;
inline constexpr uint32_t kD3dBlendOne  = 2u;

inline constexpr bool ShouldReprojRhwDraw(bool w2dSuppress, uint32_t radarMode, bool sawRhwZMask,
                                          uint32_t zEnable, uint32_t zFunc,
                                          uint32_t alphaBlend, uint32_t destBlend) noexcept
{
	if (w2dSuppress || radarMode != 0u || sawRhwZMask)
		return false;
	const bool zTested  = (zEnable != 0u && zFunc != kD3dCmpAlways);
	const bool additive = (alphaBlend != 0u && destBlend == kD3dBlendOne);
	return zTested || additive;
}

inline constexpr bool StepW2dSuppressDepth(uint32_t &depth, bool push) noexcept
{
	if (push) {
		if (depth < 0xFFFFFFFFu) ++depth;
	} else if (depth > 0u) {
		--depth;
	}
	return depth != 0u;
}

inline constexpr bool NextSawRhwZMask(bool curSawRhwZMask, bool onMainRt, bool isRhw,
                                      bool isPersp3d, uint32_t zEnable, uint32_t zWriteEnable) noexcept
{
	if (!onMainRt)
		return curSawRhwZMask;
	const bool zWriteOn = (zEnable != 0u && zWriteEnable != 0u);
	if (isRhw && zWriteOn)
		return true;
	if (!isRhw && isPersp3d && zWriteOn)
		return false;
	return curSawRhwZMask;
}

} // namespace mc::gfx
