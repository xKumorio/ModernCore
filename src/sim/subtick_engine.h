// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {

// Built-in high-tickrate subtick engine with two modes:
// 1. Downsample Subtick (SimHz > MaxFps > 0, e.g. /mc tick 300 + /mc fps 150): paces Sim at SimHz and Render at MaxFps.
// 2. Cbug Subtick (CbugTicks > SimHz, e.g. SimHz=100 + /mc cbug 600 on foot with firearm): runs lightweight CGame::Process()
//    + keyboard/mouse polling at CbugTicks Hz with native unthrottled +C duck timing while submitting renders at SimHz
//    (100 Hz) so D3D11Presenter continues running uncapped 1000-2000+ FPS True-3D Replay in parallel.
bool InstallSubtickEngine();
void ShutdownSubtickEngine();

// True while SubtickEngine is actively pacing Sim ticks (DecoupledLoop defers pacing to it).
bool IsSubtickEngineActive();

// True ONLY in Downsample Subtick mode (SimHz > MaxFps > 0), where Presenter presents 1:1 without Replay.
// False in Cbug Subtick mode so Presenter keeps True-3D Replay active at uncapped FPS!
bool IsSubtickDownsampleActive();

// Actual render-submission rate (Hz) while SubtickEngine is active (e.g. >=60 Hz in Cbug mode), or 0 if inactive.
uint32_t GetSubtickRenderHz();

} // namespace mc::sim
