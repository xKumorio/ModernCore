// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_scissor_rect.h"
#include <cstdio>

using mc::gfx::IsValidScissorRect;
using mc::gfx::ScissorRectArea;

int main()
{
	bool ok = true;

	// Normal and negative-offset rectangles are valid.
	if (!IsValidScissorRect(0, 0, 640, 480)) ok = false;
	if (!IsValidScissorRect(-8, -8, 640, 480)) ok = false;
	if (!IsValidScissorRect(10, 10, 11, 11)) ok = false;

	// Empty (zero-width / zero-height) rectangles are valid in D3D9 so collapsed UI clip rects
	// actually clip subsequent draws instead of leaking the previous scissor rect.
	if (!IsValidScissorRect(100, 100, 100, 200)) ok = false;
	if (!IsValidScissorRect(100, 100, 200, 100)) ok = false;
	if (!IsValidScissorRect(0, 0, 0, 0)) ok = false;

	// Inverted rectangles are rejected with D3DERR_INVALIDCALL.
	if (IsValidScissorRect(640, 0, 0, 480)) ok = false;   // right < left
	if (IsValidScissorRect(0, 480, 640, 0)) ok = false;   // bottom < top
	if (IsValidScissorRect(10, 20, 9, 19)) ok = false;    // both inverted

	// Area is positive for non-empty valid rects and 0 for empty/inverted rects.
	if (ScissorRectArea(0, 0, 640, 480) != 640 * 480) ok = false;
	if (ScissorRectArea(-8, -8, 8, 8) != 256) ok = false;
	if (ScissorRectArea(100, 100, 100, 200) != 0) ok = false;
	if (ScissorRectArea(100, 100, 200, 100) != 0) ok = false;
	if (ScissorRectArea(640, 0, 0, 480) != 0) ok = false;

	if (!ok) { std::printf("d3d9_scissor_rect: FAIL\n"); return 1; }
	std::printf("d3d9_scissor_rect: OK\n");
	return 0;
}
