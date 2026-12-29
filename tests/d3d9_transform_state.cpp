// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// GetTransform answered D3D_OK with an identity matrix for every state it did not know, and SetTransform
// accepted the same states and stored nothing, so a mod with a mistyped transform enum read a believable
// identity world/view/projection back and drew with it. D3D9 rejects an unknown transform state with
// D3DERR_INVALIDCALL. The legal slots the bridge does not simulate (D3DTS_TEXTURE4..7, D3DTS_WORLDMATRIX(1..3))
// must keep working.

#include "gfx/d3d9_transform_state.h"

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

	// Slots the bridge simulates.
	CHECK(IsValidTransformState(kD3DTSView));
	CHECK(IsValidTransformState(kD3DTSProjection));
	CHECK(IsValidTransformState(kD3DTSWorld0));
	CHECK(IsValidTransformState(kD3DTSTexture0));
	CHECK(IsValidTransformState(kD3DTSTexture0 + 3u)); // D3DTS_TEXTURE3, the last simulated stage

	// Legal D3D9 slots the bridge does not simulate: accepted, never rejected.
	CHECK(IsValidTransformState(kD3DTSTexture7));
	CHECK(IsValidTransformState(kD3DTSTexture0 + 4u));
	CHECK(IsValidTransformState(kD3DTSWorld3));
	CHECK(IsValidTransformState(kD3DTSWorld255));

	// Everything else is not a transform state.
	CHECK(!IsValidTransformState(0u));
	CHECK(!IsValidTransformState(1u));  // gap before D3DTS_VIEW
	CHECK(!IsValidTransformState(4u));  // gap after D3DTS_PROJECTION
	CHECK(!IsValidTransformState(15u)); // gap before D3DTS_TEXTURE0
	CHECK(!IsValidTransformState(24u)); // first id past D3DTS_TEXTURE7
	CHECK(!IsValidTransformState(255u));
	CHECK(!IsValidTransformState(512u)); // first id past D3DTS_WORLDMATRIX(255)
	CHECK(!IsValidTransformState(0xFFFFFFFFu));

	if (g_fails == 0) printf("d3d9_transform_state: OK\n");
	return g_fails == 0 ? 0 : 1;
}
