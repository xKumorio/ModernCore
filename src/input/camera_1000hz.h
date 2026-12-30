// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "camera_diag_mode.h"
#include <algorithm>
#include <atomic>
#include <d3d9.h>
#include "camera_pose_delay.h"
#include <math.h>
#include <stdint.h>

namespace mc::input {

// C1-smooth asymptotic extrapolation beyond alpha=1.0 (approaches 1.35 instead of slamming a hard 1.12 brick wall).
inline float MapSmoothAlpha(float rawA)
{
	if (rawA <= 0.0f) return 0.0f;
	if (rawA <= 1.0f) return rawA;
	constexpr float kMaxExtrap = 0.35f;
	const float ex = (rawA - 1.0f < 6.0f) ? (rawA - 1.0f) : 6.0f;
	return 1.0f + kMaxExtrap * (1.0f - expf(-ex / kMaxExtrap));
}

inline bool IsVehicleTarget(int16_t mode)
{
	return mode == 3 || mode == 18 || mode == 22;
}

inline bool ShouldSnapCameraPosition(float distanceSq, float simDtMs, int16_t mode,
                                     const void *targetRoot, const void *snappedVehicle,
                                     bool vehicleAttached = false)
{
	// Capture and Present sample different intervals. Never rewind a target whose root already snapped.
	if (snappedVehicle && (targetRoot == snappedVehicle || vehicleAttached) && (IsVehicleTarget(mode) || vehicleAttached))
		return true;
	const float maxD = (std::clamp)(0.25f * simDtMs, 12.0f, 60.0f);
	return distanceSq > maxD * maxD;
}

struct WorldHandoff {
	float u = 0.0f;

	void Update(float raw, int64_t dt, int64_t onTargetHi, int64_t freq)
	{
		// A 40 ms stall can disappear in the telemetry average. A scheduled 20 Hz tick is still on time.
		const bool stalled = freq > 0 && dt > onTargetHi && dt > freq / 25;
		// A stalled tick discards incoming carry, but Replay can still display its fresh delta.
		u = (stalled || raw <= 0.0f) ? 0.0f : (raw > 0.98f ? 0.98f : raw);
	}

