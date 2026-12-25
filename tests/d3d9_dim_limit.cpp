// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_dim_limit.h"

#include <stdio.h>

using mc::gfx::IsOversizeDim;
using mc::gfx::IsValidSurfaceDim;
using mc::gfx::kMaxTextureDim;

static int failures = 0;

static void Check(bool got, bool want, const char *what)
{
	if (got != want) {
		printf("FAIL: %s\n", what);
		++failures;
	}
}

int main()
{
	// Exactly the advertised cap is legal, one past it is not: the caps and the check must agree,
	// otherwise a client that sizes against GetDeviceCaps is refused its own legal call.
	Check(IsValidSurfaceDim(kMaxTextureDim, kMaxTextureDim), true, "the advertised limit is accepted");
	Check(IsValidSurfaceDim(kMaxTextureDim + 1u, 1u), false, "one column past the limit is refused");
	Check(IsValidSurfaceDim(1u, kMaxTextureDim + 1u), false, "one row past the limit is refused");

	// Zero is not a dimension: D3D9 wants D3DERR_INVALIDCALL, and the surface paths clamp it to 1 today.
	Check(IsValidSurfaceDim(0u, 64u), false, "zero width is refused");
	Check(IsValidSurfaceDim(64u, 0u), false, "zero height is refused");

	// Ordinary sizes a 2004 game and its mods produce.
	Check(IsValidSurfaceDim(1u, 1u), true, "1x1 is legal");
	Check(IsValidSurfaceDim(512u, 512u), true, "512x512 is legal");
	Check(IsValidSurfaceDim(1920u, 1080u), true, "1080p is legal");
	Check(IsValidSurfaceDim(8192u, 1u), true, "wide strip at the limit is legal");

	// The size that made this check necessary: 65536x65540 A8R8G8B8 needs 17 GB, and 32-bit pitch*rows
	// arithmetic wrapped it to 1 MB.
	Check(IsValidSurfaceDim(65536u, 65540u), false, "the overflowing size is refused");
	Check(IsValidSurfaceDim(20000u, 20000u), false, "a 1.6 GB surface is refused");

	// The clamp-only variant the Create* paths use: zero is already turned into 1 there, so the only
	// question they ask is "bigger than the cap?".
	Check(IsOversizeDim(0u, 0u), false, "clamped zero is not oversize");
	Check(IsOversizeDim(kMaxTextureDim, kMaxTextureDim), false, "the cap itself is not oversize");
	Check(IsOversizeDim(kMaxTextureDim + 1u, 64u), true, "width past the cap is oversize");
	Check(IsOversizeDim(64u, kMaxTextureDim + 1u), true, "height past the cap is oversize");
	Check(IsOversizeDim(32768u, 32768u), true, "a 32768 square is oversize");

	if (failures == 0) printf("d3d9_dim_limit: OK\n");
	return failures == 0 ? 0 : 1;
}
