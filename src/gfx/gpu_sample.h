// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc::gfx {

// A GPU timestamp pair measures one frame, unless the queries straddled something that stopped the
// process: an unfocused sleep, a debugger break, a driver reset. Then the delta measures the stall.
// 250 ms is already eight frames at 30 Hz, so anything above it is never a frame on any client we run on.
constexpr float kMaxPlausibleGpuSampleMs = 250.0f;

// The presenter folds each accepted sample into an EMA at 15%, and that EMA is what adaptive
// anisotropy and the "GPU is cheap enough to replay" comparisons read, so one stall sample does not
// just print a wrong number in STAT - it changes decisions for the next seconds.
inline bool IsPlausibleGpuSampleMs(float ms)
{
	return ms >= 0.0f && ms <= kMaxPlausibleGpuSampleMs;
}

} // namespace mc::gfx
