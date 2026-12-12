// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "camera_1000hz.h"
#include "raw_input_thread.h"
#include "../core/config.h"
#include "../core/gta_addrs.h"
#include "../core/patch.h"
#include "../core/rw_types.h"

#include <algorithm>
#include <math.h>
#include <string.h>
#include <windows.h>

namespace mc::input {

namespace {

constexpr uintptr_t kOffTransitionState     = 0x058u;
constexpr uintptr_t kOffActiveCam           = 0x059u;
constexpr uintptr_t kOffTimeTransStart      = 0x078u;
constexpr uintptr_t kOffTransDuration       = 0x07Cu;
constexpr uintptr_t kOffTransDurTarget      = 0x080u;
constexpr uintptr_t kOffCamsArray           = 0x174u;
constexpr uintptr_t kCamStride              = 0x238u;
constexpr uintptr_t kOffSrcWhenInterPol     = 0x8D8u;
constexpr uintptr_t kOffTgtWhenInterPol     = 0x8E4u;
constexpr uintptr_t kOffCameraMatrix        = 0x974u; // CCamera::m_mCameraMatrix (right=+0, up/fwd=+0x10, at/up=+0x20, pos=+0x30)
constexpr uintptr_t kOffFracStopMoving      = 0xC10u;
constexpr uintptr_t kOffFracStopCatchUp     = 0xC14u;
constexpr uintptr_t kOffFracStopMovingTgt   = 0xC18u;
constexpr uintptr_t kOffFracStopCatchUpTgt  = 0xC1Cu;
constexpr uintptr_t kCamOffMode             = 0x00Cu;
constexpr uintptr_t kCamOffFov              = 0x0B4u;
constexpr uintptr_t kCamOffTgtFudgeInter    = 0x148u;
constexpr uintptr_t kCamOffSource           = 0x19Cu;
constexpr uintptr_t kCamOffTargetEnt        = 0x21Cu;
constexpr uintptr_t kEntityOffRwObject  = 0x018u;
constexpr uintptr_t kPlaceableOffMatPtr = 0x014u;
constexpr uintptr_t kPlaceableOffPos    = 0x004u;
constexpr uintptr_t kMatrixOffPos       = 0x030u;

constexpr float kPi    = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;

inline float WrapPiSub(float a)
{
	while (a >  kPi) a -= kTwoPi;
	while (a < -kPi) a += kTwoPi;
	return a;
}

inline void Norm3(float v[3])
{
	const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 1e-6f) { const float inv = 1.0f / l; v[0] *= inv; v[1] *= inv; v[2] *= inv; }
}

struct SubCamProbe {
	bool    valid          = false;
	bool    inTransition   = false;
	int16_t mode           = 0;
	float   fovScale            = 1.0f;
	float   transMouseGain      = 1.0f;
	float   transMouseGainPitch = 1.0f;
	float   yaw            = 0.0f;
	float   pitch          = 0.0f;
	float   roll           = 0.0f;
	float   camPos[3]{};
	bool    hasLocalOff    = false;
	float   localOff[3]{};
};

void ProbeSubtickCameraSeh(SubCamProbe &out, const void *expectedTargetEnt, float nextStepMs)
{
	__try {
		const uint8_t *camBase = reinterpret_cast<const uint8_t *>(gta::kTheCamera);
		const uint8_t active = camBase[kOffActiveCam];
		if (active >= 3u) return;
		const uint8_t *cam = camBase + kOffCamsArray + active * kCamStride;
		const int16_t mode = *reinterpret_cast<const int16_t *>(cam + kCamOffMode);
		if (mode != 4 && mode != 53 && mode != 55 && mode != 65) return;
		const void *ent = *reinterpret_cast<const void *const *>(cam + kCamOffTargetEnt);
		if (expectedTargetEnt && ent != expectedTargetEnt) return;

		float fov = *reinterpret_cast<const float *>(cam + kCamOffFov);
		if (!isfinite(fov) || fov < 1.0f || fov > 170.0f) fov = 70.0f;
		out.mode           = mode;
		out.fovScale       = fov * 0.0125f;
		out.inTransition   = (camBase[kOffTransitionState] != 0);
		out.transMouseGain = Camera1000Hz::ComputeTransitionMouseGain(camBase, cam, nextStepMs, &out.transMouseGainPitch);

		// CCamera::m_mCameraMatrix: +0x10 = up (GTA Forward = D3D At), +0x20 = at (GTA Up = D3D Up), +0x30 = pos.
		const float *fwd = reinterpret_cast<const float *>(camBase + kOffCameraMatrix + 0x10u);
		const float *upv = reinterpret_cast<const float *>(camBase + kOffCameraMatrix + 0x20u);
		const float *pos = reinterpret_cast<const float *>(camBase + kOffCameraMatrix + 0x30u);
		if (!isfinite(fwd[0]) || !isfinite(fwd[1]) || !isfinite(fwd[2]) ||
		    !isfinite(upv[0]) || !isfinite(upv[1]) || !isfinite(upv[2]) ||
		    !isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]))
			return;
		float c2[3] = { fwd[0], fwd[1], fwd[2] };
		float c1[3] = { upv[0], upv[1], upv[2] };
		Norm3(c2); Norm3(c1);
		const float horiz = sqrtf(c2[0] * c2[0] + c2[1] * c2[1]);
		out.pitch = atan2f(c2[2], horiz);
		if (horiz <= 1e-4f) return;
		out.yaw = atan2f(c2[1], c2[0]);
		const float sy = sinf(out.yaw), cy = cosf(out.yaw);
		const float right0[3] = { sy, -cy, 0.0f };
		float up0[3] = {
			right0[1] * c2[2] - right0[2] * c2[1],
			right0[2] * c2[0] - right0[0] * c2[2],
			right0[0] * c2[1] - right0[1] * c2[0]
		};
		Norm3(up0);
		out.roll = atan2f(c1[0] * right0[0] + c1[1] * right0[1] + c1[2] * right0[2],
		                  c1[0] * up0[0]    + c1[1] * up0[1]    + c1[2] * up0[2]);
		out.camPos[0] = pos[0]; out.camPos[1] = pos[1]; out.camPos[2] = pos[2];

