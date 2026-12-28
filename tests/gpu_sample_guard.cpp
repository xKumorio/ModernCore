// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/gpu_sample.h"
#include <cstdio>
#include <limits>

using mc::gfx::IsPlausibleGpuSampleMs;
using mc::gfx::kMaxPlausibleGpuSampleMs;

int main()
{
	bool ok = true;
	const auto check = [&ok](bool cond, const char *what) {
		if (!cond) { std::printf("FAIL: %s\n", what); ok = false; }
	};

	// Ordinary frames, from a 4090 at 900 FPS down to a client crawling at 8 FPS.
	check(IsPlausibleGpuSampleMs(0.0f), "zero is a sample, not a stall");
	check(IsPlausibleGpuSampleMs(1.1f), "1.1 ms frame");
	check(IsPlausibleGpuSampleMs(16.7f), "60 Hz frame");
	check(IsPlausibleGpuSampleMs(125.0f), "8 FPS frame");

	// The state the guard exists for: a pair that straddled a 4 s unfocused sleep.
	check(!IsPlausibleGpuSampleMs(557.76f), "557.76 ms from the live log is a stall, not a frame");
	check(!IsPlausibleGpuSampleMs(4003.7f), "4 s gap");
	check(!IsPlausibleGpuSampleMs(kMaxPlausibleGpuSampleMs + 0.01f), "just past the bound");
	check(IsPlausibleGpuSampleMs(kMaxPlausibleGpuSampleMs), "the bound itself is still a frame");

	// A negative delta means the queries came back out of order; it is not a fast frame.
	check(!IsPlausibleGpuSampleMs(-1.0f), "negative delta");

	// Non-finite samples must be rejected so they can never poison the EMA.
	check(!IsPlausibleGpuSampleMs(std::numeric_limits<float>::quiet_NaN()), "NaN");
	check(!IsPlausibleGpuSampleMs(std::numeric_limits<float>::infinity()), "+Inf");
	check(!IsPlausibleGpuSampleMs(-std::numeric_limits<float>::infinity()), "-Inf");

	std::printf(ok ? "ok: gpu sample guard\n" : "gpu sample guard: failures above\n");
	return ok ? 0 : 1;
}
