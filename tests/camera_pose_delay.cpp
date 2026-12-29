// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "input/camera_pose_delay.h"
#include <cstdio>
#include <math.h>

static bool Near(float a, float b) { return fabsf(a - b) <= 1e-6f; }

int main()
{
	bool ok = true;
	// Default: the previous pose keeps its weight, so the camera glides over one Sim tick.
	if (!Near(mc::input::CameraPoseU(0.0f, true), 1.0f) || !Near(mc::input::CameraPoseU(0.25f, true), 0.75f) ||
	    !Near(mc::input::CameraPoseU(1.0f, true), 0.0f) || !Near(mc::input::CameraPoseU(-0.5f, true), 1.0f) ||
	    !Near(mc::input::CameraPoseU(3.0f, true), 0.0f))
		ok = false;
	// Switched off (/mc ab delay): both camera and world-entity alpha lock to the newest pose (zero detachment).
	for (float a : { -0.5f, 0.0f, 0.25f, 1.0f, 3.0f }) {
		if (!Near(mc::input::CameraPoseU(a, false), 0.0f)) ok = false;
		if (!Near(mc::input::WorldPoseAlpha(a, false), 1.0f)) ok = false;
	}
	if (!Near(mc::input::WorldPoseAlpha(0.25f, true), 0.25f) ||
	    !Near(mc::input::WorldPoseAlpha(1.5f, true), 1.0f))
		ok = false;
	// Same formula the camera uses for a target: u = 0 must reproduce curr, u = 1 must reproduce prev.
	const float prev[3] = { 10.0f, -4.0f, 2.0f }, curr[3] = { 13.0f, 0.0f, 2.5f };
	for (int i = 0; i < 3; ++i) {
		const float noDelay = curr[i] + (prev[i] - curr[i]) * mc::input::CameraPoseU(0.1f, false);
		const float delayed = curr[i] + (prev[i] - curr[i]) * mc::input::CameraPoseU(0.0f, true);
		if (!Near(noDelay, curr[i]) || !Near(delayed, prev[i])) ok = false;
	}
	if (!ok) {
		std::fprintf(stderr, "camera_pose_delay: FAIL\n");
		return 1;
	}
	std::printf("camera_pose_delay: PASS\n");
	return 0;
}
