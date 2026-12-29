// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "retained/rw_quat_math.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace {

unsigned g_failures = 0;
unsigned g_printed = 0;

uint32_t Bits(float value)
{
	uint32_t bits = 0;
	std::memcpy(&bits, &value, sizeof(bits));
	return bits;
}

float FromBits(uint32_t bits)
{
	float value = 0.0f;
	std::memcpy(&value, &bits, sizeof(value));
	return value;
}

void Fail(const char *label, float input, uint16_t actual, uint16_t expected)
{
	++g_failures;
	if (g_printed++ >= 20u) return;
	std::printf("FAIL %s: input=0x%08X (%.9g), actual=0x%04X, expected=0x%04X\n",
	            label, static_cast<unsigned>(Bits(input)), static_cast<double>(input),
	            static_cast<unsigned>(actual), static_cast<unsigned>(expected));
}

// Independent arithmetic reference: a float is exact in double, and every scale here is a power of
// two, so the quotient and its fraction are exact too. This deliberately does not reuse the production
// bit-shifting algorithm. Overflow keeps ModernCore's existing finite-clamp policy; NaN keeps its +0 policy.
uint16_t ReferenceHalf(float input)
{
	const uint32_t sign = (Bits(input) >> 16u) & 0x8000u;
	if (std::isnan(input)) return 0u;
	if (std::isinf(input)) return static_cast<uint16_t>(sign | 0x7BFFu);
	const double value = std::fabs(static_cast<double>(input));
	if (value == 0.0) return static_cast<uint16_t>(sign);
	if (value > 65504.0) return static_cast<uint16_t>(sign | 0x7BFFu);

	const bool subnormal = value < 6.103515625e-05; // 2^-14
	double step = 0.0;
	int halfExp = 0;
	if (subnormal) {
		step = std::ldexp(1.0, -24);
	} else {
		int e = 0;
		std::frexp(value, &e);
		step = std::ldexp(1.0, e - 11);
		halfExp = e + 14;
	}
	const double scaled = value / step;
	const double lower = std::floor(scaled);
	uint32_t quant = static_cast<uint32_t>(lower);
	const double fraction = scaled - lower;
	if (fraction > 0.5 || (fraction == 0.5 && (quant & 1u) != 0u)) ++quant;

	uint32_t encoded = 0;
	if (subnormal) {
		// Rounding the largest subnormal upward produces 0x0400, the minimum normal encoding.
		encoded = quant;
	} else {
		if (quant == 2048u) { quant = 1024u; ++halfExp; }
		if (halfExp >= 31) return static_cast<uint16_t>(sign | 0x7BFFu);
		encoded = (static_cast<uint32_t>(halfExp) << 10u) | (quant - 1024u);
	}
	return static_cast<uint16_t>(sign | encoded);
}

void CheckReference(float input, const char *label)
{
	const uint16_t actual = mc::retained::FloatToHalf(input);
	const uint16_t expected = ReferenceHalf(input);
	if (actual != expected) Fail(label, input, actual, expected);
}

void ExpectBits(uint32_t input, uint16_t expected, const char *label)
{
	const float value = FromBits(input);
	const uint16_t reference = ReferenceHalf(value);
	if (reference != expected) Fail("reference vector", value, reference, expected);
	const uint16_t actual = mc::retained::FloatToHalf(value);
	if (actual != expected) Fail(label, value, actual, expected);
}

double HalfValue(uint32_t half)
{
	const uint32_t exp = (half >> 10u) & 0x1Fu;
	const uint32_t mant = half & 0x3FFu;
	if (!exp) return std::ldexp(static_cast<double>(mant), -24);
	return std::ldexp(static_cast<double>(1024u + mant), static_cast<int>(exp) - 25);
}

} // namespace

