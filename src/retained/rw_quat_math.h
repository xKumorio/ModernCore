// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/rw_types.h"

#include <emmintrin.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

namespace mc::retained {

// IEEE-754 float32 -> float16 (round-to-nearest, ties-to-even, NaN -> 0, finite clamp)
inline uint16_t FloatToHalf(float f) noexcept
{
	uint32_t x = 0u;
	memcpy(&x, &f, 4);
	const uint32_t sign = (x >> 16u) & 0x8000u;
	const uint32_t encodedExp = (x >> 23u) & 0xFFu;
	const uint32_t mant = x & 0x007FFFFFu;
	if (encodedExp == 0xFFu && mant != 0u) return 0u;
	const int32_t exp = static_cast<int32_t>(encodedExp) - 127;
	if (exp > 15) return static_cast<uint16_t>(sign | 0x7BFFu);
	if (exp < -25) return static_cast<uint16_t>(sign);

	if (exp < -14) {
		// Half subnormals are integer multiples of 2^-24. A normal float is
		// significand * 2^(exp-23), so this shift expresses it in those units.
		const uint32_t significand = (1u << 23u) | mant;
		const uint32_t shift = static_cast<uint32_t>(-exp - 1);
		uint32_t quant = significand >> shift;
		const uint32_t remainder = significand & ((1u << shift) - 1u);
		const uint32_t halfway = 1u << (shift - 1u);
		if (remainder > halfway || (remainder == halfway && (quant & 1u) != 0u)) ++quant;
		// quant == 0x400 naturally becomes the minimum normal encoding.
		return static_cast<uint16_t>(sign | quant);
	}

	uint32_t halfExp = static_cast<uint32_t>(exp + 15);
	uint32_t quant = mant >> 13u;
	const uint32_t remainder = mant & 0x1FFFu;
	if (remainder > 0x1000u || (remainder == 0x1000u && (quant & 1u) != 0u)) {
		++quant;
		if (quant == 0x400u) { quant = 0u; ++halfExp; }
	}
	if (halfExp >= 31u) return static_cast<uint16_t>(sign | 0x7BFFu);
	return static_cast<uint16_t>(sign | (halfExp << 10u) | quant);
}

// SSE2 10:10:10 signed normalized normal packer ([-1, 1] -> [-511, 511] in 3x10 bits).
inline uint32_t PackSnorm10(__m128 xyz) noexcept
{
	const __m128 clamped = _mm_min_ps(_mm_set1_ps(1.0f), _mm_max_ps(_mm_set1_ps(-1.0f), xyz));
	const __m128 bias    = _mm_or_ps(_mm_set1_ps(0.5f), _mm_and_ps(clamped, _mm_set1_ps(-0.0f)));
	const __m128i q      = _mm_cvttps_epi32(_mm_add_ps(_mm_mul_ps(clamped, _mm_set1_ps(511.0f)), bias));
	const __m128i fields = _mm_and_si128(_mm_packs_epi32(q, q), _mm_set1_epi16(0x3FF));
	const __m128i merged = _mm_madd_epi16(fields, _mm_set1_epi32(0x04000001));
	const uint32_t xyField = static_cast<uint32_t>(_mm_cvtsi128_si32(merged));
	const uint32_t zField  = static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_srli_si128(merged, 4)));
	return xyField | (zField << 20u);
}

inline uint32_t PackSnorm10(const rw::RwV3d &n) noexcept
{
	const __m128 xy = _mm_castpd_ps(_mm_load_sd(reinterpret_cast<const double *>(&n.x)));
	return PackSnorm10(_mm_movelh_ps(xy, _mm_load_ss(&n.z)));
}

inline uint32_t PackSnorm10(float x, float y, float z) noexcept
{
	return PackSnorm10(_mm_set_ps(0.0f, z, y, x));
}

