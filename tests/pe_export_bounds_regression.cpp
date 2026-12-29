// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdint>
#include <cstdio>

#include "core/pe_iat_bounds.h"

namespace {

int g_fails = 0;

void Check(bool condition, const char *message)
{
	if (!condition) {
		++g_fails;
		std::fprintf(stderr, "FAIL %s\n", message);
	}
}

void TestExportArrayRanges()
{
	// Names: 512 uint32_t RVAs exactly fill the second half of a 4 KiB image.
	Check(mc::PeRvaArrayRangeValid(0x1000u, 0x800u, 0x200u, 4u),
	      "an array ending exactly at imageSize remains valid");
	Check(!mc::PeRvaArrayRangeValid(0x1000u, 0x801u, 0x200u, 4u),
	      "an array one byte past imageSize is rejected");

	// The former count * 4 wrapped to zero, so the old rva + byteCount check accepted this.
	Check(!mc::PeRvaArrayRangeValid(0x1000u, 0x800u, 0x40000000u, 4u),
	      "a wrapping array byte count is rejected");
	// The former rva + count * 2 wrapped to zero even though the byte count itself was small.
	Check(!mc::PeRvaArrayRangeValid(0x1000u, 0xFFFFFFFEu, 1u, 2u),
	      "a wrapping array end RVA is rejected");
	Check(!mc::PeRvaArrayRangeValid(0xFFFFFFFFu, 1u, 0xFFFFFFFFu, 1u),
	      "a full uint32_t byte count cannot fit after a nonzero RVA");

	// The largest representable image can still contain the largest range that actually fits.
	Check(mc::PeRvaArrayRangeValid(0xFFFFFFFFu, 1u, 0xFFFFFFFEu, 1u),
	      "the largest non-wrapping uint32_t range remains valid");
	Check(!mc::PeRvaArrayRangeValid(0x1000u, 0x100u, 0u, 4u),
	      "an empty array is rejected");
	Check(!mc::PeRvaArrayRangeValid(0x1000u, 0x100u, 1u, 0u),
	      "a zero element size is rejected");
	Check(!mc::PeRvaArrayRangeValid(0x1000u, 0u, 1u, 4u),
	      "a zero array RVA is rejected");
	Check(!mc::PeRvaArrayRangeValid(0u, 0x100u, 1u, 4u),
	      "an empty image is rejected");
}

} // namespace

int main()
{
	TestExportArrayRanges();
	if (g_fails != 0) {
		std::fprintf(stderr, "pe_export_bounds_regression: %d failures\n", g_fails);
		return 1;
	}
	std::puts("pe_export_bounds_regression: OK");
	return 0;
}