	float TargetU(int16_t, float) const { return u; }
};

inline float CameraTargetCarry(int16_t, float u)
{
	// Clamp negative extrapolation carry to 0 for ALL modes (on-foot, aim, and vehicle) so late ticks
	// never overshoot and snap back (#163, #199112); live 1000 Hz mouse remains uncapped.
	return (u < 0.0f) ? 0.0f : u;
}

inline int64_t TargetTravelSpanQpc(int16_t mode, int64_t step, float u, int64_t previousSpan)
{
	// Only subtract travel the target actually extrapolated. Vehicle poses stop at alpha 1.
	return step + static_cast<int64_t>(static_cast<double>(CameraTargetCarry(mode, u)) * static_cast<double>(previousSpan));
}

inline int64_t WorldTravelSpanQpc(int16_t mode, int64_t dt, int64_t prevTick, int64_t tick, float carry,
                                  int64_t previousSpan, int64_t minSpan, int64_t maxSpan,
                                  bool vehicleAttached = false)
{
	// A slow scene delays publication after physics. Its elapsed time belongs to the next vehicle step.
	if ((IsVehicleTarget(mode) || vehicleAttached) && prevTick > 0 && tick > prevTick)
		dt = tick - prevTick;
	const int64_t step = (std::clamp)(dt, minSpan, maxSpan);
	return (std::clamp)(TargetTravelSpanQpc(mode, step, carry, previousSpan), minSpan, maxSpan);
}

// Vehicle motion stops at the current pose on late frames. Use the same limit for
// the camera target and its next handoff, independently of aim and orbit smoothing.
inline void InterpolateCameraTarget(int16_t mode, const float prev[3], const float curr[3], float u, float out[3])
{
	u = CameraTargetCarry(mode, u);
	for (int i = 0; i < 3; ++i)
		out[i] = curr[i] + (prev[i] - curr[i]) * u;
}

// Large aircraft (AT-400, Andromada, custom jets in far V zoom) and drive-by cameras (55/65) can orbit past 40 m.
// Rejecting those as rej=3 froze SubCam while LocalLivePose kept interpolating, teleporting the vehicle relative to camera.
inline constexpr float MaxSubtickCameraArmSq(int16_t mode) noexcept
{
	return (mode == 3 || mode == 15 || mode == 18 || mode == 22 || mode == 55 || mode == 65) ? 6400.0f : 1600.0f;
}

inline int64_t UpdatePreRenderGapEmaQpc(int64_t emaQpc, int64_t dtQpc, int64_t nomPer)
{
	const int64_t gapCl = (std::clamp)(dtQpc, nomPer, nomPer * 4LL);
	if (emaQpc <= 0) return gapCl;
	// Decay quickly (1:1) only when recovering from a CPU spike (> 2x nominal period);
	// keep symmetric 3:1 EMA during normal mixed cadence (e.g. 60 Hz Sim / 100 Hz PedTick)
	// so alternating 10 ms / 16.7 ms gaps do not bias downward and clamp at alpha = 1.0 (#429).
	if (gapCl < emaQpc && emaQpc > nomPer * 2LL) return (emaQpc + gapCl) / 2LL;
	return (emaQpc * 3LL + gapCl) / 4LL;
}

inline int64_t ResolveSubtickPlaybackPeriodQpc(int64_t usePer, int64_t nomPer, int64_t onTargetHi,
                                               int64_t realDt, int64_t spanQpc, int64_t preRenderGapEmaQpc,
                                               bool preRender, bool lastSubWasPreRender, bool seededEntry,
                                               int64_t gameGapEmaQpc = 0, bool lastBeforeSim = false,
                                               int64_t maxValidDt = 0)
{
	// Back-to-back 0-subtick PreRender->PreRender cycles (e.g. every 3rd frame at SimHz=60 / effPedHz=100)
	// carry a full render-interval step (realDt > onTargetHi): play spanQpc at 1.00x instead of dividing
	// by 1.15 into 13.9/14.8 ms, which froze vehicle, ped, and camera at alpha=1.0 (#429).
	// Similarly, when Game+List takes longer than nomPer (gameGapEmaQpc > onTargetHi, e.g. SimHz=60 / PedTick=200
	// with Game+List=5.4..8.3ms), extend the final subtick before origIdle() to cover gameGapEmaQpc (capped at
	// 2x span so velocity never drops below 0.50x) and keep spanQpc at 1.00x so running motion never hits alpha=1.0 (#429).
	if (!preRender && lastBeforeSim && gameGapEmaQpc > usePer) {
		const int64_t maxSpanStretch = (std::max)(spanQpc, nomPer) * 2LL;
		int64_t gapTarget = (std::min)(gameGapEmaQpc, maxSpanStretch);
		if (maxValidDt > 0 && gapTarget > maxValidDt) gapTarget = maxValidDt;
		if (gapTarget > usePer) usePer = gapTarget;
	}
	const bool cpuBoundCycle = seededEntry ||
		(!preRender && (realDt > onTargetHi || (lastBeforeSim && gameGapEmaQpc > onTargetHi))) ||
		(preRender && (realDt > onTargetHi || (!lastSubWasPreRender && preRenderGapEmaQpc > onTargetHi)));
	if (cpuBoundCycle) {
		if (spanQpc > usePer) usePer = spanQpc;
	} else if (usePer != nomPer || spanQpc > onTargetHi) {
		const int64_t minP = static_cast<int64_t>(static_cast<double>(spanQpc) / 1.15);
		if (minP > usePer) usePer = minP;
	}
	return usePer;
}

// Never seed m_subLast / m_subCam with periodQpc=0 on the entry origIdle tick where SubtickEngine
// turns active before any subtick has run (prevSubPeriod == 0), or Subtick #1 drops uPrev to 0 and
// teleports the camera ahead of the vehicle (#258/#607953).
inline int64_t ResolveHandoffSubtickPeriodQpc(bool keepSubTimeline, int64_t prevSubPeriod, int64_t usePeriod) noexcept
{
	return (keepSubTimeline && prevSubPeriod > 0) ? prevSubPeriod : usePeriod;
}

// Preserve GTA:SA's actual CTimer physics step (up to GTA's 100 ms single-tick cap) when a stall
// inside the preceding Game+List / Scene3D delayed CTimer::Update into a short wall-dt subtick (#258/#607953).
inline int64_t ResolveSubtickGameStepQpc(int64_t dtGame, int64_t realDt, int64_t nomPer,
                                         int64_t minStepQpc, int64_t maxValidDt, int64_t qpcFreq,
                                         bool seededEntry) noexcept
{
	const int64_t gtaMaxTickQpc = (qpcFreq > 0) ? ((qpcFreq * 100LL) / 1000LL) : maxValidDt;
	const int64_t maxGameStep = seededEntry
		? maxValidDt
		: (std::max)((std::max)((realDt * 5LL) / 4LL, nomPer), gtaMaxTickQpc);
	return (std::clamp)(dtGame, minStepQpc, (std::min)(maxGameStep, maxValidDt));
}

// Preserve full unplayed carry (prevSpan + stepQpc) across a short follow-up PRE/SUB tick right after
// a long physics step so playback drains smoothly at 1.15x instead of truncating and warping (#258/#607953).
inline int64_t ResolveSubtickTravelSpanQpc(int16_t mode, int64_t stepQpc, float uPrev, int64_t prevSpan,
                                           int64_t usePer, int64_t realDt, int64_t minStepQpc,
                                           int64_t maxValidDt) noexcept
{
	const int64_t carryCap = (uPrev > 0.0f && prevSpan > 0) ? (prevSpan + stepQpc) : 0LL;
	const int64_t maxSpan  = (std::min)(maxValidDt,
		(std::max)((std::max)((std::max)(usePer * 2LL, realDt * 2LL), stepQpc * 2LL), carryCap));
	return (std::clamp)(TargetTravelSpanQpc(mode, stepQpc, uPrev, prevSpan), minStepQpc, maxSpan);
}

// Guards initial pitch seed against mods like sensfix.asi that lower accelH for aiming (e.g. m53)
// without lowering accelV (#442/#477435: 4.0*accelV = +0.002520 vs -2.5*accelH = -0.000281 -> 9x pitch kick).
inline float ComputeSeedScalePitch(int16_t mode, float mulYaw, float mulPitch,
                                   float accelH, float useV, float ySign, float empGain) noexcept
{
	const float yawMag = fabsf(mulYaw * accelH);
	float pitMag = fabsf(mulPitch * useV);
	const bool aimMode = (mode == 53 || mode == 55 || mode == 65 || mode == 7 || mode == 8 ||
	                      mode == 16 || mode == 34 || mode == 45 || mode == 46 || mode == 51);
	if (aimMode && yawMag > 1e-7f && pitMag > yawMag * 1.8f)
		pitMag = yawMag;
	const float pitchSign = (mulPitch < 0.0f) ? -1.0f : 1.0f;
	return pitchSign * ySign * pitMag * empGain;
}

// Pure next-tick GTA:SA CCamera::Process transition cosine weight (pitch) & projected horizontal lever-arm ratio (yaw).
struct TransitionGainInput {
	bool     active       = false;
	uint32_t nowMs        = 0u;
	uint32_t startMs      = 0u;
	uint32_t durMs        = 0u;
	float    stopMove     = 0.0f;
	float    stopCatch    = 1.0f;
	uint32_t durTgtMs     = 0u;
	float    stopMoveTgt  = 0.0f;
	float    stopCatchTgt = 1.0f;
	float    src0[2]{};
	float    tgt0[2]{};
	float    src1[2]{};
	float    tgt1[2]{};
	float    stepMs       = 0.0f;
};

inline float ComputeTransitionMouseGainPure(const TransitionGainInput &in, float *outPitchGain = nullptr)
{
	constexpr float kPiF = 3.14159265358979323846f;
	if (outPitchGain) *outPitchGain = 1.0f;
	if (!in.active)
		return 1.0f;
	if (in.durMs == 0u || !isfinite(in.stopMove) || !isfinite(in.stopCatch) || in.stopCatch <= 1e-4f || in.nowMs < in.startMs) {
		if (outPitchGain) *outPitchGain = 0.0f;
		return 0.0f;
	}
	const float elapsedNext = static_cast<float>(in.nowMs - in.startMs) + (std::clamp)(in.stepMs, 0.0f, 55.0f);
	if (elapsedNext >= static_cast<float>(in.durMs))
		return 1.0f;
	const float frac = elapsedNext / static_cast<float>(in.durMs);
	if (frac <= in.stopMove) {
		if (outPitchGain) *outPitchGain = 0.0f;
		return 0.0f;
	}
	const float u = (std::clamp)((frac - in.stopMove) / in.stopCatch, 0.0f, 1.0f);
	const float w = 0.5f - 0.5f * cosf(u * kPiF);

	float wTgt = w;
	if (in.durTgtMs > 0u && isfinite(in.stopMoveTgt) && isfinite(in.stopCatchTgt) && in.stopCatchTgt > 1e-4f) {
		if (elapsedNext >= static_cast<float>(in.durTgtMs)) {
			wTgt = 1.0f;
		} else {
			const float fracT = elapsedNext / static_cast<float>(in.durTgtMs);
			wTgt = (fracT <= in.stopMoveTgt)
				? 0.0f
				: (0.5f - 0.5f * cosf((std::clamp)((fracT - in.stopMoveTgt) / in.stopCatchTgt, 0.0f, 1.0f) * kPiF));
		}
	}

	float lever = 1.0f, leverP = 1.0f;
	if (isfinite(in.src0[0]) && isfinite(in.src0[1]) && isfinite(in.tgt0[0]) && isfinite(in.tgt0[1]) &&
	    isfinite(in.src1[0]) && isfinite(in.src1[1]) && isfinite(in.tgt1[0]) && isfinite(in.tgt1[1])) {
		const float ax = in.src1[0] - in.tgt1[0], ay = in.src1[1] - in.tgt1[1];
		const float nx = (in.src0[0] + w * (in.src1[0] - in.src0[0])) - (in.tgt0[0] + wTgt * (in.tgt1[0] - in.tgt0[0]));
		const float ny = (in.src0[1] + w * (in.src1[1] - in.src0[1])) - (in.tgt0[1] + wTgt * (in.tgt1[1] - in.tgt0[1]));
		const float dAct  = hypotf(ax, ay);
		const float lNext = hypotf(nx, ny);
		if (dAct > 0.25f && dAct < 50.0f && lNext > 0.25f && lNext < 50.0f) {
			const float cosD = (std::clamp)((ax * nx + ay * ny) / (dAct * lNext), 0.25f, 1.0f);
			lever  = (std::clamp)((dAct * cosD) / lNext, 0.45f, 1.80f);
			leverP = (std::clamp)(dAct / lNext, 0.45f, 1.80f);
		}
	}
	if (outPitchGain) *outPitchGain = w * leverP;
	return w * lever;
}

// Exact double-precision camera world position from a D3D9 View matrix: camPos = -t * R^-1 (Cramer's rule).
// Never assumes R is orthonormal (R^T == R^-1): even 1e-4 float32 drift in RwMatrixInvert (cLen=0.9999)
// causes 0.50-0.72m position jumps at 3500m from origin when using -t * R^T!
inline void ExtractViewCamPos(const D3DMATRIX &v, float outPos[3])
{
	const double r0x = v._11, r0y = v._21, r0z = v._31;
	const double r1x = v._12, r1y = v._22, r1z = v._32;
	const double r2x = v._13, r2y = v._23, r2z = v._33;
	const double c12x = r1y * r2z - r1z * r2y, c12y = r1z * r2x - r1x * r2z, c12z = r1x * r2y - r1y * r2x;
	const double c20x = r2y * r0z - r2z * r0y, c20y = r2z * r0x - r2x * r0z, c20z = r2x * r0y - r2y * r0x;
	const double c01x = r0y * r1z - r0z * r1y, c01y = r0z * r1x - r0x * r1z, c01z = r0x * r1y - r0y * r1x;
	const double det = r0x * c12x + r0y * c12y + r0z * c12z;
	if (det > 1e-9 || det < -1e-9) {
		const double inv = -1.0 / det;
		const double tx = v._41, ty = v._42, tz = v._43;
		outPos[0] = static_cast<float>((tx * c12x + ty * c20x + tz * c01x) * inv);
		outPos[1] = static_cast<float>((tx * c12y + ty * c20y + tz * c01y) * inv);
		outPos[2] = static_cast<float>((tx * c12z + ty * c20z + tz * c01z) * inv);
	} else {
		outPos[0] = -(v._41 * v._11 + v._42 * v._12 + v._43 * v._13);
		outPos[1] = -(v._41 * v._21 + v._42 * v._22 + v._43 * v._23);
		outPos[2] = -(v._41 * v._31 + v._42 * v._32 + v._43 * v._33);
	}
}

// Advance vehicle subtick publishQpc to the latest RenderThread evaluation frontier when RenderThread is
// slightly ahead of wall clock (e.g. +2.5 ms simEvalLeadQpc). Keeps prevTargetPos/prevVeh anchored at
// the exact displayed frontier so a post-freeze period stretch (V_new < V_old) never teleports backwards.
inline int64_t ResolveVehicleSubtickPublishQpc(int64_t wallNowQpc, int64_t rtLastEvalQpc,
                                               int64_t prevPubQpc, int64_t qpcFreq)
{
	int64_t pubQpc = wallNowQpc;
	const int64_t maxLeadQpc = (qpcFreq > 0) ? ((qpcFreq * 8LL) / 1000LL) : 0LL;
	if (rtLastEvalQpc > pubQpc && maxLeadQpc > 0 && (rtLastEvalQpc - pubQpc) <= maxLeadQpc)
		pubQpc = rtLastEvalQpc;
	if (prevPubQpc > 0 && pubQpc < prevPubQpc)
		pubQpc = prevPubQpc;
	return pubQpc;
}

// Zero-Latency Spherical Orbit Camera Interpolator:
// - Decomposes camera into exact World-Z (yaw, pitch, roll) + yaw-aligned 3rd-person orbit offset around CamTargetEntity
//   so horizontal mouse motion has 0.0 deg vertical bobbing, 0.0 roll wobble, and 0.0 chord zoom.
// - Applies live 1000 Hz RawInput mouse deltas on top of C0-continuous non-mouse interpolation (< 1 ms mouse lag even at 20 Hz Sim)
//   with per-mode automatic sensitivity calibration (works with any sensfix/DPI/FOV).
class Camera1000Hz {
public:
	static Camera1000Hz &Instance();

