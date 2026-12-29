// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #335: SA-MP 3D text labels must match vanilla CLabel::HasLOS parity
// (exact GTA CWorld::GetIsLineOfSightClear flags/order, zero stale cache, fail-closed on fault/non-1.0US,
// and exact double-precision camera eye extraction at large Los Santos world coordinates).
#include "../src/sim/static_los.cpp"
#include "../src/input/camera_1000hz.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <windows.h>

namespace mc {

bool g_mockGta10Us = false;
int  g_sehProbeBalance = 0;

bool IsGta10US() { return g_mockGta10Us; }
void SehProbeEnter() noexcept { ++g_sehProbeBalance; }
void SehProbeLeave() noexcept { --g_sehProbeBalance; }

} // namespace mc

namespace {

struct RecordedCall {
	float origin[3];
	float target[3];
	bool  buildings;
	bool  vehicles;
	bool  peds;
	bool  objects;
	bool  dummies;
	bool  seeThrough;
	bool  ignoreSome;
};

RecordedCall g_lastCall{};
int          g_callCount = 0;
bool         g_mockVisible = true;
bool         g_mockFault   = false;

bool __cdecl MockGtaLos(const float *origin, const float *target,
                        bool buildings, bool vehicles, bool peds,
                        bool objects, bool dummies,
                        bool seeThrough, bool ignoreSome)
{
	++g_callCount;
	g_lastCall.origin[0] = origin[0];
	g_lastCall.origin[1] = origin[1];
	g_lastCall.origin[2] = origin[2];
	g_lastCall.target[0] = target[0];
	g_lastCall.target[1] = target[1];
	g_lastCall.target[2] = target[2];
	g_lastCall.buildings = buildings;
	g_lastCall.vehicles  = vehicles;
	g_lastCall.peds      = peds;
	g_lastCall.objects   = objects;
	g_lastCall.dummies   = dummies;
	g_lastCall.seeThrough = seeThrough;
	g_lastCall.ignoreSome = ignoreSome;
	if (g_mockFault) {
		RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
	}
	return g_mockVisible;
}

bool Near(float a, float b, float eps = 1e-4f)
{
	return fabsf(a - b) <= eps;
}

} // namespace

