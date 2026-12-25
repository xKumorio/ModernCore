// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_buffer_size.h"

#include <stdio.h>

using mc::gfx::AlignUp16Fits;
using mc::gfx::kMaxBufferBytes;

static int failures = 0;

static void CheckAlign(uint32_t len, bool wantOk, uint32_t wantAligned, const char *what)
{
	uint32_t got = 0xDEADBEEFu;
	const bool ok = AlignUp16Fits(len, got);
	if (ok != wantOk || (ok && got != wantAligned)) {
		printf("FAIL: %s (len=%u ok=%d aligned=%u, want ok=%d aligned=%u)\n", what, len, ok ? 1 : 0, got,
		       wantOk ? 1 : 0, wantAligned);
		++failures;
	}
}

int main()
{
	// Ordinary lengths keep the exact same rounding as before the fix.
	CheckAlign(64u, true, 64u, "already aligned stays");
	CheckAlign(1u, true, 16u, "one byte rounds to 16");
	CheckAlign(17u, true, 32u, "17 rounds to 32");
	CheckAlign(0x1000u, true, 0x1000u, "4 KB stays");

	// The last length that still rounds without wrapping, and the first one that does not.
	CheckAlign(kMaxBufferBytes, true, kMaxBufferBytes, "the last representable length is accepted");
	CheckAlign(kMaxBufferBytes + 1u, false, 0u, "0xFFFFFFF1 would wrap and is refused");
	CheckAlign(0xFFFFFFFFu, false, 0u, "0xFFFFFFFF would wrap and is refused");

	// Before the fix these produced ByteWidth 0 / 8 while the object still claimed 4 GB.
	uint32_t wrapped = 1u;
	const bool ok = AlignUp16Fits(0xFFFFFFFFu, wrapped);
	if (ok) {
		printf("FAIL: 0xFFFFFFFF was accepted, aligned=%u\n", wrapped);
		++failures;
	}

	if (failures == 0) printf("d3d9_buffer_size: OK\n");
	return failures == 0 ? 0 : 1;
}