	bool Install();
	void Shutdown();

	// [SimThread] Called once per Sim tick when the frame's View/Proj matrices are sealed.
	void PublishSimView(const D3DMATRIX &simView, const D3DMATRIX &simProj, uint64_t frameId, int64_t simPeriodQpc, const void *snappedVehicle, int64_t tickQpc);
	// [SimThread] Called after each subtick (or post-CGame::Process pre-render) so camera orientation & transition gain stay <2ms fresh!
	void PublishSubtickCamera(int64_t subtickPeriodQpc, bool preRender = false, bool lastBeforeSim = false);

	// [RenderThread] Computes zero-lag live View matrix, sub-tick alpha [0..1], FOV proj scale & radar delta yaw.
	bool BuildLiveView(D3DMATRIX &outView, float &outSubTickAlpha, float &outProjScale, float &outRadarDYaw,
	                   int64_t nowQpc, uint64_t frameId) const;
	// [RenderThread] exact evalQpc used by the most recent BuildLiveView() call (locks Ped/Car/Weapon to Camera phase).
	int64_t LastRtEvalQpc() const { return m_rtLastEvalQpc; }
	bool    MatchesRtVehiclePose(int64_t nowQpc, int64_t pubQpc) const
	{
		return nowQpc == m_rtLastEvalQpc && pubQpc > 0 && pubQpc == m_rtVehiclePubQpc;
	}
	bool    LastRtSnapped() const { return m_rtLastSnapped; }
	bool    LastRtSnapFallback() const { return m_rtLastSnapFallback; }
	// [SimThread] exact publishQpc / adaptive periodQpc of latest Sim or Subtick camera publish (locks LocalLivePose phase).
	int64_t LastSimPublishQpc() const { return m_prevSnap.publishQpc; }
	bool    LastSimSnapped() const { return m_prevSnap.snapped; }
	int64_t LastSubPublishQpc() const { return m_subLast.valid ? m_subLast.publishQpc : 0; }
	int64_t LastSubPeriodQpc() const { return m_subLast.valid ? m_subLast.periodQpc : 0; }
	int64_t LastSubAcceptedPublishQpc() const { return m_subCam.valid ? m_subCam.publishQpc : 0; }
	int64_t LastSubAcceptedWallQpc() const { return m_subCam.valid ? m_subAcceptedWallQpc : 0; }
	int64_t LastSubAcceptedPeriodQpc() const { return m_subCam.valid ? m_subCam.periodQpc : 0; }
	bool    LastSubSnapped() const { return m_subLast.valid && m_subLast.snapped; }

