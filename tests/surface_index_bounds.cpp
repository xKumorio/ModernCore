// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "sim/surface_index.h"

#include <cstdio>

using mc::sim::kSurfaceTypeCount;
using mc::sim::SurfaceIndexValid;

static_assert(kSurfaceTypeCount == 179, "1.0 US has 179 surface types");

int main()
{
	int failures = 0;
	for (int i = 0; i <= 255; ++i) {
		const bool want = i < 179;
		const bool got = SurfaceIndexValid(static_cast<uint8_t>(i));
		if (got != want) {
			++failures;
			std::printf("FAIL material %d: got %d, want %d\n", i, got, want);
		}
	}
	std::printf("%s surface index bounds\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
