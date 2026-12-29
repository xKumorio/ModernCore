// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>

namespace mc::input {

// Weight of the previous published pose in the displayed camera. 1 = glide from the previous pose to
// the newest one over a Sim tick (default), 0 = show the newest pose only, without that tick of lag
// (/mc ab delay, session only: A/B test for "the camera feels late" reports).
inline float CameraPoseU(float alpha, bool keepTickDelay)
{
	return keepTickDelay ? (std::clamp)(1.0f - alpha, 0.0f, 1.0f) : 0.0f;
}

// Matching world-entity / subtick interpolation alpha (0 = previous pose, 1 = newest pose).
// Phase-locked to CameraPoseU() so turning /mc ab delay OFF never detaches cars/peds 1 tick behind the camera.
inline float WorldPoseAlpha(float alpha, bool keepTickDelay)
{
	return keepTickDelay ? (std::min)(alpha, 1.0f) : 1.0f;
}

} // namespace mc::input
