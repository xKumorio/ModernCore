// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "config.h"
#include <stdio.h>

namespace mc {

struct ConfigFlagName { const char *name; bool Config::*field; };
struct ConfigRateName { const char *name; uint32_t Config::*field; };

inline constexpr ConfigFlagName kLoggedFlags[] = {
	{ "Tear", &Config::allowTearing }, { "Async", &Config::asyncPresent }, { "GpuPace", &Config::gpuPace },
	{ "Bdl", &Config::borderless },
	{ "Fse", &Config::exclusiveFullscreen }, { "Font", &Config::fontAtlas }, { "D3dxCopy", &Config::d3dxGpuCopy },
	{ "RetStatic", &Config::retainedStatic }, { "RetDynamic", &Config::retainedDynamic }, { "RetIm3D", &Config::retainedIm3D },
	{ "HiZ", &Config::hiZCulling }, { "Fog", &Config::shaderFog }, { "Decoupled", &Config::decoupledTick },
	{ "Raw1000", &Config::rawInput1000Hz }, { "CamInterp", &Config::cameraInterp }, { "Mips", &Config::worldMips },
	{ "PoseDelay", &Config::cameraPoseDelay },
	{ "WorldText", &Config::worldTextGpu }, { "RefPool", &Config::refPoolFix }, { "ShadowCache", &Config::staticShadowCache },
	{ "OcclOff", &Config::occlusionOff }, { "Sse2", &Config::mathSse2 }, { "ArzCpu", &Config::arizonaCpuOpt },
	{ "Hud", &Config::hudEnabled },
};
inline constexpr ConfigRateName kLoggedRates[] = {
	{ "SimHz", &Config::simHz }, { "PedTick", &Config::pedTickHz }, { "MaxFps", &Config::maxFps }, { "AO", &Config::ambientOcclusion },
	{ "Aniso", &Config::minAnisotropy },
};

inline Config g_bootConfig{}; // As logged at boot, later changes are compared with it.

namespace detail {
inline void AppendConfigText(size_t cap, size_t &pos, int written)
{
	if (written <= 0) return;
	pos += static_cast<size_t>(written);
	if (pos >= cap) pos = cap - 1u; // Cut, still terminated.
}
} // namespace detail

// "SimHz 100->240 CamInterp 1->0". Returns false and an empty string when nothing logged has changed.
inline bool FormatConfigChanges(const Config &before, const Config &after, char *out, size_t cap)
{
	if (!out || cap == 0u) return false;
	out[0] = '\0';
	size_t pos = 0u;
	for (const auto &r : kLoggedRates)
		if (before.*r.field != after.*r.field)
			detail::AppendConfigText(cap, pos, snprintf(out + pos, cap - pos, "%s%s %u->%u", pos ? " " : "", r.name, before.*r.field, after.*r.field));
	for (const auto &f : kLoggedFlags)
		if (before.*f.field != after.*f.field)
			detail::AppendConfigText(cap, pos, snprintf(out + pos, cap - pos, "%s%s %d->%d", pos ? " " : "", f.name, before.*f.field ? 1 : 0, after.*f.field ? 1 : 0));
	return pos != 0u;
}

// Every value that differs from the defaults, so one line tells how the player has set the mod up.
inline bool FormatConfigCustom(const Config &cfg, char *out, size_t cap) { return FormatConfigChanges(Config{}, cfg, out, cap); }

} // namespace mc
