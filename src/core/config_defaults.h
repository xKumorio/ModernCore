// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "config.h"

#include <string.h>

namespace mc {

// ResetConfigDefaults() used to assign a whole `Config{}` over g_cfg. RenderThread and SimThread
// read g_cfg without a lock, so that bulk assignment exposed a window where half the struct was
// already zeroed - for example cameraInterp = 1 next to simHz = 0, or a zeroed maxFps that removes
// the frame cap. Restoring the defaults one aligned word at a time gives every field the same
// atomicity any other settings change already has: a reader sees either the old or the new value.
//
// The list below must cover every field. tests/config_reset.cpp compares all of them field by field,
// so a wrong or missing assignment fails the build gate; a *new* Config field still has to be added
// to both places by hand (the struct has no reflection to check that automatically).
inline void ApplyConfigDefaults(Config &dst, const Config &def)
{
	dst.enabled             = def.enabled;
	dst.allowTearing        = def.allowTearing;
	dst.asyncPresent        = def.asyncPresent;
	dst.borderless          = def.borderless;
	dst.exclusiveFullscreen = def.exclusiveFullscreen;
	dst.fontAtlas           = def.fontAtlas;
	dst.d3dxGpuCopy         = def.d3dxGpuCopy;
	dst.mouseMoveThrottle   = def.mouseMoveThrottle;
	dst.retainedStatic      = def.retainedStatic;
	dst.retainedDynamic     = def.retainedDynamic;
	dst.retainedIm3D        = def.retainedIm3D;
	dst.hiZCulling          = def.hiZCulling;
	dst.ambientOcclusion    = def.ambientOcclusion;
	dst.shaderFog           = def.shaderFog;
	dst.decoupledTick       = def.decoupledTick;
	dst.rawInput1000Hz      = def.rawInput1000Hz;
	dst.cameraInterp        = def.cameraInterp;
	dst.worldTextGpu        = def.worldTextGpu;
	dst.refPoolFix          = def.refPoolFix;
	dst.staticShadowCache   = def.staticShadowCache;
	dst.occlusionOff        = def.occlusionOff;
	dst.mathSse2            = def.mathSse2;
	dst.arizonaCpuOpt       = def.arizonaCpuOpt;
	dst.hudEnabled          = def.hudEnabled;
	dst.hudToggleVk         = def.hudToggleVk;
	dst.maxFps              = def.maxFps;
	dst.simHz               = def.simHz;
	dst.pedTickHz           = def.pedTickHz;
	dst.serverFps           = def.serverFps;
	dst.autoDumpFrame       = def.autoDumpFrame;
	dst.logEnabled          = def.logEnabled;
	dst.startupDiagnostics  = def.startupDiagnostics;
	dst.telemetry           = def.telemetry;
	dst.autoHitchReport     = def.autoHitchReport;
	dst.english             = def.english;

	// Character arrays: the strings are short, so a torn read can only produce a truncated command
	// name or key label, never a dangling pointer.
	memcpy(dst.hudToggleKeyName, def.hudToggleKeyName, sizeof(dst.hudToggleKeyName));
	memcpy(dst.chatCommandName, def.chatCommandName, sizeof(dst.chatCommandName));
	dst.language = def.language;
}

} // namespace mc