	// [SimThread] Hook callback immediately after CPad::UpdateMouse drains DirectInput8.
	void    OnPadUpdateMouse();
	void    NotifySimTickStarted();
	void    SetFrameHasMovingEntities(bool hasMotion) { m_frameHasMotion = hasMotion; }
	bool    LastSubTickAllowed() const { return m_lastAllowed; }
	bool    LastSimTickRotated() const { return m_lastTickRotated; }
	void    SetUiCursorActive(bool active) { m_uiCursorActive.store(active, std::memory_order_relaxed); }
	bool    LastMouseIgnored() const { return m_prevSnap.mouseIgnored; }
	bool    IsPadMouseBlocked() const { return m_padMouseBlocked.load(std::memory_order_relaxed); }
	int16_t LastMode() const { return m_lastMode; }
	WorldHandoff LastWorldHandoff() const { return m_worldHandoff; }
	static bool  IsAimingYawLockMode(int16_t m) { return m == 53 || m == 55 || m == 7 || m == 8 || m == 51; }
	static float ComputeTransitionMouseGain(const uint8_t *camBase, const uint8_t *cam, float stepMs, float *outPitchGain = nullptr);
	struct TransEvalParams {
		bool     active       = false;
		uint32_t startMs      = 0u;
		uint32_t durMs        = 0u;
		uint32_t durTgtMs     = 0u;
		float    elapsedMs    = 0.0f;
		float    stopMove     = 0.0f;
		float    stopCatch    = 1.0f;
		float    stopMoveTgt  = 0.0f;
		float    stopCatchTgt = 1.0f;
		float    src0[3]{};
		float    tgt0[3]{};
		float    src1[3]{};
		float    tgt1[3]{};
		float    baseEvalYaw   = 0.0f;
		float    baseEvalPitch = 0.0f;
		float    baseW         = 0.0f;
		float    entryYawOff   = 0.0f;
		float    entryPitchOff = 0.0f;
	};
	static bool  EvalGtaTransition(const TransEvalParams &tr, float rawLiveDYaw, float rawLiveDPitch, float dtMs,
	                               float &outYaw, float &outPitch, float &outW);
	static float EvalTransitionEntryDecay(const TransEvalParams &tr, float dtMs, float w)
	{
		const float d = (dtMs < 0.0f) ? 0.0f : ((dtMs > 60.0f) ? 60.0f : dtMs);
		const float t = (tr.elapsedMs + d > 0.0f) ? (tr.elapsedMs + d) : 0.0f;
		return (1.0f - w) * expf(-t * (1.0f / 55.0f));
	}
	bool    IsSimAimingYawLocked() const;
	void    ReadRtLocalAim(float out[4]) const { memcpy(out, m_rtLocalAim, 16); }
	bool    IsRtLocalAiming() const { return m_rtLocalAimActive; }
	void    ResetRtLocalAim() const { m_rtLocalAim[0] = m_rtLocalAim[1] = m_rtLocalAim[2] = 0.0f; m_rtLocalAim[3] = 1.0f; m_rtLocalAimActive = false; }

private:
	Camera1000Hz() = default;