int main()
{
	ExpectBits(0x00000000u, 0x0000u, "positive zero");
	ExpectBits(0x80000000u, 0x8000u, "negative zero keeps its sign");
	ExpectBits(0x3F800000u, 0x3C00u, "one");
	ExpectBits(0xBF800000u, 0xBC00u, "negative one");
	ExpectBits(0x3DCCCCCDu, 0x2E66u, "0.1f");
	ExpectBits(0x38800000u, 0x0400u, "minimum normal half");
	ExpectBits(0x38000000u, 0x0200u, "2^-15 is a subnormal, not zero");
	ExpectBits(0xB8000000u, 0x8200u, "negative subnormal keeps its sign");
	ExpectBits(0x33800000u, 0x0001u, "minimum subnormal half");
	ExpectBits(0x33000000u, 0x0000u, "half of the minimum subnormal ties to even zero");
	ExpectBits(0x33000001u, 0x0001u, "just above the zero/subnormal midpoint rounds up");
	ExpectBits(0x32FFFFFFu, 0x0000u, "just below the zero/subnormal midpoint rounds down");
	ExpectBits(0x387FC000u, 0x03FFu, "largest subnormal half");
	ExpectBits(0x387FE000u, 0x0400u, "subnormal/normal midpoint ties to even minimum normal");
	ExpectBits(0x387FDFFFu, 0x03FFu, "just below the subnormal/normal midpoint");
	ExpectBits(0x387FE001u, 0x0400u, "just above the subnormal/normal midpoint");
	ExpectBits(0x33C00000u, 0x0002u, "odd/even subnormal midpoint ties to even");
	ExpectBits(0x34200000u, 0x0002u, "even/odd subnormal midpoint ties to even");
	ExpectBits(0x3F801000u, 0x3C00u, "normal midpoint below one ties to even");
	ExpectBits(0xBF801000u, 0xBC00u, "negative normal midpoint ties to even");
	ExpectBits(0x3F803000u, 0x3C02u, "second normal midpoint ties to even");
	ExpectBits(0x477FE000u, 0x7BFFu, "largest finite half");
	ExpectBits(0x477FF000u, 0x7BFFu, "finite overflow keeps the clamp policy");
	ExpectBits(0x7F800000u, 0x7BFFu, "positive infinity keeps the clamp policy");
	ExpectBits(0xFF800000u, 0xFBFFu, "negative infinity keeps the clamp policy");
	ExpectBits(0x7FC00000u, 0x0000u, "NaN maps to positive zero");
	ExpectBits(0xFFC00000u, 0x0000u, "negative NaN keeps the existing positive-zero policy");

	// Every adjacent finite half pair: test the exact midpoint and both adjacent float values. This
	// covers all normal binades, every subnormal boundary, carry into the next binade, and ties-to-even.
	const float inf = std::numeric_limits<float>::infinity();
	for (uint32_t half = 0; half < 0x7BFFu; ++half) {
		const float lo = static_cast<float>(HalfValue(half));
		const float hi = static_cast<float>(HalfValue(half + 1u));
		const float mid = static_cast<float>((static_cast<double>(lo) + static_cast<double>(hi)) * 0.5);
		CheckReference(mid, "adjacent-half midpoint sweep");
		CheckReference(std::nextafter(mid, 0.0f), "below adjacent-half midpoint");
		CheckReference(std::nextafter(mid, inf), "above adjacent-half midpoint");
	}

	// Deterministic bit-pattern coverage includes float subnormals, signs, infinities and NaNs.
	uint32_t state = 0xC0FFEE11u;
	for (unsigned i = 0; i < 20000u; ++i) {
		state = state * 1664525u + 1013904223u;
		CheckReference(FromBits(state), "deterministic float-bit sweep");
	}

	if (!g_failures) std::puts("float16 conversion: explicit boundaries, 95,229 midpoint cases and 20,000 bit patterns PASS");
	else std::printf("float16 conversion: %u failures\n", g_failures);
	return g_failures ? 1 : 0;
}
