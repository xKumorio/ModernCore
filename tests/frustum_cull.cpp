// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/frustum_cull.h"

#include <stdio.h>

#include <math.h>
#include <string.h>

using namespace mc::gfx;

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

uint32_t NextRand(uint32_t &s)
{
	s = s * 1664525u + 1013904223u;
	return s >> 8;
}

float RandFloat(uint32_t &s, float lo, float hi)
{
	const float t = static_cast<float>(NextRand(s) % 100000u) / 100000.0f;
	return lo + (hi - lo) * t;
}

// A frustum built from six normalised planes, like ExtractFrustumPlanesStatic produces.
void MakeFrustum(uint32_t &rng, float planes[6][4])
{
	for (int i = 0; i < 6; ++i) {
		float nx = RandFloat(rng, -1.0f, 1.0f);
		float ny = RandFloat(rng, -1.0f, 1.0f);
		float nz = RandFloat(rng, -1.0f, 1.0f);
		const float len = sqrtf(nx * nx + ny * ny + nz * nz);
		if (len < 1e-4f) { nx = 0.0f; ny = 0.0f; nz = 1.0f; }
		else { nx /= len; ny /= len; nz /= len; }
		planes[i][0] = nx;
		planes[i][1] = ny;
		planes[i][2] = nz;
		planes[i][3] = RandFloat(rng, -60.0f, 0.0f);
	}
}

} // namespace

int main()
{
	// --- a point in front of every plane is visible ---------------------------------------------
	{
		float planes[6][4] = {};
		planes[0][2] = 1.0f; planes[0][3] = -0.1f; // near
		planes[1][2] = -1.0f; planes[1][3] = 1000.0f; // z <= 1000
		planes[2][0] = 1.0f; planes[2][3] = 500.0f;   // x >= -500
		planes[3][0] = -1.0f; planes[3][3] = 500.0f;  // x <= 500
		planes[4][1] = 1.0f; planes[4][3] = 500.0f;   // y >= -500
		planes[5][1] = -1.0f; planes[5][3] = 500.0f;  // y <= 500

		FrustumSse f;
		f.Build(planes);

		const float inside[4]  = { 0.0f, 0.0f, 100.0f, 1.0f };
		const float nearClip[4] = { 0.0f, 0.0f, -50.0f, 1.0f };
		const float outside[4] = { 0.0f, 0.0f, -500.0f, 1.0f };
		const float farX[4]    = { 900.0f, 0.0f, 100.0f, 1.0f };

		Check(f.Test(inside), "sphere in the middle of the frustum is visible");
		Check(f.Test(nearClip) == SphereInFrustum6(nearClip, planes), "near-plane case matches the scalar test");
		Check(!f.Test(outside), "sphere behind the near plane is rejected");
		Check(!f.Test(farX), "sphere outside the side plane is rejected");
	}

	// --- the +0.5 m margin must be honoured exactly ----------------------------------------------
	{
		float planes[6][4] = {};
		planes[0][2] = 1.0f; planes[0][3] = 0.0f;   // z >= 0
		planes[1][2] = -1.0f; planes[1][3] = 1000.0f;
		planes[2][0] = 1.0f; planes[2][3] = 1000.0f;
		planes[3][0] = -1.0f; planes[3][3] = 1000.0f;
		planes[4][1] = 1.0f; planes[4][3] = 1000.0f;
		planes[5][1] = -1.0f; planes[5][3] = 1000.0f;

		FrustumSse f;
		f.Build(planes);
		// centre at z = -1.4: distance -1.4, margin 0.5 -> -1.4 < -0.5-1.0? No: boundary exactly.
		const float justOutside[4] = { 0.0f, 0.0f, -1.4001f, 0.9f }; // d = -1.4001, -r = -(0.9+0.5) = -1.4
		const float justInside[4]  = { 0.0f, 0.0f, -1.3999f, 0.9f };
		Check(f.Test(justInside), "sphere straddling the margin is kept");
		Check(!f.Test(justOutside), "sphere past the margin is rejected");
		Check(f.Test(justOutside) == SphereInFrustum6(justOutside, planes), "margin boundary matches scalar");
	}

	// --- randomised equivalence with the scalar reference ----------------------------------------
	{
		uint32_t rng = 20260119u;
		bool ok = true;
		uint32_t visible = 0, culled = 0;
		for (int iter = 0; iter < 400; ++iter) {
			float planes[6][4];
			MakeFrustum(rng, planes);
			FrustumSse f;
			f.Build(planes);
			for (int k = 0; k < 250; ++k) {
				const float s[4] = { RandFloat(rng, -400.0f, 400.0f), RandFloat(rng, -400.0f, 400.0f),
				                     RandFloat(rng, -400.0f, 400.0f), RandFloat(rng, 0.0f, 30.0f) };
				const bool want = SphereInFrustum6(s, planes);
				const bool got  = f.Test(s);
				if (want != got) ok = false;
				if (want) ++visible; else ++culled;
			}
		}
		Check(ok, "SIMD test matches the scalar reference over 100k randomised spheres");
		// Guard against a degenerate corpus that only ever takes one branch.
		Check(visible > 1000u && culled > 1000u, "the fuzz corpus exercises both visible and culled spheres");
	}

	// --- padding lanes never reject ---------------------------------------------------------------
	{
		float planes[6][4] = {};
		// All six planes are wide open, so only a padding bug could cull anything.
		for (int i = 0; i < 6; ++i) planes[i][3] = 1.0e6f;
		FrustumSse f;
		f.Build(planes);
		const float anywhere[4] = { -1.0e5f, 1.0e5f, -1.0e5f, 0.0f };
		Check(f.Test(anywhere), "padding lanes of the second batch can never reject");
	}

	// --- a NaN-free identity: building is idempotent ---------------------------------------------
	{
		uint32_t rng = 7u;
		float planes[6][4];
		MakeFrustum(rng, planes);
		FrustumSse a, b;
		a.Build(planes);
		b.Build(planes);
		Check(memcmp(a.x, b.x, sizeof(a.x)) == 0 && memcmp(a.w, b.w, sizeof(a.w)) == 0,
		      "building from the same planes gives the same lanes");
	}

	if (g_failures) {
		printf("frustum cull: %d failure(s)\n", g_failures);
		return 1;
	}
	printf("Frustum cull: SIMD rejection matches the scalar reference including the +0.5 m margin\n");
	return 0;
}
