// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// GetDeviceCaps reported MaxTextureBlendStages = 8 on the fallback path and 4 on the parent path, while
// m_tss only has four slots: writes to stages 4..7 were dropped and read back as D3DERR_INVALIDCALL.

#include "gfx/d3d9_stage_limit.h"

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

	CHECK(kTextureBlendStages == 4u);

	// The four stages that exist.
	CHECK(IsValidTextureBlendStage(0u));
	CHECK(IsValidTextureBlendStage(1u));
	CHECK(IsValidTextureBlendStage(2u));
	CHECK(IsValidTextureBlendStage(3u));

	// Everything the old caps advertised but the arrays never held.
	CHECK(!IsValidTextureBlendStage(4u));
	CHECK(!IsValidTextureBlendStage(7u));
	CHECK(!IsValidTextureBlendStage(8u));
	CHECK(!IsValidTextureBlendStage(0xFFFFFFFFu));

	if (g_fails == 0) printf("d3d9_stage_limit: OK\n");
	return g_fails == 0 ? 0 : 1;
}
