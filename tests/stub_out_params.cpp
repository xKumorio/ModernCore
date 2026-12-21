// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/stub_out_params.h"

#include <cstdio>

using namespace mc::gfx;

static int failures;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; std::printf("FAIL %s\n", message); }
}

int main()
{
	// The caps are the D3D9 maxima: a count above them is not a legitimate request, and zeroing
	// past them would write outside what the device could hand out.
	Check(kMaxVertexShaderConst == 256u, "vertex shader constants cap is the D3D9 maximum");
	Check(kMaxPixelShaderConst == 224u, "pixel shader constants cap is the D3D9 maximum");
	Check(kPaletteEntries == 256u, "a D3D9 palette holds 256 entries");
	Check(kClipPlanes == 6u, "D3D9 exposes six user clip planes");

	// Ordinary request: exactly what was asked for, no rounding to the cap.
	Check(ClampVectorCount(3u, kMaxVertexShaderConst) == 3u, "a small request is not padded");
	Check(ShaderConstantBytes(3u, kMaxVertexShaderConst) == 48u, "three vectors are 48 bytes");

	// Boundaries: at the cap, and past it.
	Check(ClampVectorCount(256u, kMaxVertexShaderConst) == 256u, "the cap itself is allowed");
	Check(ClampVectorCount(257u, kMaxVertexShaderConst) == 256u, "one past the cap is clamped");
	Check(ShaderConstantBytes(4096u, kMaxVertexShaderConst) == 4096u,
	      "an absurd count zeroes only the cap, not 64 KiB");

	// Degenerate requests must not turn into a negative or huge length.
	Check(ClampVectorCount(0u, kMaxPixelShaderConst) == 0u, "zero stays zero");
	Check(ShaderConstantBytes(0u, kMaxPixelShaderConst) == 0u, "and covers no bytes");
	Check(ClampVectorCount(0xFFFFFFFFu, kMaxPixelShaderConst) == kMaxPixelShaderConst,
	      "UINT_MAX clamps to the cap instead of overflowing the byte count");
	Check(ShaderConstantBytes(0xFFFFFFFFu, kMaxPixelShaderConst) == 224u * 16u, "bytes follow the clamp");

	if (!failures) std::puts("Stub out-parameters: PASS");
	return failures ? 1 : 0;
}