	static constexpr uint32_t kRingSlots  = 8u; // Matches D3D11Presenter::kNumSlots=8 (prevents ring aliasing & useSub drops on ExecSlow bursts)
	static constexpr uint32_t kMaxCamMode = 80u;

	struct CalibAxisTrack {
		float   candVal    = 0.0f;
		uint8_t candStreak = 0;
	};

	struct CalibEntry {
		float          scaleYaw   = 0.0f;
		float          scalePitch = 0.0f;
		float          lastAccelH = 0.0f;
		float          lastAccelV = 0.0f;
		uint32_t       yawHits    = 0;
		uint32_t       pitchHits  = 0;
		CalibAxisTrack yawTrack{};
		CalibAxisTrack pitchTrack{};
		uint8_t        xInv       = 0;
		uint8_t        yInv       = 1;
		bool           seeded     = false;
		bool           empSeeded  = false;
	};

	struct Snapshot {
		D3DMATRIX currView{};
		float     currPos[3]        = {};
		float     prevPos[3]        = {};
		float     currTargetPos[3]  = {};
		float     prevTargetPos[3]  = {};
		float     localOffCurr[3]   = {};
		float     localOffPrev[3]   = {};
		float     pivotZ            = 0.0f;
		float     currYaw           = 0.0f;
		float     currPitch         = 0.0f;
		float     currRoll          = 0.0f;
		float     nonMouseDYaw      = 0.0f;
		float     nonMouseDPitch    = 0.0f;
		float     nonMouseDRoll     = 0.0f;
		float     scaleYaw          = 0.0f;
		float     scalePitch        = 0.0f;
		float     fovScale           = 1.0f;
		float     liveMouseGain      = 1.0f;
		float     liveMouseGainPitch = 1.0f;
		float     prevProjY         = 0.0f;
		float     currProjY         = 0.0f;
		int32_t   baseRawX          = 0;
		int32_t   baseRawY          = 0;
		bool      flipRight         = false;
		bool      hasTarget         = false;
		bool      isFirstPerson     = false;
		int16_t   mode              = 0;
		int8_t    pitchClampDir     = 0;
		bool      subTickAllowed    = false;
		bool      mouseIgnored      = false;
		bool      vehicleAttached   = false;
		bool      snapped           = true;
		uint64_t  frameId           = 0;
		int64_t   publishQpc        = 0;
		int64_t   simPeriodQpc      = 1;
	};

