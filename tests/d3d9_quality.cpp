// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// The texture-quality overrides feed D3D11_SAMPLER_DESC directly: MaxAnisotropy outside 1..16 and a mip bias
// outside the cached quantization range would create an invalid sampler and silently fall back to the blit one.

#include "gfx/d3d9_quality.h"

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

	// Anisotropy snaps up to the next legal tier and never leaves 1..16.
	CHECK(SnapAnisotropyTier(0u) == 1u);
	CHECK(SnapAnisotropyTier(1u) == 1u);
	CHECK(SnapAnisotropyTier(2u) == 2u);
	CHECK(SnapAnisotropyTier(3u) == 4u);
	CHECK(SnapAnisotropyTier(4u) == 4u);
	CHECK(SnapAnisotropyTier(5u) == 8u);
	CHECK(SnapAnisotropyTier(8u) == 8u);
	CHECK(SnapAnisotropyTier(9u) == 16u);
	CHECK(SnapAnisotropyTier(16u) == 16u);
	CHECK(SnapAnisotropyTier(1000u) == 16u);

	// Mip bias is quarter steps in +/-2.0 mips.
	CHECK(ClampMipBiasQ4(0) == 0);
	CHECK(ClampMipBiasQ4(4) == 4);
	CHECK(ClampMipBiasQ4(-4) == -4);
	CHECK(ClampMipBiasQ4(8) == 8);
	CHECK(ClampMipBiasQ4(-8) == -8);
	CHECK(ClampMipBiasQ4(9) == 8);
	CHECK(ClampMipBiasQ4(-9) == -8);
	CHECK(ClampMipBiasQ4(100) == 8);
	CHECK(ClampMipBiasQ4(-100) == -8);

	if (g_fails == 0) printf("d3d9_quality: OK\n");
	return g_fails == 0 ? 0 : 1;
}
