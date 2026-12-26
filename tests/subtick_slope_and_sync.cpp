// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "sim/subtick_policy.h"

#include <cstdio>

int main()
{
	using namespace mc::sim;
	int fail = 0;
	auto check = [&](bool ok, const char *name) {
		if (!ok) {
			std::printf("FAIL: %s\n", name);
			++fail;
		}
	};

	// Vanilla CPed::PreRenderAfterTest (0x5E661E..0x5E6653) slope pitch predicate (#429/#455491).
	check(!ShouldApplyPedSlopePitch(0x08u, 0u, 0.3f, true), "skipSlope suppresses PitchForSlope");
	check(ShouldApplyPedSlopePitch(0x08u, 0u, 0.0f, false), "ikFlags bit 0x08 triggers PitchForSlope");
	check(!ShouldApplyPedSlopePitch(0x00u, 0u, 0.3f, false), "pedType 0 without 0x08 skips PitchForSlope");
	check(!ShouldApplyPedSlopePitch(0x00u, 1u, 0.3f, false), "pedType 1 without 0x08 skips PitchForSlope");
	check(!ShouldApplyPedSlopePitch(0x00u, 2u, 0.0f, false), "zero slopePitch without 0x08 skips PitchForSlope");
	check(ShouldApplyPedSlopePitch(0x00u, 2u, 0.25f, false), "pedType>1 with nonzero slopePitch triggers PitchForSlope");

	// Sync-failure early render trigger guard (#429/#455045).
	constexpr int64_t kFreq = 10000000LL;
	const int64_t per60 = kFreq / 60LL;
	const int64_t per20 = kFreq / 20LL;
	const int64_t idle3ms = (kFreq * 3LL) / 1000LL;
	check(!ShouldForceRenderOnSyncFailure(false, idle3ms, per60, kFreq),
	      "routine WASD stick change never forces early origIdle at 60Hz");
	check(!ShouldForceRenderOnSyncFailure(true, idle3ms, per60, kFreq),
	      "60Hz cadence (<=20ms) does not break schedule on sync failure");
	check(ShouldForceRenderOnSyncFailure(true, idle3ms, per20, kFreq),
	      "low-rate 20Hz SimHz still flushes urgent combat action when direct sync unavailable");
	check(!ShouldForceRenderOnSyncFailure(false, idle3ms, per20, kFreq),
	      "low-rate 20Hz SimHz does not flush routine WASD strafe");
	check(!ShouldForceRenderOnSyncFailure(true, per20 + 1000LL, per20, kFreq),
	      "CPU-bound full idle exceeding renderInterval never forces early render");

	if (fail == 0)
		std::printf("PASS subtick_slope_and_sync\n");
	return fail ? 1 : 0;
}