	struct SubCamState {
		uint64_t baseFrameId    = 0;
		int64_t  publishQpc     = 0;
		int64_t  periodQpc      = 1;
		float    currYaw        = 0.0f;
		float    currPitch      = 0.0f;
		float    currRoll       = 0.0f;
		float    nonMouseDYaw   = 0.0f;
		float    nonMouseDPitch = 0.0f;
		float    nonMouseDRoll  = 0.0f;
		float    currTargetPos[3]{};
		float    prevTargetPos[3]{};
		float    localOffCurr[3]{};
		float    localOffPrev[3]{};
		float    pivotZ         = 0.0f;
		float    scaleYaw       = 0.0f;
		float    scalePitch     = 0.0f;
		float    fovScale           = 1.0f;
		float    prevFovScale       = 1.0f;
		float    liveMouseGain      = 1.0f;
		float    liveMouseGainPitch = 1.0f;
		int32_t  baseRawX       = 0;
		int32_t  baseRawY       = 0;
		int16_t  mode           = 0;
		int8_t   pitchClampDir  = 0;
		bool     mouseIgnored   = false;
		bool     vehicleAttached = false;
		bool     valid          = false;
		bool     snapped        = false;
		TransEvalParams tr{};
	};

	static bool  IsFirstPersonMode(int16_t mode);
	void         SeedModeCalibration(int16_t mode, CalibEntry &c) const;
	bool        ReadSubCamLockFree(SubCamState &out, int64_t latchLivePoseQpc = 0) const;
	void         FinalizeSubtickHandoff(Snapshot &next, uint64_t frameId, int64_t originQpc, int64_t usePeriod, bool allow, bool inTransition, bool lmbHeld);

