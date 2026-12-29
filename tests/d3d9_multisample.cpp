// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// ResolveMsaaSampleCount() walks 8 -> 4 -> 2 -> 1 until CheckMultisampleQualityLevels answers, but the
// D3DSURFACE_DESC of the created surface kept reporting the requested D3DMULTISAMPLE_TYPE, and the main
// swapchain targets kept reporting m_pp.MultiSampleType. GetDesc() therefore described a multisample
// layout the surface does not have.

#include "gfx/d3d9_multisample.h"

#include <stdio.h>

namespace {

int g_fails = 0;

void Check(bool cond, const char *what, int line)
{
	if (cond) return;
	printf("FAIL line %d: %s\n", line, what);
	++g_fails;
}

} // namespace

#define CHECK(expr) Check((expr), #expr, __LINE__)

int main()
{
	using namespace mc::gfx;

	CHECK(kD3DMultisampleNone == 0u);

	// The resolved count is the type: D3DMULTISAMPLE_TYPE values equal their sample count.
	CHECK(D3DMultisampleTypeFromCount(2u) == 2u);
	CHECK(D3DMultisampleTypeFromCount(4u) == 4u);
	CHECK(D3DMultisampleTypeFromCount(8u) == 8u);
	CHECK(D3DMultisampleTypeFromCount(16u) == 16u);

	// A single-sample surface is not multisampled, whatever was asked for.
	CHECK(D3DMultisampleTypeFromCount(1u) == kD3DMultisampleNone);
	CHECK(D3DMultisampleTypeFromCount(0u) == kD3DMultisampleNone);

	if (g_fails == 0) printf("d3d9_multisample: OK\n");
	return g_fails == 0 ? 0 : 1;
}