		if (ent && reinterpret_cast<uintptr_t>(ent) >= 0x10000u) {
			const auto *e = static_cast<const uint8_t *>(ent);
			const float *tp = nullptr;
			const auto *rwObj = *reinterpret_cast<const rw::RwObject *const *>(e + kEntityOffRwObject);
			if (rwObj && reinterpret_cast<uintptr_t>(rwObj) >= 0x10000u &&
			    rwObj->parent && reinterpret_cast<uintptr_t>(rwObj->parent) >= 0x10000u) {
				const auto *fr = static_cast<const rw::RwFrame *>(rwObj->parent);
				const auto *root = (fr->root && reinterpret_cast<uintptr_t>(fr->root) >= 0x10000u) ? fr->root : fr;
				tp = &root->ltm.pos.x;
			}
			if (!tp) {
				const uint8_t *mat = *reinterpret_cast<const uint8_t *const *>(e + kPlaceableOffMatPtr);
				tp = (mat && reinterpret_cast<uintptr_t>(mat) >= 0x10000u)
					? reinterpret_cast<const float *>(mat + kMatrixOffPos)
					: reinterpret_cast<const float *>(e + kPlaceableOffPos);
			}
			if (tp && isfinite(tp[0]) && isfinite(tp[1]) && isfinite(tp[2])) {
				const float wx = pos[0] - tp[0], wy = pos[1] - tp[1], wz = pos[2] - tp[2];
				out.localOff[0] =  wx * cy + wy * sy;
				out.localOff[1] = -wx * sy + wy * cy;
				out.localOff[2] =  wz;
				out.hasLocalOff = true;
			}
		}
		out.valid = true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		out.valid = false;
	}
}

} // namespace