// SSE2 affine 4x3 RwMatrix multiply: out = a * b (handles aliasing when &out == &a or &b).
__forceinline void MulRwMatrixSse2(const rw::RwMatrix &a, const rw::RwMatrix &b, rw::RwMatrix &out) noexcept
{
	const __m128 br = _mm_loadu_ps(&b.right.x);
	const __m128 bu = _mm_loadu_ps(&b.up.x);
	const __m128 ba = _mm_loadu_ps(&b.at.x);
	const __m128 bp = _mm_loadu_ps(&b.pos.x);
	const __m128 a0 = _mm_loadu_ps(&a.right.x);
	const __m128 a1 = _mm_loadu_ps(&a.up.x);
	const __m128 a2 = _mm_loadu_ps(&a.at.x);
	const __m128 a3 = _mm_loadu_ps(&a.pos.x);
	const __m128 r0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a0, a0, 0x00), br),
	                                        _mm_mul_ps(_mm_shuffle_ps(a0, a0, 0x55), bu)),
	                             _mm_mul_ps(_mm_shuffle_ps(a0, a0, 0xAA), ba));
	const __m128 r1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a1, a1, 0x00), br),
	                                        _mm_mul_ps(_mm_shuffle_ps(a1, a1, 0x55), bu)),
	                             _mm_mul_ps(_mm_shuffle_ps(a1, a1, 0xAA), ba));
	const __m128 r2 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a2, a2, 0x00), br),
	                                        _mm_mul_ps(_mm_shuffle_ps(a2, a2, 0x55), bu)),
	                             _mm_mul_ps(_mm_shuffle_ps(a2, a2, 0xAA), ba));
	const __m128 r3 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, 0x00), br),
	                                        _mm_mul_ps(_mm_shuffle_ps(a3, a3, 0x55), bu)),
	                             _mm_add_ps(_mm_mul_ps(_mm_shuffle_ps(a3, a3, 0xAA), ba), bp));
	_mm_storeu_ps(&out.right.x, r0);
	_mm_storeu_ps(&out.up.x,    r1);
	_mm_storeu_ps(&out.at.x,    r2);
	_mm_storeu_ps(&out.pos.x,   r3);
	out.flags = 0u; out.pad1 = 0u; out.pad2 = 0u; out.pad3 = 0u;
}

inline void BasisToQuat(const float c0[3], const float c1[3], const float c2[3], float q[4]) noexcept
{
	const float m00 = c0[0], m01 = c1[0], m02 = c2[0];
	const float m10 = c0[1], m11 = c1[1], m12 = c2[1];
	const float m20 = c0[2], m21 = c1[2], m22 = c2[2];
	const float tr = m00 + m11 + m22;
	if (tr > 0.0f) {
		const float s = sqrtf(tr + 1.0f) * 2.0f;
		q[3] = 0.25f * s; q[0] = (m21 - m12) / s; q[1] = (m02 - m20) / s; q[2] = (m10 - m01) / s;
	} else if (m00 > m11 && m00 > m22) {
		const float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
		q[3] = (m21 - m12) / s; q[0] = 0.25f * s; q[1] = (m01 + m10) / s; q[2] = (m02 + m20) / s;
	} else if (m11 > m22) {
		const float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
		q[3] = (m02 - m20) / s; q[0] = (m01 + m10) / s; q[1] = 0.25f * s; q[2] = (m12 + m21) / s;
	} else {
		const float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
		q[3] = (m10 - m01) / s; q[0] = (m02 + m20) / s; q[1] = (m12 + m21) / s; q[2] = 0.25f * s;
	}
	const float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (n > 1e-6f) { const float inv = 1.0f / n; q[0] *= inv; q[1] *= inv; q[2] *= inv; q[3] *= inv; }
	else { q[0] = q[1] = q[2] = 0.0f; q[3] = 1.0f; }
}

inline void QuatMul(const float a[4], const float b[4], float out[4]) noexcept
{
	const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	out[0] = x; out[1] = y; out[2] = z; out[3] = w;
	if (out[3] < 0.0f) { out[0] = -out[0]; out[1] = -out[1]; out[2] = -out[2]; out[3] = -out[3]; }
	const float n = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
	if (n > 1e-6f) { const float inv = 1.0f / n; out[0] *= inv; out[1] *= inv; out[2] *= inv; out[3] *= inv; }
	else { out[0] = out[1] = out[2] = 0.0f; out[3] = 1.0f; }
}

inline void QuatMulConjB(const float a[4], const float b[4], float out[4]) noexcept
{
	const float cb[4] = { -b[0], -b[1], -b[2], b[3] };
	QuatMul(a, cb, out);
}

inline void QuatMulConjA(const float a[4], const float b[4], float out[4]) noexcept
{
	const float ca[4] = { -a[0], -a[1], -a[2], a[3] };
	QuatMul(ca, b, out);
}

inline void QuatRotVec(const float q[4], const float v[3], float out[3]) noexcept
{
	const float tx = 2.0f * (q[1] * v[2] - q[2] * v[1]);
	const float ty = 2.0f * (q[2] * v[0] - q[0] * v[2]);
	const float tz = 2.0f * (q[0] * v[1] - q[1] * v[0]);
	out[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
	out[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
	out[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}

} // namespace mc::retained
