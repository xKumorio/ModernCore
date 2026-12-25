// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/presenter_pace_policy.h"

#include <stdio.h>

using mc::gfx::BypassGpuPaceQuery;

static int failures = 0;

static void Check(bool ok, const char *what)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		++failures;
	}
}

int main()
{
	// Default install: hardware GPU keeps the pacing wait, exactly as before this change.
	Check(!BypassGpuPaceQuery(true, false, false), "hardware GPU with GpuPace=1 paces");

	// GpuPace=0 is the opt-out for measuring what the wait costs (1.72 of 2.58 ms in the 2060 SUPER log).
	Check(BypassGpuPaceQuery(false, false, false), "GpuPace=0 bypasses on a hardware GPU");
	Check(BypassGpuPaceQuery(false, true, false), "GpuPace=0 bypasses on a virtual GPU");
	Check(BypassGpuPaceQuery(false, false, true), "GpuPace=0 bypasses on Apple Metal");

	// Pre-existing behaviour must survive the refactor: virtual GPUs bypass, Apple Metal does not,
	// because DO_NOT_WAIT starves the queue on real hardware (#1487/#1520).
	Check(BypassGpuPaceQuery(true, true, false), "virtual GPU still bypasses by default");
	Check(!BypassGpuPaceQuery(true, true, true), "Apple Metal still paces by default");

	if (failures == 0) printf("gpu_pace_opt_out: OK\n");
	return failures == 0 ? 0 : 1;
}