int main()
{
	using namespace mc::sim;

	// 1. Exact SA-MP CLabel::HasLOS parity: origin=labelPos, target=eyePos,
	//    buildings=true, vehicles=false, peds=false, objects=true, dummies=false, seeThrough=false, ignoreSome=false.
	{
		const float eye[3] = { 2481.25f, -1669.50f, 14.20f };
		const LosRayInput rays[2] = {
			{ { 2495.50f, -1680.75f, 15.10f }, true },
			{ { 2500.00f, -1685.00f, 15.00f }, false },
		};
		uint8_t vis[2] = { 99u, 99u };
		g_callCount = 0;
		g_mockVisible = true;
		g_mockFault = false;
		QueryWorldLabelLosBatchWithFn(eye, rays, 2u, vis, &MockGtaLos);

		if (g_callCount != 1 || vis[0] != 1u || vis[1] != 1u) {
			std::fprintf(stderr, "Expected 1 LOS call and vis={1,1}, got calls=%d vis={%u,%u}\n",
			             g_callCount, vis[0], vis[1]);
			return 1;
		}
		if (!Near(g_lastCall.origin[0], rays[0].target[0]) ||
		    !Near(g_lastCall.origin[1], rays[0].target[1]) ||
		    !Near(g_lastCall.origin[2], rays[0].target[2]) ||
		    !Near(g_lastCall.target[0], eye[0]) ||
		    !Near(g_lastCall.target[1], eye[1]) ||
		    !Near(g_lastCall.target[2], eye[2])) {
			std::fputs("LOS ray argument order mismatch (must be origin=labelPos, target=eyePos)\n", stderr);
			return 1;
		}
		if (!g_lastCall.buildings || g_lastCall.vehicles || g_lastCall.peds ||
		    !g_lastCall.objects || g_lastCall.dummies || g_lastCall.seeThrough || g_lastCall.ignoreSome) {
			std::fputs("LOS flags mismatch with vanilla SA-MP CLabel::HasLOS (0x06BD)\n", stderr);
			return 1;
		}
	}

	// 2. Zero stale spatial-temporal caching: immediate flip visible -> occluded at identical coordinates.
	{
		const float eye[3] = { 2481.25f, -1669.50f, 14.20f };
		const LosRayInput ray = { { 2495.50f, -1680.75f, 15.10f }, true };
		uint8_t v1 = 0u, v2 = 1u;
		g_callCount = 0;
		g_mockFault = false;
		g_mockVisible = true;
		QueryWorldLabelLosBatchWithFn(eye, &ray, 1u, &v1, &MockGtaLos);
		g_mockVisible = false;
		QueryWorldLabelLosBatchWithFn(eye, &ray, 1u, &v2, &MockGtaLos);
		if (g_callCount != 2 || v1 != 1u || v2 != 0u) {
			std::fprintf(stderr, "Stale cache detected: calls=%d v1=%u v2=%u\n", g_callCount, v1, v2);
			return 1;
		}
	}

	// 3. Fail-closed on SEH fault (never reveal labels through walls).
	{
		const float eye[3] = { 10.0f, 20.0f, 30.0f };
		const LosRayInput rays[2] = {
			{ { 40.0f, 50.0f, 30.0f }, true },
			{ { 40.0f, 50.0f, 30.0f }, false },
		};
		uint8_t vis[2] = { 1u, 0u };
		g_mockFault = true;
		QueryWorldLabelLosBatchWithFn(eye, rays, 2u, vis, &MockGtaLos);
		g_mockFault = false;
		if (vis[0] != 0u || vis[1] != 1u) {
			std::fprintf(stderr, "SEH fault must fail-closed for testLos=1 and pass testLos=0 (got %u,%u)\n",
			             vis[0], vis[1]);
			return 1;
		}
	}

	// 4. Fail-closed on non-1.0US / null LOS fn / non-finite coordinates, while testLos=0 still passes.
	{
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float eye[3] = { 100.0f, -200.0f, 15.0f };
		const float badEye[3] = { nan, 0.0f, 0.0f };
		const LosRayInput rays[3] = {
			{ { 110.0f, -210.0f, 15.0f }, true },
			{ { nan,    -210.0f, 15.0f }, true },
			{ { 110.0f, -210.0f, 15.0f }, false },
		};
		uint8_t vis[3] = { 1u, 1u, 0u };
		mc::g_mockGta10Us = false;
		PureStaticLosQueryBatch(eye, rays, 3u, vis);
		if (vis[0] != 0u || vis[1] != 0u || vis[2] != 1u) {
			std::fprintf(stderr, "Non-1.0US PureStaticLosQueryBatch did not fail-closed (got %u,%u,%u)\n",
			             vis[0], vis[1], vis[2]);
			return 1;
		}

		vis[0] = vis[1] = 1u; vis[2] = 0u;
		g_callCount = 0;
		g_mockVisible = true;
		QueryWorldLabelLosBatchWithFn(badEye, rays, 3u, vis, &MockGtaLos);
		if (g_callCount != 0 || vis[0] != 0u || vis[1] != 0u || vis[2] != 1u) {
			std::fprintf(stderr, "NaN eye must fail-closed without invoking LOS (calls=%d vis=%u,%u,%u)\n",
			             g_callCount, vis[0], vis[1], vis[2]);
			return 1;
		}

		vis[0] = vis[1] = 1u; vis[2] = 0u;
		QueryWorldLabelLosBatchWithFn(eye, rays, 3u, vis, &MockGtaLos);
		if (g_callCount != 1 || vis[0] != 1u || vis[1] != 0u || vis[2] != 1u) {
			std::fprintf(stderr, "NaN target must fail-closed (calls=%d vis=%u,%u,%u)\n",
			             g_callCount, vis[0], vis[1], vis[2]);
			return 1;
		}
	}

	// 5. Exact double-precision camera eye extraction at large Los Santos coordinates under slight 1e-4 scale drift.
	{
		const double trueEye[3] = { 2480.25, -1668.75, 13.5 };
		const double scale = 0.9999; // 1e-4 RwMatrixInvert non-orthonormality
		const double ang = 0.65;
		const double c = cos(ang), s = sin(ang);
		D3DMATRIX v{};
		v._11 = static_cast<float>( c * scale); v._21 = static_cast<float>( s * scale); v._31 = 0.0f;
		v._12 = static_cast<float>(-s * scale); v._22 = static_cast<float>( c * scale); v._32 = 0.0f;
		v._13 = 0.0f;                           v._23 = 0.0f;                           v._33 = static_cast<float>(scale);
		v._41 = static_cast<float>(-(trueEye[0] * v._11 + trueEye[1] * v._21 + trueEye[2] * v._31));
		v._42 = static_cast<float>(-(trueEye[0] * v._12 + trueEye[1] * v._22 + trueEye[2] * v._32));
		v._43 = static_cast<float>(-(trueEye[0] * v._13 + trueEye[1] * v._23 + trueEye[2] * v._33));
		v._44 = 1.0f;

		float exact[3]{};
		mc::input::ExtractViewCamPos(v, exact);
		const float dx = exact[0] - static_cast<float>(trueEye[0]);
		const float dy = exact[1] - static_cast<float>(trueEye[1]);
		const float dz = exact[2] - static_cast<float>(trueEye[2]);
		const float err = sqrtf(dx * dx + dy * dy + dz * dz);
		if (err > 0.002f) {
			std::fprintf(stderr, "ExtractViewCamPos drift too large: %.5fm\n", err);
			return 1;
		}
	}

	std::puts("static_los_parity: PASS");
	return 0;
}
