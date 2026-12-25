// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: a client changes 1280x720 to 1920x1200 through SetVideoMode while SilentPatch is loaded.
// The GTA color filter kept its 2048x1024 copy, so a dark strip covered rows 1024..1199.
#include <cstdio>

#include "sim/postfx_raster.h"

namespace {

int g_fails = 0;

void Check(bool cond, const char *what)
{
	if (cond) return;
	++g_fails;
	fprintf(stderr, "[FAIL] %s\n", what);
}

} // namespace

int main()
{
	using mc::sim::DecidePostFxRaster;
	using Action = mc::sim::PostFxRasterAction;

	Check(DecidePostFxRaster(1920, 1200, 1920, 1200, 2048, 1024) == Action::kRebuild, "Copy too short for 1920x1200 must be rebuilt");
	Check(DecidePostFxRaster(2560, 1440, 2560, 1440, 2048, 2048) == Action::kRebuild, "Copy too narrow for 2560x1440 must be rebuilt");
	Check(DecidePostFxRaster(1280, 720, 1920, 1200, 2048, 1024) == Action::kWait, "Old camera size must not be used for the rebuild");
	Check(DecidePostFxRaster(0, 0, 1920, 1200, 2048, 1024) == Action::kWait, "Missing camera raster must wait");
	Check(DecidePostFxRaster(1920, 1200, 1920, 1200, 2048, 2048) == Action::kKeep, "Matching copy must be kept");
	Check(DecidePostFxRaster(1280, 720, 1280, 720, 2048, 2048) == Action::kKeep, "Larger copy still covers the frame");
	Check(DecidePostFxRaster(1920, 1200, 1920, 1200, 0, 0) == Action::kKeep, "GTA creates a missing copy itself");

	using mc::sim::ApplyPostFxRaster;
	using Result = mc::sim::PostFxRasterResult;
	struct Size { int w, h; };
	int rebuilds = 0;
	const auto action = DecidePostFxRaster(1920, 1200, 1920, 1200, 2048, 1024);
	const auto missing = ApplyPostFxRaster(action, 1920, 1200, [&] { ++rebuilds; return Size{}; });
	Check(missing == Result::kFailed && rebuilds == 1, "A failed allocation must not be reported as rebuilt");
	const auto small = ApplyPostFxRaster(action, 1920, 1200, [&] { ++rebuilds; return Size{2048, 1024}; });
	Check(small == Result::kFailed && rebuilds == 2, "The old raster after a rebuild is still too short");
	const auto resized = ApplyPostFxRaster(action, 1920, 1200, [&] { ++rebuilds; return Size{2048, 2048}; });
	Check(resized == Result::kRebuilt && rebuilds == 3, "A matching replacement must be accepted");
	const auto busy = ApplyPostFxRaster(Action::kWait, 1920, 1200, [&] { ++rebuilds; return Size{}; });
	Check(busy == Result::kWait && rebuilds == 3, "Wait for the game to publish the camera size");
	const auto next = DecidePostFxRaster(2560, 1440, 2560, 1440, 2048, 2048);
	const auto again = ApplyPostFxRaster(next, 2560, 1440, [&] { ++rebuilds; return Size{4096, 2048}; });
	Check(again == Result::kRebuilt && rebuilds == 4, "A second reset must validate its own camera extent");

	// Issue #351: Arizona/SilentPatch startup can leave pRasterFrontBuffer stuck at 2x2 while copying 1366x768.
	const auto tiny = DecidePostFxRaster(1366, 768, 1366, 768, 2, 2);
	Check(tiny == Action::kRebuild, "2x2 PostFx raster on 1366x768 must be rebuilt");
	const auto rebuiltTiny = ApplyPostFxRaster(tiny, 1366, 768, [&] { ++rebuilds; return Size{2048, 1024}; });
	Check(rebuiltTiny == Result::kRebuilt && rebuilds == 5, "2x2 PostFx raster rebuilds to 2048x1024");
	Check(mc::sim::IsUndersizedMainCopyStretch(2u, 2u, 1366, 768), "1366x768 copy into 2x2 target triggers PostFx sync");
	Check(!mc::sim::IsUndersizedMainCopyStretch(2048u, 1024u, 1366, 768), "2048x1024 copy target covers 1366x768");
	Check(!mc::sim::IsUndersizedMainCopyStretch(640u, 360u, 640, 360), "Intentional 640x360 bloom downsample must not trigger");

	if (g_fails == 0) {
		printf("[PASS] postfx_raster_regression: color filter copy follows the video mode\n");
		return 0;
	}
	fprintf(stderr, "[FAIL] postfx_raster_regression: %d check(s) failed\n", g_fails);
	return 1;
}
