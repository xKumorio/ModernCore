// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// DrawPrimitiveUP/DrawIndexedPrimitiveUP sized their arena copy as "vertexCount * stride" in uint32 and then
// emitted the original PrimitiveCount, so a large count or a large stride wrapped the byte count: a tiny
// arena block was copied and the GPU was still asked for 3 * PrimitiveCount vertices from it. D3D9 rejects
// PrimitiveCount above the MaxPrimitiveCount it advertises.

#include "gfx/d3d9_prim_limit.h"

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

	CHECK(kD3D9MaxPrimitiveCount == 1048575u);

	// Counts D3D9 accepts.
	CHECK(IsValidPrimitiveCount(0u));
	CHECK(IsValidPrimitiveCount(1u));
	CHECK(IsValidPrimitiveCount(65535u));
	CHECK(IsValidPrimitiveCount(kD3D9MaxPrimitiveCount));

	// One past the advertised limit is D3DERR_INVALIDCALL territory.
	CHECK(!IsValidPrimitiveCount(kD3D9MaxPrimitiveCount + 1u));
	CHECK(!IsValidPrimitiveCount(0x100000u));
	CHECK(!IsValidPrimitiveCount(0xFFFFFFFFu));

	// Byte math that fits: a full triangle list at 32 and at 1024 bytes per vertex.
	CHECK(MulFitsU32(3u * kD3D9MaxPrimitiveCount, 32u));
	CHECK(MulFitsU32(3u * kD3D9MaxPrimitiveCount, 1024u));

	// Byte math that would wrap.
	CHECK(!MulFitsU32(3u * kD3D9MaxPrimitiveCount, 2048u));
	CHECK(!MulFitsU32(3u * kD3D9MaxPrimitiveCount, 0xFFFFFFFFu));
	CHECK(!MulFitsU32(0xFFFFFFFFu, 2u));
	CHECK(!MulFitsU32(2u, 0x80000000u));

	// Degenerate but not a wrap.
	CHECK(MulFitsU32(0u, 0xFFFFFFFFu));
	CHECK(MulFitsU32(0xFFFFFFFFu, 1u));
	CHECK(MulFitsU32(12345u, 0u));

	if (g_fails == 0) printf("d3d9_prim_limit: OK\n");
	return g_fails == 0 ? 0 : 1;
}
