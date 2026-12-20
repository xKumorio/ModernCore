// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: a staging readback that keeps failing must be abandoned after a bounded number
// of retries, otherwise the pending-cull flag pins the adaptive two-phase Hi-Z heuristic forever.
#include "gfx/cull_stat_retry.h"

#include <stdio.h>

using namespace mc::gfx;

int main()
{
	puts("[hiz_cull_stat_retry]");
	int failures = 0;
	auto check = [&failures](bool cond, const char *what) {
		if (!cond) { ++failures; printf("  FAIL: %s\n", what); }
	};
	check(kCullStatMapFailLimit >= 2u, "limit leaves room for a transient stall");
	check(!ShouldParkCullStats(0u), "no failures never parks");
	for (uint32_t n = 1; n < kCullStatMapFailLimit; ++n)
		check(!ShouldParkCullStats(n), "a short retry run keeps waiting");
	check(ShouldParkCullStats(kCullStatMapFailLimit), "the limit parks the snapshot");
	check(ShouldParkCullStats(kCullStatMapFailLimit + 100u), "late failures still park");
	if (failures) { printf("[hiz_cull_stat_retry] %d failure(s)\n", failures); return 1; }
	puts("[hiz_cull_stat_retry] OK");
	return 0;
}