	// 4-slot per-frameId seqlock ring (plain MOV acquire loads on x86, zero LOCK prefixes)
	mutable std::atomic<uint32_t> m_slotSeq[kRingSlots]{};
	Snapshot                      m_snaps[kRingSlots]{};
	mutable std::atomic<uint32_t> m_subCamSeq{ 0u };
	SubCamState                   m_subCam{};
	SubCamState                   m_subLast{}; // [SimThread] latest 500Hz subtick camera state
	bool                          m_subCamUsed        = false;
	bool                          m_preRenderSubPub   = false;
	bool                          m_camMatrixVerified = false;
	// Generation counter incremented by MainThread on Install()/Shutdown() to invalidate [RenderThread] cache race-free
	std::atomic<uint32_t>         m_cacheGen{ 0u };
	// [RenderThread]-only snapshot cache & telemetry batching
	mutable uint32_t              m_rtCachedGen       = UINT32_MAX;
	mutable uint64_t              m_rtCachedFrameId   = UINT64_MAX;
	mutable Snapshot              m_rtCachedSnap{};
	mutable uint32_t              m_rtCamAppliedBatch = 0u;
	mutable int64_t               m_rtVehiclePubQpc  = 0; // [RenderThread]
	mutable int64_t               m_rtLastEvalQpc     = 0;
	mutable std::atomic<int64_t>  m_rtLastEvalQpcAtomic{ 0 };
	mutable bool                  m_rtLastSnapped      = false;
	mutable bool                  m_rtLastSnapFallback = false;
	Snapshot              m_prevSnap{}; // [SimThread]
	CalibEntry            m_calib[kMaxCamMode]{};
	const void           *m_prevTargetEnt   = nullptr;
	int16_t               m_prevMode        = -1;
	bool                  m_prevInTransition = false;
	bool                  m_lastAllowed     = false;
	CameraDiagModeTracker m_diagMode;
	bool                  m_lastTickRotated = false;
	std::atomic<bool>     m_uiCursorActive{ false };
	std::atomic<bool>     m_padMouseBlocked{ false };
	int32_t               m_padZeroRawAccum = 0;
	int16_t               m_lastMode        = 0;
	bool                  m_hasPrev         = false;
	bool                  m_installed       = false;
	bool                  m_yPatchedToX        = false;
	bool                  m_vanillaDInputMouse = true;
	bool                  m_verifiedRawParityX    = false;
	bool                  m_verifiedRawParityY    = false;
	uint8_t               m_rawParityXStreak      = 0;
	uint8_t               m_rawParityYStreak      = 0;
	int8_t                m_rawParityYSign        = 0; // +1 normal, -1 negated Y (e.g. mousefix.asi)
	bool                  m_camStillIgnored       = false;
	bool                  m_lastSubWasPreRender   = false;
	bool                  m_subSeededFromSim      = false;
	uint32_t              m_subPrevTimeMs         = 0;
	int64_t               m_preRenderGapEmaQpc    = 0;
	int64_t               m_gameGapEmaQpc         = 0;
	int64_t               m_qpcFreq               = 10000000LL;
	bool                  m_frameHasMotion  = false;
	bool                  m_hasBaseRaw      = false;
	bool                  m_tickLmbHeld     = false;
	bool                  m_tickRmbHeld     = false;
	bool                  m_tickClickValid   = false;
	bool                  m_tickClickHasFire = false;
	int32_t               m_tickClickRawX    = 0;
	int32_t               m_tickClickRawY    = 0;
	int32_t               m_tickClickPostDx  = 0;
	int64_t               m_tickClickQpc     = 0;
	int64_t               m_tickClickPadQpc  = 0;
	float                 m_tickClickFireYaw = 0.0f;
	float                 m_tickClickFirePit = 0.0f;
	float                 m_tickClickLiveYaw = 0.0f;
	float                 m_tickClickLivePit = 0.0f;
	float                 m_tickClickPostDrf = 0.0f;
	bool                  m_tickClickHasLive = false;
	float                 m_tickGtaDx       = 0.0f;
	float                 m_tickGtaDy       = 0.0f;
	int32_t               m_baseRawX        = 0;
	int32_t               m_baseRawY        = 0;
	int32_t               m_tickBaseRawX    = 0;
	int32_t               m_tickBaseRawY    = 0;
	int32_t               m_tickConsumedDx  = 0;
	int32_t               m_tickConsumedDy  = 0;
	int32_t               m_prevRawX        = 0;
	int32_t               m_prevRawY        = 0;
	int32_t               m_tickRawDx       = 0;
	int32_t               m_tickRawDy       = 0;
	int32_t               m_tickBaseLagX    = 0;
	int32_t               m_tickBaseLagY    = 0;
	bool                  m_tickBaseFb      = false;
	int64_t               m_emaPeriodQpc     = 0;
	int64_t               m_prevSpanQpc      = 0;
	int64_t               m_prevWorldTickQpc = 0; // [SimThread] Full tick that produced the last vehicle pose.
	int64_t               m_lastNomPeriodQpc = 0;
	int64_t               m_prevPublishQpc   = 0;
	int64_t               m_interpOriginQpc  = 0;
	int64_t               m_subEmaPeriodQpc  = 0;
	int64_t               m_subPrevSpanQpc   = 0;
	int64_t               m_subPrevWallQpc   = 0;
	int64_t               m_subAcceptedWallQpc = 0;
	uint8_t               m_subNomLockStreak = 0;
	uint8_t               m_subSlowStreak    = 0;
	uint8_t               m_nomLockStreak    = 0;
	uint8_t               m_slowStreak       = 0;
	WorldHandoff          m_worldHandoff{}; // [SimThread]
	volatile long         m_simTickId        = 0;
	volatile long         m_lastMouseTickId = -1;
	mutable float         m_rtLocalAim[4]    = { 0.0f, 0.0f, 0.0f, 1.0f };
	mutable bool          m_rtLocalAimActive = false;
};

} // namespace mc::input
