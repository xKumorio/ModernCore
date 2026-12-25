// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// SetFVF accepted an FVF with no position bits. BuildFvfDeclElements has no "no position" branch - it falls
// into the generic one and emits D3DDECLUSAGE_POSITION/FLOAT3 - so the declaration claimed the first 12 bytes
// of every vertex as a position and the call returned D3D_OK. D3D9 requires a position in the FVF and
// rejects the rest with D3DERR_INVALIDCALL.

#include "gfx/d3d9_fvf.h"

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

	CHECK(kD3DFvfPositionMask == 0x00Eu);

	// Position variants D3D9 accepts.
	CHECK(IsValidFvf(0x002u));  // D3DFVF_XYZ
	CHECK(IsValidFvf(0x004u));  // D3DFVF_XYZRHW
	CHECK(IsValidFvf(0x006u));  // D3DFVF_XYZB1
	CHECK(IsValidFvf(0x00Eu));  // D3DFVF_XYZB5
	CHECK(IsValidFvf(0x400Eu)); // D3DFVF_XYZB5 | D3DFVF_XYZW
	CHECK(IsValidFvf(0x112u));  // XYZ | TEX1
	CHECK(IsValidFvf(0x142u));  // XYZ | DIFFUSE | TEX1
	CHECK(IsValidFvf(0x0F2u));  // XYZ | NORMAL | PSIZE | DIFFUSE | SPECULAR

	// No position bits: nothing to declare a vertex position from.
	CHECK(!IsValidFvf(0x000u)); // the caller treats a plain 0 as a no-op before this check
	CHECK(!IsValidFvf(0x010u)); // NORMAL only
	CHECK(!IsValidFvf(0x040u)); // DIFFUSE only
	CHECK(!IsValidFvf(0x110u)); // TEX1 only
	CHECK(!IsValidFvf(0x0D0u)); // NORMAL | DIFFUSE | SPECULAR
	CHECK(!IsValidFvf(0x4000u)); // XYZW flag without position bits
	CHECK(!IsValidFvf(0xF00u)); // texture coordinate count only

	if (g_fails == 0) printf("d3d9_fvf: OK\n");
	return g_fails == 0 ? 0 : 1;
}
