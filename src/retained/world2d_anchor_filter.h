// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>

namespace mc::retained {

// Pure acceptance filter for CSprite::CalcScreenCoors anchors before they consume one of the
// kMaxWorld2DAnchors slots. Mods such as SALodLights.asi / Project2DFX call CalcScreenCoors
// hundreds of times per frame for off-screen and >250 m distant streetlamp coronas; without
// tight viewport bounds and a near-anchor slot reserve, those calls fill the 511-slot cap and
// silently evict SA-MP / custom nametags drawn later in the frame (#489).
inline constexpr bool IsCalcScreenAnchorInBounds(float sx, float sy, float vpW, float vpH) noexcept
{
	const float marginX = 0.25f * vpW;
	const float marginY = 0.25f * vpH;
	return sx >= -marginX && sx <= vpW + marginX &&
	       sy >= -marginY && sy <= vpH + marginY;
}

inline constexpr bool ShouldAcceptCalcScreenAnchor(float sx, float sy, float depthZ,
                                                   float vpW, float vpH,
                                                   size_t currentCount, size_t maxCount) noexcept
{
	if (currentCount >= maxCount)
		return false;
	if (!IsCalcScreenAnchorInBounds(sx, sy, vpW, vpH))
		return false;
	// Reserve the upper half of the anchor budget for near/mid-range (< 250 m) world UI
	// so distant LOD-light corona sweeps can never starve nametags or 3D labels.
	if (depthZ > 250.0f && currentCount >= (maxCount / 2u))
		return false;
	return true;
}

} // namespace mc::retained
