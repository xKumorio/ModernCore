// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// SetCurrentTexturePalette() accepted every index, including ones the interface cannot represent, and
// SetPaletteEntries() reported success for a null entry pointer.

#include "gfx/d3d9_palette.h"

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

	CHECK(kMaxTexturePaletteIndex == 65535u);
	CHECK(IsValidTexturePaletteIndex(0u));
	CHECK(IsValidTexturePaletteIndex(1u));
	CHECK(IsValidTexturePaletteIndex(255u));
	CHECK(IsValidTexturePaletteIndex(65535u));

	// One past the last index a WORD can hold.
	CHECK(!IsValidTexturePaletteIndex(65536u));
	CHECK(!IsValidTexturePaletteIndex(70000u));
	CHECK(!IsValidTexturePaletteIndex(0xFFFFFFFFu));

	if (g_fails == 0) printf("d3d9_palette: OK\n");
	return g_fails == 0 ? 0 : 1;
}
