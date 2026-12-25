// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// PrimToVertCount() (d3d_util.h) has a default that returns 0, and every Draw* entry point turns a zero
// vertex count into "return D3D_OK" - so D3DPT values outside 1..6 drew nothing and reported success.
// D3D9 rejects them with D3DERR_INVALIDCALL.

#include "gfx/d3d9_prim_type.h"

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

	// Every type D3D9 defines.
	CHECK(IsValidPrimitiveType(kD3DPtPointList));
	CHECK(IsValidPrimitiveType(kD3DPtLineList));
	CHECK(IsValidPrimitiveType(kD3DPtLineStrip));
	CHECK(IsValidPrimitiveType(kD3DPtTriangleList));
	CHECK(IsValidPrimitiveType(kD3DPtTriangleStrip));
	CHECK(IsValidPrimitiveType(kD3DPtTriangleFan));

	// The values _D3DPRIMITIVETYPE itself does not define.
	CHECK(!IsValidPrimitiveType(0u));
	CHECK(!IsValidPrimitiveType(kD3DPtTriangleFan + 1u));
	CHECK(!IsValidPrimitiveType(0x7FFFFFFFu));
	CHECK(!IsValidPrimitiveType(0xFFFFFFFFu)); // D3DPT_FORCE_DWORD

	if (g_fails == 0) printf("d3d9_prim_type: OK\n");
	return g_fails == 0 ? 0 : 1;
}
