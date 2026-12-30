// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: core engine invariants (Config defaults, ComputeSimPacing,
// Camera-Relative Reversed-Z double precision, SelectFastFfpPs MSAA dispatch,
// C-bug 4<->53 aim cosine gain, pacer hitch recovery, World2D anchor bounds).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "core/config.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/world2d_reproj.h"
#include "input/camera_1000hz.h"
#include "sim/subtick_policy.h"

namespace mc {

Config g_cfg{};
static uint32_t g_testMaxFps = 0u;
uint32_t GetMaxFps() { return g_testMaxFps; }
void SetMaxFps(uint32_t fps, bool) { g_testMaxFps = fps; }

} // namespace mc

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "[FAIL] ");
		vfprintf(stderr, fmt, ap);
		fprintf(stderr, "\n");
		va_end(ap);
	}
}

void TestConfigDefaultsAndPacing()
{
	const mc::Config def{};
	Check(def.enabled, "Default enabled must be true");
	Check(def.allowTearing, "Default allowTearing must be true");
	Check(def.asyncPresent, "Default asyncPresent must be true");
	Check(!def.exclusiveFullscreen, "Default exclusiveFullscreen must be false");
	Check(def.retainedStatic && def.retainedDynamic && def.retainedIm3D, "Default retained flags must be true");
	Check(def.hiZCulling, "Default hiZCulling must be true");
	Check(def.ambientOcclusion == 0u, "Default AO must be 0 (off)");
	Check(def.shaderFog, "Default shaderFog must be true (Amazing fogdist)");
	Check(def.decoupledTick && def.rawInput1000Hz && def.cameraInterp, "Default decoupled/raw/camInterp must be true");
	Check(def.maxFps == 0u, "Default maxFps must be 0 (uncapped)");
	Check(def.simHz == 100u, "Default simHz must be 100");
	Check(def.pedTickHz == 100u, "Default pedTickHz must be 100");

	// Camera hooks are needed by either feature.
	for (const bool interp : { false, true }) {
		for (const bool raw : { false, true }) {
			mc::Config cfg{};
			cfg.cameraInterp = interp;
			cfg.rawInput1000Hz = raw;
			Check(mc::WantsCameraHooks(cfg) == (interp || raw), "Camera hooks: interp=%d raw=%d", interp, raw);
		}
	}

	// ComputeSimPacing exhaustive matrix
	uint32_t eff = 0, stride = 0;
	mc::ComputeSimPacing(100u, 0u, eff, stride);
	Check(eff == 100u && stride == 0u, "Sim=100 Cap=0 -> eff=%u stride=%u", eff, stride);

	mc::ComputeSimPacing(0u, 0u, eff, stride);
	Check(eff == 0u && stride == 0u, "Sim=0 Cap=0 -> eff=%u stride=%u", eff, stride);

	mc::ComputeSimPacing(0u, 144u, eff, stride);
	Check(eff == 144u && stride == 1u, "Sim=0 Cap=144 -> eff=%u stride=%u", eff, stride);

	mc::ComputeSimPacing(100u, 30u, eff, stride);
	Check(eff == 90u && stride == 3u, "Sim=100 Cap=30 -> eff=%u stride=%u (expected 90/3)", eff, stride);

	mc::ComputeSimPacing(100u, 50u, eff, stride);
	Check(eff == 100u && stride == 2u, "Sim=100 Cap=50 -> eff=%u stride=%u (expected 100/2)", eff, stride);

	mc::ComputeSimPacing(100u, 60u, eff, stride);
	Check(eff == 100u && stride == 0u, "Sim=100 Cap=60 -> eff=%u stride=%u (expected 100/0)", eff, stride);

	mc::ComputeSimPacing(500u, 100u, eff, stride);
	Check(eff == 500u && stride == 0u, "Sim=500 Cap=100 -> eff=%u stride=%u (expected 500/0)", eff, stride);

	// Clamping extremes
	mc::ComputeSimPacing(5u, 0u, eff, stride);
	Check(eff == 20u && stride == 0u, "Sim=5 clamped to 20 (got %u)", eff);
	mc::ComputeSimPacing(5000u, 0u, eff, stride);
	Check(eff == 1000u && stride == 0u, "Sim=5000 clamped to 1000 (got %u)", eff);

	// IsSubTickInterpActive matrix
	mc::g_cfg = mc::Config{};
	mc::SetMaxFps(0u, false);
	Check(mc::IsSubTickInterpActive(), "Interp active at Sim=100 Cap=0");
	mc::SetMaxFps(240u, false);
	Check(mc::IsSubTickInterpActive(), "Interp active at Sim=100 Cap=240");
	mc::SetMaxFps(100u, false);
	Check(!mc::IsSubTickInterpActive(), "Interp inactive at Sim=100 Cap=100");
	mc::SetEqualCapReplayActive(true);
	Check(mc::IsSubTickInterpActive(), "Interp active at Sim=100 Cap=100 when CPU-bound equal-cap Replay engaged");
	mc::SetEqualCapReplayActive(false);
	mc::SetMaxFps(60u, false);
	Check(!mc::IsSubTickInterpActive(), "Interp inactive at Sim=100 Cap=60");
	mc::SetMaxFps(0u, false);
	mc::g_cfg.simHz = 0u;
	Check(!mc::IsSubTickInterpActive(), "Interp inactive at Sim=0");
	mc::g_cfg.simHz = 100u;
	mc::g_cfg.cameraInterp = false;
	Check(!mc::IsSubTickInterpActive(), "Interp inactive when cameraInterp=false");
	mc::g_cfg.cameraInterp = true;
}

