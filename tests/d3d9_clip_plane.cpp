// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// SetClipPlane is ignored for rasterisation (no user clip planes in the D3D11 path), but the plane itself
// must still round-trip: GetClipPlane answered four zeros with D3D_OK for every index, so a save/restore
// around a custom draw read back garbage it then wrote into the next SetClipPlane. Index validation is the
// D3D9 one: D3DMAXUSERCLIPPLANES entries, D3DERR_INVALIDCALL past the limit.

#include "gfx/d3d9_clip_plane.h"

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

	CHECK(kD3D9MaxUserClipPlanes == 32u);

	// Every slot D3D9 can hold is addressable.
	CHECK(IsValidClipPlaneIndex(0u));
	CHECK(IsValidClipPlaneIndex(1u));
	CHECK(IsValidClipPlaneIndex(kD3D9MaxUserClipPlanes - 1u));

	// Past the last slot, D3D9 answers D3DERR_INVALIDCALL.
	CHECK(!IsValidClipPlaneIndex(kD3D9MaxUserClipPlanes));
	CHECK(!IsValidClipPlaneIndex(kD3D9MaxUserClipPlanes + 1u));
	CHECK(!IsValidClipPlaneIndex(0xFFFFFFFFu));

	if (g_fails == 0) printf("d3d9_clip_plane: OK\n");
	return g_fails == 0 ? 0 : 1;
}
