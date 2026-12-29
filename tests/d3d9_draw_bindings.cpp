// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// DrawPrimitive/DrawIndexedPrimitive used to emit the draw command no matter what was bound, so a null
// stream 0 (or a null index buffer for the indexed path) reached the runtime and the geometry was dropped.

#include "gfx/d3d9_draw_bindings.h"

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

	// Non-indexed draw only needs stream 0.
	CHECK(DrawHasRequiredBindings(true, false, false));
	CHECK(DrawHasRequiredBindings(true, true, false));
	CHECK(!DrawHasRequiredBindings(false, false, false));
	CHECK(!DrawHasRequiredBindings(false, true, false));

	// Indexed draw needs both.
	CHECK(DrawHasRequiredBindings(true, true, true));
	CHECK(!DrawHasRequiredBindings(true, false, true));
	CHECK(!DrawHasRequiredBindings(false, true, true));
	CHECK(!DrawHasRequiredBindings(false, false, true));

	if (g_fails == 0) printf("d3d9_draw_bindings: OK\n");
	return g_fails == 0 ? 0 : 1;
}