// Exact next-tick GTA:SA CCamera::Process transition cosine weight (pitch) & projected horizontal lever-arm ratio (yaw).
// Caller must invoke inside SEH __try with validated camBase/cam pointers.
float Camera1000Hz::ComputeTransitionMouseGain(const uint8_t *camBase, const uint8_t *cam, float stepMs, float *outPitchGain)
{
	if (outPitchGain) *outPitchGain = 1.0f;
	if (camBase[kOffTransitionState] == 0)
		return 1.0f;
	const uint32_t nowMs   = *reinterpret_cast<const uint32_t *>(gta::kTimerTimeMs);
	const uint32_t startMs = *reinterpret_cast<const uint32_t *>(camBase + kOffTimeTransStart);
	const uint32_t durMs   = *reinterpret_cast<const uint32_t *>(camBase + kOffTransDuration);
	const float stopMove   = *reinterpret_cast<const float *>(camBase + kOffFracStopMoving);
	const float stopCatch  = *reinterpret_cast<const float *>(camBase + kOffFracStopCatchUp);
	if (durMs == 0u || !isfinite(stopMove) || !isfinite(stopCatch) || stopCatch <= 1e-4f || nowMs < startMs) {
		if (outPitchGain) *outPitchGain = 0.0f;
		return 0.0f;
	}
	const float elapsedNext = static_cast<float>(nowMs - startMs) + ((stepMs > 0.0f && stepMs < 50.0f) ? stepMs : 0.0f);
	if (elapsedNext >= static_cast<float>(durMs))
		return 1.0f;
	const float frac = elapsedNext / static_cast<float>(durMs);
	if (frac <= stopMove) {
		if (outPitchGain) *outPitchGain = 0.0f;
		return 0.0f;
	}
	const float u = (std::clamp)((frac - stopMove) / stopCatch, 0.0f, 1.0f);
	const float w = 0.5f - 0.5f * cosf(u * kPi);
	if (outPitchGain) *outPitchGain = w;

	float wTgt = w;
	const uint32_t durTgtMs  = *reinterpret_cast<const uint32_t *>(camBase + kOffTransDurTarget);
	const float stopMoveTgt  = *reinterpret_cast<const float *>(camBase + kOffFracStopMovingTgt);
	const float stopCatchTgt = *reinterpret_cast<const float *>(camBase + kOffFracStopCatchUpTgt);
	if (durTgtMs > 0u && isfinite(stopMoveTgt) && isfinite(stopCatchTgt) && stopCatchTgt > 1e-4f) {
		if (elapsedNext >= static_cast<float>(durTgtMs)) {
			wTgt = 1.0f;
		} else {
			const float fracT = elapsedNext / static_cast<float>(durTgtMs);
			wTgt = (fracT <= stopMoveTgt) ? 0.0f : (0.5f - 0.5f * cosf((std::clamp)((fracT - stopMoveTgt) / stopCatchTgt, 0.0f, 1.0f) * kPi));
		}
	}

	const float *src0 = reinterpret_cast<const float *>(camBase + kOffSrcWhenInterPol);
	const float *tgt0 = reinterpret_cast<const float *>(camBase + kOffTgtWhenInterPol);
	const float *src1 = reinterpret_cast<const float *>(cam + kCamOffSource);
	const float *tgt1 = reinterpret_cast<const float *>(cam + kCamOffTgtFudgeInter);
	float lever = 1.0f;
	if (isfinite(src0[0]) && isfinite(src0[1]) && isfinite(tgt0[0]) && isfinite(tgt0[1]) &&
	    isfinite(src1[0]) && isfinite(src1[1]) && isfinite(tgt1[0]) && isfinite(tgt1[1])) {
		const float ax = src1[0] - tgt1[0], ay = src1[1] - tgt1[1];
		const float nx = (src0[0] + w * (src1[0] - src0[0])) - (tgt0[0] + wTgt * (tgt1[0] - tgt0[0]));
		const float ny = (src0[1] + w * (src1[1] - src0[1])) - (tgt0[1] + wTgt * (tgt1[1] - tgt0[1]));
		const float dAct  = hypotf(ax, ay);
		const float lNext = hypotf(nx, ny);
		if (dAct > 0.25f && dAct < 50.0f && lNext > 0.25f && lNext < 50.0f) {
			const float cosD = (std::clamp)((ax * nx + ay * ny) / (dAct * lNext), 0.25f, 1.0f);
			lever = (std::clamp)((dAct * cosD) / lNext, 0.45f, 1.80f);
		}
	}
	return w * lever;
}

