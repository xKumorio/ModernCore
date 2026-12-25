// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// GetRenderTargetData must refuse a destination whose size differs from the render target: the CPU fallback
// copied min(srcHeight, dstHeight) rows of min(srcPitch, dstPitch) bytes and answered D3D_OK, so a smaller
// destination received a silent crop of the top-left corner and a larger one kept its old rows untouched.

#include "gfx/d3d9_rt_copy.h"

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

	CHECK(SameSurfaceSize(512u, 512u, 512u, 512u));
	CHECK(SameSurfaceSize(1u, 1u, 1u, 1u));
	CHECK(SameSurfaceSize(1920u, 1080u, 1920u, 1080u));

	// The crop cases the fallback used to accept.
	CHECK(!SameSurfaceSize(512u, 512u, 256u, 256u));
	CHECK(!SameSurfaceSize(256u, 256u, 512u, 512u));
	CHECK(!SameSurfaceSize(512u, 512u, 512u, 256u));
	CHECK(!SameSurfaceSize(512u, 512u, 256u, 512u));
	CHECK(!SameSurfaceSize(0u, 0u, 1u, 1u));

	if (g_fails == 0) printf("d3d9_rt_copy: OK\n");
	return g_fails == 0 ? 0 : 1;
}
