// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

// Sphere-vs-frustum rejection for retained draw refs.
//
// Every retained pass tested its refs with the same hand-written scalar loop:
//     r = sphere.w + 0.5; for (i < 6) if (dot(planes[i], sphere.xyz) + planes[i].w < -r) reject;
// Four TUs carried their own copy (retained_gpu, retained_mega_draw, retained_skinned_gpu,
// retained_static_sb). The loop has an early exit, so the compiler cannot vectorise it - yet the six
// plane distances are independent and share the sphere centre.
//
// FrustumSse transposes the six planes once per pass (lanes 0..3 = planes 0..3, lanes 4..5 = the
// remaining two, lanes 6..7 padded with a plane that can never reject), so one Test() costs two SSE2
// batches instead of six scalar dots. The result is identical to the scalar reference, which the unit
// test checks over randomised planes and spheres on both sides of the rejection boundary.

#include <stdint.h>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define MC_FRUSTUM_SSE2 1
#else
#define MC_FRUSTUM_SSE2 0
#endif

namespace mc::gfx {

// Conservative margin every retained pass applied before culling (+0.5 m).
constexpr float kSphereFrustumMargin = 0.5f;

// Reference implementation: true when the sphere may be visible.
// Note: the skinned pass additionally treated a radius <= 0 sphere as always visible; that rule stays
// at its call site, this test only rejects on planes.
inline bool SphereInFrustum6(const float s[4], const float planes[6][4])
{
	const float r = s[3] + kSphereFrustumMargin;
	for (int i = 0; i < 6; ++i) {
		if (planes[i][0] * s[0] + planes[i][1] * s[1] + planes[i][2] * s[2] + planes[i][3] < -r)
			return false;
	}
	return true;
}

// Frustum planes prepared once per pass: the original six plus a transposed copy for the SIMD test.
struct alignas(16) FrustumSse {
	float x[8];
	float y[8];
	float z[8];
	float w[8];
	float planes[6][4];

	void Build(const float src[6][4])
	{
		for (int i = 0; i < 6; ++i) {
			planes[i][0] = src[i][0];
			planes[i][1] = src[i][1];
			planes[i][2] = src[i][2];
			planes[i][3] = src[i][3];
		}
		for (int lane = 0; lane < 6; ++lane) {
			x[lane] = planes[lane][0];
			y[lane] = planes[lane][1];
			z[lane] = planes[lane][2];
			w[lane] = planes[lane][3];
		}
		// Padding lanes must never reject: a plane with w = +1e30 and a zero normal can never be
		// "behind" the sphere.
		for (int i = 6; i < 8; ++i) {
			x[i] = 0.0f;
			y[i] = 0.0f;
			z[i] = 0.0f;
			w[i] = 1.0e30f;
		}
	}

	bool Test(const float s[4]) const
	{
#if MC_FRUSTUM_SSE2
		const __m128 cx  = _mm_set1_ps(s[0]);
		const __m128 cy  = _mm_set1_ps(s[1]);
		const __m128 cz  = _mm_set1_ps(s[2]);
		const __m128 lim = _mm_set1_ps(-(s[3] + kSphereFrustumMargin));
		for (int batch = 0; batch < 2; ++batch) {
			const int o = batch * 4;
			// dot(plane.xyz, centre) + plane.w for four planes at a time.
			const __m128 d = _mm_add_ps(
			    _mm_add_ps(_mm_mul_ps(_mm_load_ps(x + o), cx), _mm_mul_ps(_mm_load_ps(y + o), cy)),
			    _mm_add_ps(_mm_mul_ps(_mm_load_ps(z + o), cz), _mm_load_ps(w + o)));
			if (_mm_movemask_ps(_mm_cmplt_ps(d, lim)) != 0) return false;
		}
		return true;
#else
		return SphereInFrustum6(s, planes);
#endif
	}
};

} // namespace mc::gfx
