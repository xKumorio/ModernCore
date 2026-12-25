// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_slice_math.h"

#include <stdio.h>

using mc::gfx::kMaxCpuSliceBytes;
using mc::gfx::SliceBytesFits;

static int failures = 0;

static void Check(uint32_t pitch, uint32_t rows, bool wantOk, uint64_t wantBytes, const char *what)
{
	uint32_t got = 0xDEADBEEFu;
	const bool ok = SliceBytesFits(pitch, rows, got);
	if (ok != wantOk || (ok && static_cast<uint64_t>(got) != wantBytes)) {
		printf("FAIL: %s (pitch=%u rows=%u ok=%d bytes=%u, want ok=%d bytes=%llu)\n", what, pitch, rows,
		       ok ? 1 : 0, got, wantOk ? 1 : 0, static_cast<unsigned long long>(wantBytes));
		++failures;
	}
}

int main()
{
	// Ordinary surfaces keep the exact size they had; the arithmetic only gained range.
	Check(4u, 1u, true, 4u, "1x1 A8R8G8B8");
	Check(2048u, 1024u, true, 2097152u, "1024x1024 A8R8G8B8");
	Check(7680u, 4320u, true, 33177600u, "4K backbuffer");

	// The advertised maximum is still a legal surface: the caps and this limit must agree, and they only do
	// while the limit is derived from kMaxTextureDim rather than restated.
	Check(32768u, 8192u, true, 268435456u, "8192x8192 A8R8G8B8");
	Check(48000u, 12000u, true, 576000000u, "12000x12000 stays legal under the 16384 cap");
	Check(65536u, 16384u, true, kMaxCpuSliceBytes, "16384x16384 A8R8G8B8 is exactly the limit");
	Check(65536u, 16385u, false, 0u, "one row past the limit is refused");

	// The case that motivated the fix: 17 180 000 256 used to wrap to 1 048 576.
	Check(262144u, 65540u, false, 0u, "65536x65540 is refused, not wrapped");
	Check(80000u, 20000u, false, 0u, "20000x20000 (1.6 GB) is refused");

	// A pitch big enough that even one row cannot be represented.
	Check(0xFFFFFFFFu, 2u, false, 0u, "pitch * 2 that cannot fit 32 bits is refused");
	Check(0xFFFFFFFFu, 1u, false, 0u, "a single row past the limit is refused");

	// DXT paths pass rows = AlignUp4(h) / 4, so the same product must hold for them.
	Check(16384u, 2048u, true, 33554432u, "8192x8192 DXT1 block rows");

	if (failures == 0) printf("d3d9_slice_math: OK\n");
	return failures == 0 ? 0 : 1;
}
