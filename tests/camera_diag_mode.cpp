// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "input/camera_diag_mode.h"
#include <cstdio>

using mc::input::CameraDiagModeTracker;

int main()
{
	bool ok = true;

	// A fresh tracker logs the first observation, including "unknown" (-1) and "not sampled" (-2).
	{
		CameraDiagModeTracker t;
		if (!t.ShouldLog(-1, -1)) ok = false;
		if (t.ShouldLog(-1, -1)) ok = false;   // unchanged pair is not logged twice
		if (!t.ShouldLog(53, -1)) ok = false;  // mode change
		if (!t.ShouldLog(53, 0)) ok = false;   // spectating change only
		if (t.ShouldLog(53, 0)) ok = false;
	}

	// A tracker that was reset logs the same pair again (debug session toggled off and back on).
	{
		CameraDiagModeTracker t;
		if (!t.ShouldLog(4, 1)) ok = false;
		if (t.ShouldLog(4, 1)) ok = false;
		t.Reset();
		if (!t.ShouldLog(4, 1)) ok = false;
	}

	// Two instances are independent: one camera cannot swallow the other's line.
	{
		CameraDiagModeTracker a, b;
		if (!a.ShouldLog(53, 0)) ok = false;
		if (!b.ShouldLog(53, 0)) ok = false;
		if (a.ShouldLog(53, 0)) ok = false;
		if (!a.ShouldLog(55, 0)) ok = false;
		if (b.ShouldLog(53, 0)) ok = false; // b still remembers its own pair
	}

	// Reset() puts the "not sampled" sentinel back, so a spectating sample of -2 is not mistaken for it.
	{
		CameraDiagModeTracker t;
		t.Reset();
		if (!t.ShouldLog(-1, -2)) ok = false;
	}

	if (!ok) { std::printf("camera_diag_mode: FAIL\n"); return 1; }
	std::printf("camera_diag_mode: OK\n");
	return 0;
}
