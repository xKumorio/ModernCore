// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include "sim/replay_frustum.h"
#include "input/camera_mode.h"
#include "core/math_consts.h"

namespace {
mc::sim::ReplayFrustum g_wide;
constexpr float kDegToRad = mc::math::kDegToRad;  // was named kRad: the value is pi/180, degrees to radians
int g_failures = 0;

void Check(bool ok, const char *reason)
{
	if (!ok) {
		fprintf(stderr, "[FAIL] #21 %s\n", reason);
		++g_failures;
	}
}

void Scan(float yaw, uint32_t simHz = 100, bool retained = true, bool replay = true)
{
	g_wide.Update(simHz, retained, replay, sinf(yaw * kDegToRad), cosf(yaw * kDegToRad));
}

bool CoversBuilding(float bearing)
{
	// A 10 m wide facade on the live view axis, 80 m from the capture camera, 70 degree FOV.
	const float forward = 80.0f * cosf(bearing * kDegToRad);
	const float side = 80.0f * sinf(fabsf(bearing) * kDegToRad);
	const float planeDistance = side * cosf(35.0f * kDegToRad) - forward * sinf(35.0f * kDegToRad);
	return planeDistance <= g_wide.ExpandedRadius(5.0f, forward);
}
}

int main()
{
	// Arizona #63179, frames 382995-382996. Replay still draws 382996 after the next camera publish.
	Scan(-101.70f);
	Check(g_wide.sectorRad == 0 && !CoversBuilding(60.83f), "initial capture must stay narrow");
	Scan(-81.78f);
	Check(CoversBuilding(-20.95f - (-81.78f)), "CPU rejected a building centered in Replay at +60.83 degrees");
	Check(g_wide.sectorRad == 1, "turn must include adjacent sectors");
	Scan(-81.78f);
	Check(g_wide.sectorRad == 0 && !CoversBuilding(60.83f), "stationary camera kept the turn expansion");
	Scan(-101.70f);
	Check(CoversBuilding(-60.83f), "opposite turn rejected the same building");
	Scan(-36.44f);
	Scan(72.40f);
	Check(g_wide.sectorRad == 1 && g_wide.nearShellR == 42.0f && g_wide.nearPad == 24.0f,
	      "108.84 degree turn exceeded the existing low-frequency budget");
	Scan(179.0f);
	Scan(-179.0f);
	Check(g_wide.sectorRad == 0 && !CoversBuilding(60.83f), "heading wrap looked like a full turn");
	Scan(0.0f, 100, true, false);
	Check(g_wide.sectorRad == 0 && !CoversBuilding(60.83f), "1:1 rendering should not expand for turns");
	Scan(120.0f, 100, false);
	Scan(-20.0f, 100, false);
	Check(g_wide.sectorRad == 0 && g_wide.nearShellR == 0.0f, "passthrough should retain its narrow guard");
	Scan(100.0f);
	Check(g_wide.sectorRad == 0, "passthrough left a stale heading");
	g_wide = {};
	Check(g_wide.nearShellR == 0 && g_wide.guardSin == 0 && g_wide.sectorRad == 0, "interpolation disabled");
	Scan(-20.0f);
	Check(g_wide.sectorRad == 0, "stale turn after interpolation resumed");
	Scan(-20.0f, 30);
	Check(g_wide.sectorRad == 1 && g_wide.nearShellR == 42.0f, "low SimHz lost its existing guard");
	for (int retained = 0; retained < 2; ++retained) {
		Scan(55.0f, 20, retained != 0, false);
		Check(g_wide.sectorRad == 0 && g_wide.nearShellR == 0.0f && g_wide.ExpandedRadius(5.0f, 80.0f) == 5.0f,
		      "inactive 20 Hz replay scanned adjacent sectors or widened the scene");
		Scan(-55.0f, 100, retained != 0);
		Check(g_wide.sectorRad == 0, "inactive camera polluted the next replay heading");
		Scan(25.0f, 20, retained != 0);
		Check(g_wide.sectorRad == 1 && g_wide.nearShellR >= 42.0f, "20 Hz replay lost its guard on resume");
	}
	alignas(4) uint8_t camera[0x174 + 3 * 0x238]{};
	camera[0x174 + 0x00c] = 4;
	camera[0x174 + 0x238 + 0x00c] = 15;
	camera[0x174 + 2 * 0x238 + 0x00c] = 3;
	for (int slot : {1, 0, 1, 2, 3}) {
		camera[0x059] = static_cast<uint8_t>(slot);
		Scan(30.0f, 20, true, mc::input::ActiveCameraSupportsReplay(camera));
		Check(g_wide.sectorRad == ((slot == 0 || slot == 2) ? 1 : 0), "guard used the wrong active camera");
	}
	// Amazing Online (#319/#528052): exclude peds and clump objects from ReplayFrustum expansion while
	// keeping buildings, rigid atomic objects, vehicles, and all non-Amazing games expanded.
	using mc::sim::ShouldApplyWideReplayFrustum;
	Check(!ShouldApplyWideReplayFrustum(true, 3u, 2u), "Amazing ped must use real frustum");
	Check(!ShouldApplyWideReplayFrustum(true, 3u, 0u), "Amazing ped without rwObj must use real frustum");
	Check(!ShouldApplyWideReplayFrustum(true, 4u, 2u), "Amazing clump CObject must use real frustum");
	Check(ShouldApplyWideReplayFrustum(true, 4u, 1u), "Amazing atomic CObject must keep wide guard");
	Check(ShouldApplyWideReplayFrustum(true, 1u, 1u), "Amazing building must keep wide guard");
	Check(ShouldApplyWideReplayFrustum(true, 2u, 2u), "Amazing vehicle must keep wide guard");
	Check(ShouldApplyWideReplayFrustum(false, 3u, 2u), "Non-Amazing ped must keep wide guard");
	Check(ShouldApplyWideReplayFrustum(false, 4u, 2u), "Non-Amazing clump CObject must keep wide guard");
	if (g_failures) return 1;
	printf("replay_frustum: PASS\n");
	return 0;
}
