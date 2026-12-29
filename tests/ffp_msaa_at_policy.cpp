// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d11_shaders.h"

#include <cstdio>

namespace {
int g_fail = 0;

void Check(bool cond, const char *name)
{
	if (!cond) {
		std::fprintf(stderr, "FAIL: %s\n", name);
		++g_fail;
	}
}
} // namespace

int main()
{
	using mc::gfx::ShouldUseFfpMsaaAlphaTest;

	// 2x and 4x MSAA opaque/cutout 3D draws (ZENABLE=1, ZWRITEENABLE=1) keep TRSSAA (#49157).
	Check(ShouldUseFfpMsaaAlphaTest(true, 2u, false, false, false, true, 1u, 1u, D3DCMP_GREATER), "2x GREATER");
	Check(ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 1u, D3DCMP_GREATEREQUAL), "4x GREATEREQUAL");
	Check(ShouldUseFfpMsaaAlphaTest(true, 2u, false, false, false, true, 1u, 1u, D3DCMP_LESS), "2x LESS");
	Check(ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 1u, D3DCMP_LESSEQUAL), "4x LESSEQUAL");

	// 8x+ MSAA must NOT run 8x per-sample FFP TRSSAA (prevents 8x fillrate cliff on stacked MatFX snow/overdraw, #486).
	Check(!ShouldUseFfpMsaaAlphaTest(true, 8u, false, false, false, true, 1u, 1u, D3DCMP_GREATER), "8x disabled");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 16u, false, false, false, true, 1u, 1u, D3DCMP_GREATER), "16x disabled");

	// Z-write-off draws (particles, smoke, coronas, decals) never run cutout TRSSAA (matches Retained m_dsWrite).
	Check(!ShouldUseFfpMsaaAlphaTest(true, 2u, false, false, false, true, 1u, 0u, D3DCMP_GREATER), "2x zwrite=0");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 0u, D3DCMP_GREATER), "4x zwrite=0");

	// Non-MSAA, virtual GPU, 2D/RHW, no alpha-test, Z-test disabled, non-inequality alpha funcs.
	Check(!ShouldUseFfpMsaaAlphaTest(false, 4u, false, false, false, true, 1u, 1u, D3DCMP_GREATER), "rt not msaa");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 1u, false, false, false, true, 1u, 1u, D3DCMP_GREATER), "sampleCount=1");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, true, false, false, true, 1u, 1u, D3DCMP_GREATER), "virtual gpu");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, true, false, true, 1u, 1u, D3DCMP_GREATER), "rhw");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, true, true, 1u, 1u, D3DCMP_GREATER), "ortho2d");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, false, 1u, 1u, D3DCMP_GREATER), "no AT");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 0u, 1u, D3DCMP_GREATER), "zenable=0");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 1u, D3DCMP_EQUAL), "EQUAL");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 1u, D3DCMP_NOTEQUAL), "NOTEQUAL");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 1u, D3DCMP_ALWAYS), "ALWAYS");
	Check(!ShouldUseFfpMsaaAlphaTest(true, 4u, false, false, false, true, 1u, 1u, D3DCMP_NEVER), "NEVER");

	if (g_fail == 0) std::printf("ffp_msaa_at_policy: ALL PASS\n");
	return g_fail == 0 ? 0 : 1;
}
