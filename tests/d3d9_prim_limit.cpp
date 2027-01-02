// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Draw entry points size CPU copies and fan expansions from PrimitiveCount. A large count, stride, or
// start index can wrap the byte math, leaving a tiny allocation while the original values still drive the
// copy loop or GPU draw. D3D9 rejects PrimitiveCount above the MaxPrimitiveCount it advertises.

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

	// Indexed source ranges use the required index count, not a wrapping 32-bit byte offset.
	CHECK(IndexedRangeFits(0u, 12u, 2u, 24u));
	CHECK(IndexedRangeFits(9u, 3u, 2u, 24u));
	CHECK(!IndexedRangeFits(10u, 3u, 2u, 24u));
	CHECK(!IndexedRangeFits(11u, 4u, 2u, 24u));
	CHECK(!IndexedRangeFits(12u, 1u, 2u, 24u));
	CHECK(!IndexedRangeFits(0x80000000u, 3u, 2u, 24u));
	CHECK(IndexedRangeFits(0u, 3u, 4u, 12u));
	CHECK(!IndexedRangeFits(0u, 4u, 4u, 12u));
	CHECK(!IndexedRangeFits(0u, 1u, 3u, 24u));
	CHECK(IndexedRangeFits(0x3FFFFFFEu, 1u, 4u, 0xFFFFFFFFu));
	CHECK(!IndexedRangeFits(0x3FFFFFFFu, 1u, 4u, 0xFFFFFFFFu));
	CHECK(!IndexedRangeFits(0u, 0xFFFFFFFFFFFFFFFFull, 2u, 24u));

	// Degenerate but not a wrap.
	CHECK(MulFitsU32(0u, 0xFFFFFFFFu));
	CHECK(MulFitsU32(0xFFFFFFFFu, 1u));
	CHECK(MulFitsU32(12345u, 0u));

	uint32_t fanBytes = 123u;
	CHECK(IndexedFanRangeFits(0u, 1u, 2u, 6u, fanBytes) && fanBytes == 6u);
	CHECK(IndexedFanRangeFits(3u, 2u, 4u, 28u, fanBytes) && fanBytes == 24u);
	CHECK(IndexedFanRangeFits(0u, kD3D9MaxPrimitiveCount, 2u,
	                          (kD3D9MaxPrimitiveCount + 2u) * 2u, fanBytes) &&
	      fanBytes == kD3D9MaxPrimitiveCount * 6u);
	CHECK(IndexedFanRangeFits(0u, kD3D9MaxPrimitiveCount, 4u,
	                          (kD3D9MaxPrimitiveCount + 2u) * 4u, fanBytes) &&
	      fanBytes == kD3D9MaxPrimitiveCount * 12u);
	CHECK(IndexedFanRangeFits(0u, 0x2AAAAAAAu, 2u, 0xFFFFFFFFu, fanBytes) && fanBytes == 0xFFFFFFFCu);
	CHECK(IndexedFanRangeFits(0u, 0x15555555u, 4u, 0xFFFFFFFFu, fanBytes) && fanBytes == 0xFFFFFFFCu);
	fanBytes = 123u;
	CHECK(!IndexedFanRangeFits(0u, 0x2AAAAAABu, 2u, 0xFFFFFFFFu, fanBytes) && fanBytes == 0u);
	fanBytes = 123u;
	CHECK(!IndexedFanRangeFits(0u, 0x15555556u, 4u, 0xFFFFFFFFu, fanBytes) && fanBytes == 0u);

	// These inputs made the legacy uint32_t source and destination calculations wrap to tiny sizes.
	fanBytes = 123u;
	CHECK(!IndexedFanRangeFits(0u, 0x80000001u, 2u, 6u, fanBytes) && fanBytes == 0u);
	fanBytes = 123u;
	CHECK(!IndexedFanRangeFits(0u, 0x40000001u, 4u, 12u, fanBytes) && fanBytes == 0u);
	fanBytes = 123u;
	CHECK(!IndexedFanRangeFits(0x80000000u, 1u, 2u, 6u, fanBytes) && fanBytes == 0u);
	fanBytes = 123u;
	CHECK(!IndexedFanRangeFits(0x40000000u, 1u, 4u, 12u, fanBytes) && fanBytes == 0u);
	CHECK(!IndexedFanRangeFits(0xFFFFFFFEu, 1u, 2u, 6u, fanBytes) && fanBytes == 0u);
	CHECK(!IndexedFanRangeFits(0u, 1u, 2u, 5u, fanBytes) && fanBytes == 0u);
	CHECK(!IndexedFanRangeFits(0u, 0u, 2u, 6u, fanBytes) && fanBytes == 0u);
	CHECK(!IndexedFanRangeFits(0u, 1u, 3u, 6u, fanBytes) && fanBytes == 0u);

	if (g_fails == 0) printf("d3d9_prim_limit: OK\n");
	return g_fails == 0 ? 0 : 1;
}