D3DMATRIX MakeLookAtLH(const float eye[3], const float at[3], const float up[3])
{
	auto sub = [](const float a[3], const float b[3], float o[3]) {
		o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2];
	};
	auto cross = [](const float a[3], const float b[3], float o[3]) {
		o[0] = a[1] * b[2] - a[2] * b[1];
		o[1] = a[2] * b[0] - a[0] * b[2];
		o[2] = a[0] * b[1] - a[1] * b[0];
	};
	auto norm = [](float v[3]) {
		const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
		if (l > 1e-8f) { v[0] /= l; v[1] /= l; v[2] /= l; }
	};
	auto dotD = [](const float a[3], const float b[3]) {
		return static_cast<double>(a[0]) * static_cast<double>(b[0]) +
		       static_cast<double>(a[1]) * static_cast<double>(b[1]) +
		       static_cast<double>(a[2]) * static_cast<double>(b[2]);
	};
	float z[3], x[3], y[3];
	sub(at, eye, z); norm(z);
	cross(up, z, x); norm(x);
	cross(z, x, y);
	D3DMATRIX m{};
	m._11 = x[0]; m._12 = y[0]; m._13 = z[0]; m._14 = 0.0f;
	m._21 = x[1]; m._22 = y[1]; m._23 = z[1]; m._24 = 0.0f;
	m._31 = x[2]; m._32 = y[2]; m._33 = z[2]; m._34 = 0.0f;
	m._41 = static_cast<float>(-dotD(x, eye));
	m._42 = static_cast<float>(-dotD(y, eye));
	m._43 = static_cast<float>(-dotD(z, eye));
	m._44 = 1.0f;
	return m;
}

D3DMATRIX MakePerspLH(float fovY, float aspect, float zn, float zf)
{
	const float ys = 1.0f / tanf(fovY * 0.5f);
	const float xs = ys / aspect;
	D3DMATRIX m{};
	m._11 = xs;
	m._22 = ys;
	m._33 = zf / (zf - zn);
	m._34 = 1.0f;
	m._43 = -zn * zf / (zf - zn);
	return m;
}