bool Camera1000Hz::IsSimAimingYawLocked() const
{
	__try {
		const uint8_t *camBase = reinterpret_cast<const uint8_t *>(gta::kTheCamera);
		const uint8_t active = camBase[kOffActiveCam];
		if (active < 3u)
			return IsAimingYawLockMode(*reinterpret_cast<const int16_t *>(camBase + kOffCamsArray + active * kCamStride + kCamOffMode));
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	return IsAimingYawLockMode(m_lastMode);
}

void Camera1000Hz::PublishSubtickCamera(int64_t subtickPeriodQpc)
{
	if (!g_cfg.cameraInterp || !m_hasPrev || !m_lastAllowed || !m_camMatrixVerified || m_prevSnap.snapped)
		return;
	if (!m_prevSnap.hasTarget || m_prevSnap.isFirstPerson)
		return;

	LARGE_INTEGER nowLi{}, freqLi{};
	QueryPerformanceCounter(&nowLi);
	QueryPerformanceFrequency(&freqLi);
	const int64_t per = (subtickPeriodQpc > 0) ? subtickPeriodQpc : 1;
	const float stepMs = (freqLi.QuadPart > 0) ? static_cast<float>(static_cast<double>(per) * 1000.0 / static_cast<double>(freqLi.QuadPart)) : 2.0f;

	SubCamProbe p{};
	ProbeSubtickCameraSeh(p, m_prevTargetEnt, stepMs);
	if (!p.valid || !p.hasLocalOff)
		return;

	const SubCamState &prev = m_subLast;
	float uPrev = 0.0f;
	if (prev.valid && prev.publishQpc > 0 && prev.periodQpc > 0) {
		const float prevA = (std::clamp)(static_cast<float>(static_cast<double>(nowLi.QuadPart - prev.publishQpc) / static_cast<double>(prev.periodQpc)), 0.0f, 1.12f);
		uPrev = (std::clamp)(1.0f - prevA, -0.12f, 0.85f);
	}

	const uint32_t mIdx = (p.mode >= 0 && p.mode < static_cast<int16_t>(kMaxCamMode)) ? static_cast<uint32_t>(p.mode) : 0u;
	CalibEntry &cal = m_calib[mIdx];
	const bool needEmp = (cal.yawHits == 0u && !cal.empSeeded) && ((p.mode != 4 && m_calib[4].yawHits >= 2u) || (p.mode != 53 && m_calib[53].yawHits >= 2u));
	if (!cal.seeded || needEmp) SeedModeCalibration(p.mode, cal);

	const int32_t subDx = m_tickBaseRawX - prev.baseRawX;
	const int32_t subDy = m_tickBaseRawY - prev.baseRawY;
	const float actualDYaw   = WrapPiSub(p.yaw - prev.currYaw);
	const float actualDPitch = p.pitch - prev.currPitch;
	const float actualDRoll  = WrapPiSub(p.roll - prev.currRoll);
	// Reject respawn teleports / camera cuts (>4m in 2ms or >43 deg in 2ms).
	const float dpx = p.camPos[0] - m_prevSnap.currPos[0];
	const float dpy = p.camPos[1] - m_prevSnap.currPos[1];
	const float dpz = p.camPos[2] - m_prevSnap.currPos[2];
	if ((dpx * dpx + dpy * dpy + dpz * dpz) > 64.0f || fabsf(actualDYaw) > 0.75f || fabsf(actualDPitch) > 0.75f)
		return;

	const float prevGainY = prev.fovScale * prev.liveMouseGain;
	const float prevGainP = prev.fovScale * prev.liveMouseGainPitch;
	const float predDYaw   = (std::clamp)(static_cast<float>(subDx) * prev.scaleYaw   * prevGainY, -1.5f, 1.5f);
	float       predDPitch = (std::clamp)(static_cast<float>(subDy) * prev.scalePitch * prevGainP, -0.9f, 0.9f);
	if ((prev.pitchClampDir > 0 && predDPitch > 0.0f) || (prev.pitchClampDir < 0 && predDPitch < 0.0f))
		predDPitch = 0.0f;
	const bool  hitPitWall = !p.inTransition && !m_tickLmbHeld && (fabsf(p.pitch) > 0.35f) &&
	                         (fabsf(predDPitch) > 0.002f) && (fabsf(actualDPitch) < 0.0015f);
	int8_t      pitClampDir = 0;
	if (hitPitWall)
		pitClampDir = (predDPitch > 0.0f) ? 1 : -1;
	else if (fabsf(predDPitch) <= 0.002f && fabsf(actualDPitch) < 0.0015f)
		pitClampDir = prev.pitchClampDir;

	int32_t curRawX = m_tickBaseRawX, curRawY = m_tickBaseRawY;
	if (RawInputThread::Instance().IsRunning()) RawInputThread::Instance().ReadTotalRaw(curRawX, curRawY);
	const float dGainY = (prev.scaleYaw * prevGainY) - (cal.scaleYaw * p.fovScale * p.transMouseGain);
	const float dGainP = (prev.scalePitch * prevGainP) - (cal.scalePitch * p.fovScale * p.transMouseGainPitch);
	const float gStepY = (fabsf(dGainY) > 1e-7f) ? (std::clamp)(static_cast<float>(curRawX - m_tickBaseRawX) * dGainY, -0.5f, 0.5f) : 0.0f;
	const float gStepP = (pitClampDir == 0 && prev.pitchClampDir == 0 && fabsf(dGainP) > 1e-7f)
		? (std::clamp)(static_cast<float>(curRawY - m_tickBaseRawY) * dGainP, -0.4f, 0.4f) : 0.0f;

	SubCamState next{};
	next.baseFrameId    = m_prevSnap.frameId;
	next.publishQpc     = nowLi.QuadPart;
	next.periodQpc      = per;
	next.currYaw        = p.yaw;
	next.currPitch      = p.pitch;
	next.currRoll       = p.roll;
	next.nonMouseDYaw   = WrapPiSub(actualDYaw - predDYaw - gStepY + uPrev * prev.nonMouseDYaw);
	next.nonMouseDPitch = (hitPitWall && prev.pitchClampDir != 0) ? 0.0f : (actualDPitch - predDPitch - gStepP + uPrev * prev.nonMouseDPitch);
	next.nonMouseDRoll  = WrapPiSub(actualDRoll + uPrev * prev.nonMouseDRoll);
	next.pitchClampDir  = pitClampDir;
	for (int i = 0; i < 3; ++i) {
		next.localOffCurr[i] = p.localOff[i];
		next.localOffPrev[i] = prev.localOffCurr[i] + uPrev * (prev.localOffPrev[i] - prev.localOffCurr[i]);
	}
	if (fabsf(predDPitch) > 1e-5f) {
		const float cp = cosf(predDPitch), sp = sinf(predDPitch);
		const float nx = next.localOffPrev[0] * cp - next.localOffPrev[2] * sp;
		const float nz = next.localOffPrev[0] * sp + next.localOffPrev[2] * cp;
		next.localOffPrev[0] = nx;
		next.localOffPrev[2] = nz;
	}
	next.scaleYaw           = cal.scaleYaw;
	next.scalePitch         = cal.scalePitch;
	next.fovScale           = p.fovScale;
	next.liveMouseGain      = p.transMouseGain;
	next.liveMouseGainPitch = p.transMouseGainPitch;
	next.baseRawX      = m_tickBaseRawX;
	next.baseRawY      = m_tickBaseRawY;
	next.mode          = p.mode;
	next.valid         = true;

	m_subLast    = next;
	m_subCamUsed = true;
	if (m_tickClickValid && !m_tickClickHasFire) {
		m_tickClickFireYaw = p.yaw;
		m_tickClickFirePit = p.pitch;
		m_tickClickHasFire = true;
	}

	const uint32_t seq = m_subCamSeq.load(std::memory_order_relaxed);
	m_subCamSeq.store(seq + 1u, std::memory_order_release);
	std::atomic_thread_fence(std::memory_order_release);
	m_subCam = next;
	m_subCamSeq.store(seq + 2u, std::memory_order_release);
}

bool Camera1000Hz::ReadSubCamLockFree(SubCamState &out) const
{
	for (int tries = 0; tries < 6; ++tries) {
		const uint32_t s0 = m_subCamSeq.load(std::memory_order_acquire);
		if (s0 & 1u) { YieldProcessor(); continue; }
		out = m_subCam;
		std::atomic_thread_fence(std::memory_order_acquire);
		if (s0 == m_subCamSeq.load(std::memory_order_relaxed))
			return out.valid;
	}
	return false;
}

void Camera1000Hz::FinalizeSubtickHandoff(Snapshot &next, uint64_t frameId, int64_t originQpc, int64_t usePeriod, bool allow, bool inTransition, bool lmbHeld)
{
	if (!m_camMatrixVerified && allow && !next.snapped) {
		float mf[3]{};
		if (SafeReadBytes(reinterpret_cast<const void *>(gta::kTheCamera + kOffCameraMatrix + 0x10u), mf, sizeof(mf))) {
			const float h = sqrtf(mf[0] * mf[0] + mf[1] * mf[1]);
			if (h > 1e-3f) {
				const float my = atan2f(mf[1], mf[0]), mp = atan2f(mf[2], h);
				if (fabsf(WrapPiSub(my - next.currYaw)) < 0.03f && fabsf(mp - next.currPitch) < 0.03f)
					m_camMatrixVerified = true;
			}
		}
	}
	if (m_subCamUsed && !next.snapped && m_subLast.valid && m_subLast.publishQpc > 0 && m_subLast.periodQpc > 0) {
		const float prevSA = (std::clamp)(static_cast<float>(static_cast<double>(originQpc - m_subLast.publishQpc) / static_cast<double>(m_subLast.periodQpc)), 0.0f, 1.12f);
		const float uSub   = (std::clamp)(1.0f - prevSA, -0.12f, 0.85f);
		const int32_t sDx  = next.baseRawX - m_subLast.baseRawX, sDy = next.baseRawY - m_subLast.baseRawY;
		const float sGainY = m_subLast.fovScale * m_subLast.liveMouseGain;
		const float sGainP = m_subLast.fovScale * m_subLast.liveMouseGainPitch;
		const float sPredY = (std::clamp)(static_cast<float>(sDx) * m_subLast.scaleYaw   * sGainY, -1.5f, 1.5f);
		float       sPredP = (std::clamp)(static_cast<float>(sDy) * m_subLast.scalePitch * sGainP, -0.9f, 0.9f);
		if ((m_subLast.pitchClampDir > 0 && sPredP > 0.0f) || (m_subLast.pitchClampDir < 0 && sPredP < 0.0f))
			sPredP = 0.0f;
		const float sActP  = next.currPitch - m_subLast.currPitch;
		const bool  sWall  = !inTransition && !m_prevInTransition && !lmbHeld && (fabsf(next.currPitch) > 0.35f) &&
		                     (fabsf(sPredP) > 0.002f) && (fabsf(sActP) < 0.0015f);
		int32_t curRawX = next.baseRawX, curRawY = next.baseRawY;
		if (RawInputThread::Instance().IsRunning()) RawInputThread::Instance().ReadTotalRaw(curRawX, curRawY);
		const float dGY = (m_subLast.scaleYaw * sGainY) - (next.mouseIgnored ? 0.0f : (next.scaleYaw * next.fovScale * next.liveMouseGain));
		const float dGP = (m_subLast.scalePitch * sGainP) - (next.mouseIgnored ? 0.0f : (next.scalePitch * next.fovScale * next.liveMouseGainPitch));
		const float gSY = (fabsf(dGY) > 1e-7f) ? (std::clamp)(static_cast<float>(curRawX - next.baseRawX) * dGY, -0.5f, 0.5f) : 0.0f;
		const float gSP = (!sWall && next.pitchClampDir == 0 && m_subLast.pitchClampDir == 0 && fabsf(dGP) > 1e-7f)
			? (std::clamp)(static_cast<float>(curRawY - next.baseRawY) * dGP, -0.4f, 0.4f) : 0.0f;
		next.nonMouseDYaw   = WrapPiSub(WrapPiSub(next.currYaw - m_subLast.currYaw) - sPredY - gSY + uSub * m_subLast.nonMouseDYaw);
		next.nonMouseDPitch = ((sWall && m_subLast.pitchClampDir != 0) || next.pitchClampDir != 0) ? 0.0f : (sActP - sPredP - gSP + uSub * m_subLast.nonMouseDPitch);
		next.nonMouseDRoll  = WrapPiSub(WrapPiSub(next.currRoll - m_subLast.currRoll) + uSub * m_subLast.nonMouseDRoll);
		if (sWall) next.pitchClampDir = (sPredP > 0.0f) ? 1 : -1;
	}
	m_subLast = SubCamState{};
	m_subLast.baseFrameId = frameId; m_subLast.publishQpc = originQpc; m_subLast.periodQpc = usePeriod;
	m_subLast.currYaw = next.currYaw; m_subLast.currPitch = next.currPitch; m_subLast.currRoll = next.currRoll;
	m_subLast.nonMouseDYaw = next.nonMouseDYaw; m_subLast.nonMouseDPitch = next.nonMouseDPitch; m_subLast.nonMouseDRoll = next.nonMouseDRoll;
	memcpy(m_subLast.localOffCurr, next.localOffCurr, sizeof(m_subLast.localOffCurr));
	memcpy(m_subLast.localOffPrev, next.localOffPrev, sizeof(m_subLast.localOffPrev));
	m_subLast.scaleYaw = next.scaleYaw; m_subLast.scalePitch = next.scalePitch;
	m_subLast.fovScale = next.fovScale; m_subLast.liveMouseGain = next.liveMouseGain; m_subLast.liveMouseGainPitch = next.liveMouseGainPitch;
	m_subLast.baseRawX = next.baseRawX; m_subLast.baseRawY = next.baseRawY;
	m_subLast.mode = next.mode; m_subLast.pitchClampDir = next.pitchClampDir; m_subLast.valid = allow && !next.snapped;
	m_subCamUsed = false;
}

} // namespace mc::input