void TestCamRelRevZPrecision()
{
	// Extreme San Andreas corner coordinates (~3000m from origin) + small zNear=0.30m
	const float anchor[3] = { 2950.5f, -2840.25f, 120.75f };
	const float at[3]     = { 2960.5f, -2832.25f, 119.75f };
	const float up[3]     = { 0.0f, 0.0f, 1.0f };
	const float zn = 0.30f, zf = 3000.0f;

	const D3DMATRIX V = MakeLookAtLH(anchor, at, up);
	const D3DMATRIX P = MakePerspLH(1.22173f, 16.0f / 9.0f, zn, zf);
	const D3DMATRIX vpRelRevZ = mc::gfx::BuildCamRelRevZViewProj(V, P, anchor);
	const D3DMATRIX vRel = mc::gfx::BuildCamRelViewDouble(V, anchor);
	const D3DMATRIX pRev = mc::gfx::BuildRevZProjDouble(P);

	// Camera origin relative to anchor must map to (0,0,0) in view space!
	Check(fabsf(vRel._41) < 1e-4f && fabsf(vRel._42) < 1e-4f && fabsf(vRel._43) < 1e-4f,
	      "BuildCamRelViewDouble translation must vanish at anchor (got %.5f, %.5f, %.5f)",
	      vRel._41, vRel._42, vRel._43);

	// Check forward ray points from zNear to zFar: Reversed-Z must map zNear -> 1.0, zFar -> 0.0, monotonically decreasing!
	float fwd[3] = { at[0] - anchor[0], at[1] - anchor[1], at[2] - anchor[2] };
	const float fl = sqrtf(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
	fwd[0] /= fl; fwd[1] /= fl; fwd[2] /= fl;

	const float depths[] = { 0.30f, 0.50f, 1.0f, 5.0f, 25.0f, 150.0f, 500.0f, 1500.0f, 2999.0f };
	float prevNdcZ = 2.0f;
	for (float d : depths) {
		const float rx = fwd[0] * d;
		const float ry = fwd[1] * d;
		const float rz = fwd[2] * d;
		const float cx = rx * vpRelRevZ._11 + ry * vpRelRevZ._21 + rz * vpRelRevZ._31 + vpRelRevZ._41;
		const float cy = rx * vpRelRevZ._12 + ry * vpRelRevZ._22 + rz * vpRelRevZ._32 + vpRelRevZ._42;
		const float cz = rx * vpRelRevZ._13 + ry * vpRelRevZ._23 + rz * vpRelRevZ._33 + vpRelRevZ._43;
		const float cw = rx * vpRelRevZ._14 + ry * vpRelRevZ._24 + rz * vpRelRevZ._34 + vpRelRevZ._44;
		Check(cw > 0.0f, "Depth %.2f must have positive clip.w (got %.5f)", d, cw);
		const float ndcX = cx / cw;
		const float ndcY = cy / cw;
		const float ndcZ = cz / cw;
		Check(fabsf(ndcX) < 1e-3f && fabsf(ndcY) < 1e-3f, "On-axis point d=%.2f off center (%.5f, %.5f)", d, ndcX, ndcY);
		Check(ndcZ < prevNdcZ, "Reversed-Z not strictly decreasing at d=%.2f (%.7f >= %.7f)", d, ndcZ, prevNdcZ);
		if (fabsf(d - zn) < 1e-4f)
			Check(fabsf(ndcZ - 1.0f) < 1e-4f, "Reversed-Z at zNear must be 1.0 (got %.6f)", ndcZ);
		// Cross-check against separate vRel * pRev
		const float vx = rx * vRel._11 + ry * vRel._21 + rz * vRel._31 + vRel._41;
		const float vy = rx * vRel._12 + ry * vRel._22 + rz * vRel._32 + vRel._42;
		const float vz = rx * vRel._13 + ry * vRel._23 + rz * vRel._33 + vRel._43;
		const float cz2 = vx * pRev._13 + vy * pRev._23 + vz * pRev._33 + pRev._43;
		const float cw2 = vx * pRev._14 + vy * pRev._24 + vz * pRev._34 + pRev._44;
		Check(fabsf(ndcZ - cz2 / cw2) < 1e-5f, "Combined vs split RevZ mismatch at d=%.2f", d);
		prevNdcZ = ndcZ;
	}
}

void TestCbugAimCosineGainAndPacerRecovery()
{
	// Real production ComputeTransitionMouseGainPure (exact 4 <-> 53 C-bug aim transition cosine + lever-arm ratio).
	mc::input::TransitionGainInput in{};
	in.active       = false;
	float pGain     = 0.0f;
	Check(fabsf(mc::input::ComputeTransitionMouseGainPure(in, &pGain) - 1.0f) < 1e-6f && fabsf(pGain - 1.0f) < 1e-6f,
	      "Inactive transition must return unity yaw/pitch gain");

	in.active       = true;
	in.startMs      = 1000u;
	in.durMs        = 200u;
	in.stopMove     = 0.0f;
	in.stopCatch    = 1.0f;
	in.durTgtMs     = 200u;
	in.stopMoveTgt  = 0.0f;
	in.stopCatchTgt = 1.0f;
	in.src0[0] = 0.0f; in.src0[1] = -3.0f;
	in.tgt0[0] = 0.0f; in.tgt0[1] =  0.0f;
	in.src1[0] = 0.0f; in.src1[1] = -3.0f;
	in.tgt1[0] = 0.0f; in.tgt1[1] =  0.0f;
	in.stepMs  = 0.0f;

	// Monotonic exact cosine curve 0 -> 0.5 -> 1.0 over 0..200ms when lever arm is constant (1:1).
	float prevGain = -1.0f;
	for (uint32_t dt = 0u; dt <= 200u; dt += 10u) {
		in.nowMs = in.startMs + dt;
		const float g = mc::input::ComputeTransitionMouseGainPure(in, &pGain);
		const float expected = 0.5f - 0.5f * cosf((static_cast<float>(dt) / 200.0f) * 3.14159265358979323846f);
		Check(fabsf(g - expected) < 1e-5f && fabsf(pGain - expected) < 1e-5f,
		      "Transition gain at dt=%u got %.5f/%.5f expected %.5f", dt, g, pGain, expected);
		Check(g >= prevGain - 1e-6f, "Transition gain must be monotonic at dt=%u", dt);
		prevGain = g;
	}
	// Lever-arm shortening (mode 4 -> 53 closer over-the-shoulder source): lever clamped into [0.45, 1.80].
	in.src0[1] = -4.0f; in.src1[1] = -1.5f; in.nowMs = in.startMs + 100u;
	const float midLeverGain = mc::input::ComputeTransitionMouseGainPure(in, &pGain);
	Check(midLeverGain > 0.20f && midLeverGain < 0.50f && fabsf(midLeverGain - pGain) < 1e-4f,
	      "Collinear lever-arm gain at midpoint unexpected: %.5f / %.5f", midLeverGain, pGain);

	// Real production ComputePacerWaitPlan (spinGuard 600/1400 us, minSleep 1000/2000 us) & hitch recovery.
	constexpr int64_t kFreq = 10000000LL; // 10 MHz QPC
	const auto fineShort = mc::sim::ComputePacerWaitPlan(9000LL, kFreq, true);   // 900 us <= 1000 us minSleep
	Check(!fineShort.shouldSleep && fineShort.spinGuardQpc == 6000LL && fineShort.minSleepQpc == 10000LL,
	      "FineWake 900us must spin-only (guard=%lld min=%lld)", fineShort.spinGuardQpc, fineShort.minSleepQpc);
	const auto fineLong = mc::sim::ComputePacerWaitPlan(50000LL, kFreq, true);   // 5000 us -> sleep 4400 us
	Check(fineLong.shouldSleep && fineLong.sleep100ns == 44000LL,
	      "FineWake 5000us must sleep 4400us (got %lld)", fineLong.sleep100ns);
	const auto coarseShort = mc::sim::ComputePacerWaitPlan(19000LL, kFreq, false); // 1900 us <= 2000 us minSleep
	Check(!coarseShort.shouldSleep && coarseShort.spinGuardQpc == 14000LL && coarseShort.minSleepQpc == 20000LL,
	      "CoarseWake 1900us must spin-only (guard=%lld min=%lld)", coarseShort.spinGuardQpc, coarseShort.minSleepQpc);
	const auto coarseLong = mc::sim::ComputePacerWaitPlan(100000LL, kFreq, false); // 10000 us -> sleep 8600 us
	Check(coarseLong.shouldSleep && coarseLong.sleep100ns == 86000LL,
	      "CoarseWake 10000us must sleep 8600us (got %lld)", coarseLong.sleep100ns);

	// Real production AdvanceSubtickAfterFullIdle + UpdateSubtickEmaDur: 250ms hitch must snap cleanly without debt storm.
	const int64_t simInt = kFreq / 100LL; // 10 ms
	const int64_t minSafe = simInt / 10LL;
	int64_t ema = 0;
	ema = mc::sim::UpdateSubtickEmaDur(ema, (kFreq * 250LL) / 1000LL, simInt, kFreq);
	Check(ema <= (kFreq * 20LL) / 1000LL, "250ms spike must be clamped in subtick EMA (got %lld)", ema);
	int64_t nextRender = 0, nextSim = 0;
	uint8_t probe = 0;
	const int64_t tHitchStart = kFreq * 10LL;
	const int64_t tHitchEnd   = tHitchStart + (kFreq * 250LL) / 1000LL;
	// Branch 1: heavy EMA after spike rebases cleanly to tHitchEnd (no backlog debt).
	mc::sim::AdvanceSubtickAfterFullIdle(false, 100u, 100u, 100u, kFreq, tHitchStart, tHitchEnd,
	                                     tHitchEnd - tHitchStart, simInt, simInt, simInt,
	                                     minSafe, minSafe, ema, probe, nextRender, nextSim);
	Check(nextRender == tHitchEnd && nextSim == tHitchEnd + minSafe,
	      "Heavy-EMA hitch must rebase to tEnd without debt (nr=%lld ns=%lld)", nextRender, nextSim);
	// Branch 2: normal EMA after 250ms Alt+Tab/streaming gap rebases cleanly to tStart + interval (no debt storm).
	const int64_t tResume = tHitchEnd + (kFreq * 250LL) / 1000LL;
	mc::sim::AdvanceSubtickAfterFullIdle(false, 100u, 100u, 100u, kFreq, tResume, tResume + minSafe,
	                                     minSafe, simInt, simInt, simInt,
	                                     minSafe, minSafe, minSafe, probe, nextRender, nextSim);
	Check(nextRender == tResume + simInt && nextSim == tResume + simInt,
	      "Post-hitch resume must snap forward to tStart+interval (nr=%lld ns=%lld)", nextRender, nextSim);
}

void TestWorld2DAnchorBounds()
{
	// Verify World2DAnchor layout contract (48 bytes) & real production ProjectWorldToScreen behind-camera rejection.
	static_assert(sizeof(mc::gfx::World2DAnchor) == 48u, "World2DAnchor must stay 48 bytes");
	const float eye[3] = { 100.0f, 200.0f, 15.0f };
	const float at[3]  = { 100.0f, 210.0f, 15.0f };
	const float up[3]  = { 0.0f, 0.0f, 1.0f };
	const D3DMATRIX V  = MakeLookAtLH(eye, at, up);
	const D3DMATRIX P  = MakePerspLH(1.22173f, 16.0f / 9.0f, 0.30f, 1000.0f);

	float sx = -1.0f, sy = -1.0f;
	const float inFront[3] = { 100.0f, 220.0f, 15.0f };
	Check(mc::gfx::ProjectWorldToScreen(inFront, V, P, 1920.0f, 1080.0f, sx, sy),
	      "Point directly in front of camera must project");
	Check(fabsf(sx - 960.0f) < 1.0f && fabsf(sy - 540.0f) < 1.0f,
	      "On-axis point must project to screen center (got %.2f, %.2f)", sx, sy);

	const float behind[3] = { 100.0f, 190.0f, 15.0f };
	Check(!mc::gfx::ProjectWorldToScreen(behind, V, P, 1920.0f, 1080.0f, sx, sy),
	      "Behind-camera world point must be rejected by ProjectWorldToScreen");

	const float nearClip[3] = { 100.0f, 200.02f, 15.0f };
	Check(!mc::gfx::ProjectWorldToScreen(nearClip, V, P, 1920.0f, 1080.0f, sx, sy),
	      "Point with cw <= 0.05 must be rejected by ProjectWorldToScreen");
}

} // namespace

int main()
{
	TestConfigDefaultsAndPacing();
	TestCamRelRevZPrecision();
	TestCbugAimCosineGainAndPacerRecovery();
	TestWorld2DAnchorBounds();
	if (g_fails != 0) {
		fprintf(stderr, "engine_invariants: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("engine_invariants: PASS (Config/Pacing matrix, CamRelRevZ 3000m precision, C-bug cosine gain, Pacer hitch recovery, World2D layout)\n");
	return 0;
}
