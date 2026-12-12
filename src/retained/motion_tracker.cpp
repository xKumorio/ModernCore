// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "motion_tracker.h"
#include "../input/camera_1000hz.h"
#include "../core/config.h"
#include "../core/debug_session.h"
#include "../core/gta_addrs.h"
#include "../gfx/d3d11_device9.h"

#include <math.h>
#include <string.h>
#include <windows.h>

namespace mc::retained {

namespace {

using FrameGetLtmFn = rw::RwMatrix *(__cdecl *)(rw::RwFrame *);

void Vec3Norm(float v[3])
{
	const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 1e-6f) { const float inv = 1.0f / l; v[0] *= inv; v[1] *= inv; v[2] *= inv; }
}

void BasisToQuatMt(const float c0[3], const float c1[3], const float c2[3], float q[4])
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

void QuatMulConjB(const float a[4], const float b[4], float out[4])
{
	// a * conj(b), where conj(b) = (-bx, -by, -bz, bw)
	const float bx = -b[0], by = -b[1], bz = -b[2], bw = b[3];
	out[0] = a[3] * bx + a[0] * bw + a[1] * bz - a[2] * by;
	out[1] = a[3] * by - a[0] * bz + a[1] * bw + a[2] * bx;
	out[2] = a[3] * bz + a[0] * by - a[1] * bx + a[2] * bw;
	out[3] = a[3] * bw - a[0] * bx - a[1] * by - a[2] * bz;
	if (out[3] < 0.0f) { out[0] = -out[0]; out[1] = -out[1]; out[2] = -out[2]; out[3] = -out[3]; }
	const float n = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
	if (n > 1e-6f) { const float inv = 1.0f / n; out[0] *= inv; out[1] *= inv; out[2] *= inv; out[3] *= inv; }
	else { out[0] = out[1] = out[2] = 0.0f; out[3] = 1.0f; }
}

void QuatMulMt(const float a[4], const float b[4], float out[4])
{
	out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	if (out[3] < 0.0f) { out[0] = -out[0]; out[1] = -out[1]; out[2] = -out[2]; out[3] = -out[3]; }
	const float n = sqrtf(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] + out[3] * out[3]);
	if (n > 1e-6f) { const float inv = 1.0f / n; out[0] *= inv; out[1] *= inv; out[2] *= inv; out[3] *= inv; }
	else { out[0] = out[1] = out[2] = 0.0f; out[3] = 1.0f; }
}

bool ReadFrameLtmSeh(rw::RwFrame *targetFr, uintptr_t &outKey, float outPos[3], float outQuat[4], bool &outFlipped)
{
	__try {
		if (!targetFr || reinterpret_cast<uintptr_t>(targetFr) < 0x10000u) return false;
		outKey = reinterpret_cast<uintptr_t>(targetFr);
		auto fnGetLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm);
		const rw::RwMatrix *ltm = fnGetLtm(targetFr);
		if (!ltm || !isfinite(ltm->pos.x) || !isfinite(ltm->pos.y) || !isfinite(ltm->pos.z))
			return false;

		float c0[3] = { ltm->right.x, ltm->right.y, ltm->right.z };
		float c1[3] = { ltm->up.x,    ltm->up.y,    ltm->up.z };
		float c2[3] = { ltm->at.x,    ltm->at.y,    ltm->at.z };
		Vec3Norm(c0); Vec3Norm(c1); Vec3Norm(c2);
		const float cr[3] = {
			c0[1] * c1[2] - c0[2] * c1[1],
			c0[2] * c1[0] - c0[0] * c1[2],
			c0[0] * c1[1] - c0[1] * c1[0]
		};
		outFlipped = (cr[0] * c2[0] + cr[1] * c2[1] + cr[2] * c2[2]) < 0.0f;
		if (outFlipped) { c0[0] = -c0[0]; c0[1] = -c0[1]; c0[2] = -c0[2]; }
		BasisToQuatMt(c0, c1, c2, outQuat);
		outPos[0] = ltm->pos.x; outPos[1] = ltm->pos.y; outPos[2] = ltm->pos.z;
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

rw::RwFrame *ResolveAtomicFrameSeh(const rw::RpAtomic *atomic, bool useRootFrame)
{
	__try {
		if (!atomic || !atomic->object.object.parent) return nullptr;
		auto *fr = static_cast<rw::RwFrame *>(atomic->object.object.parent);
		if (reinterpret_cast<uintptr_t>(fr) < 0x10000u) return nullptr;
		if (useRootFrame && fr->root && reinterpret_cast<uintptr_t>(fr->root) >= 0x10000u)
			return fr->root;
		return fr;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return nullptr;
	}
}

rw::RwFrame *GetParentFrameSeh(rw::RwFrame *fr)
{
	__try {
		if (!fr || reinterpret_cast<uintptr_t>(fr) < 0x10000u) return nullptr;
		if (fr->root && fr == fr->root) return nullptr;
		auto *p = static_cast<rw::RwFrame *>(fr->object.parent);
		if (!p || p == fr || reinterpret_cast<uintptr_t>(p) < 0x10000u) return nullptr;
		return p;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return nullptr;
	}
}

rw::RwFrame *ResolveEntityRootFrameSeh(const void *entity)
{
	__try {
		if (!entity || reinterpret_cast<uintptr_t>(entity) < 0x10000u) return nullptr;
		const auto *rwObj = *reinterpret_cast<const rw::RwObject *const *>(
			reinterpret_cast<const uint8_t *>(entity) + 0x18u);
		if (!rwObj || reinterpret_cast<uintptr_t>(rwObj) < 0x10000u ||
		    !rwObj->parent || reinterpret_cast<uintptr_t>(rwObj->parent) < 0x10000u)
			return nullptr;
		auto *fr = static_cast<rw::RwFrame *>(rwObj->parent);
		return (fr->root && reinterpret_cast<uintptr_t>(fr->root) >= 0x10000u) ? fr->root : fr;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return nullptr;
	}
}

void ResolveLocalPlayerAimRootsSeh(rw::RwFrame *&outPedRoot, rw::RwFrame *&outWeapRoot)
{
	outPedRoot = nullptr; outWeapRoot = nullptr;
	__try {
		const auto *pPlayer = *reinterpret_cast<const uint8_t *const *>(0x00B6F5F0u);
		if (!pPlayer || reinterpret_cast<uintptr_t>(pPlayer) < 0x10000u) return;
		outPedRoot = ResolveEntityRootFrameSeh(pPlayer);
		const auto *weapObj = *reinterpret_cast<const rw::RwObject *const *>(pPlayer + 0x4F4u);
		if (weapObj && reinterpret_cast<uintptr_t>(weapObj) >= 0x10000u &&
		    weapObj->parent && reinterpret_cast<uintptr_t>(weapObj->parent) >= 0x10000u) {
			auto *wf = static_cast<rw::RwFrame *>(weapObj->parent);
			outWeapRoot = (wf->root && reinterpret_cast<uintptr_t>(wf->root) >= 0x10000u) ? wf->root : wf;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

} // namespace

MotionTracker::MotionTracker()
{
	m_keys.assign(kTableSize, 0u);
	m_table.resize(kTableSize);
	m_deltas.reserve(256);
	m_deltaEntries.reserve(256);
	gfx::GpuMotionDelta ident{};
	ident.backQuat[3] = 1.0f;
	m_deltas.push_back(ident);
	m_deltaEntries.push_back(nullptr);
}

MotionTracker &MotionTracker::Instance()
{
	static MotionTracker s_inst;
	return s_inst;
}

void MotionTracker::ResetAll()
{
	memset(m_keys.data(), 0, m_keys.size() * sizeof(uintptr_t));
	for (auto &e : m_table) e.key = 0;
	m_deltas.resize(1);
	m_deltaEntries.resize(1);
	m_curFrameId   = UINT64_MAX;
	m_frameWheelFb   = 0;
	m_frameSnaps     = 0;
	m_particleDeltas = 0;
	m_dirtyUpload  = false;
	m_hasMoving    = false;
	m_localAiming  = false;
	m_localPlayerRoot = nullptr; m_localWeaponRoot = nullptr;
	m_prevLocalRootFr = UINT64_MAX;
	m_localRootNegDp[0] = m_localRootNegDp[1] = m_localRootNegDp[2] = 0.0f;
}

void MotionTracker::BeginFrameIfNeeded(uint64_t frameId)
{
	if (m_curFrameId == frameId)
		return;
	m_curFrameId   = frameId;
	m_deltas.resize(1);
	m_deltaEntries.resize(1);
	m_frameWheelFb   = 0;
	m_frameSnaps     = 0;
	m_particleDeltas = 0;
	m_dirtyUpload  = false;
	m_hasMoving    = false;
	m_localAiming  = mc::input::Camera1000Hz::Instance().IsSimAimingYawLocked();
	m_localRootNegDp[0] = m_localRootNegDp[1] = m_localRootNegDp[2] = 0.0f;
	if (m_localAiming) {
		ResolveLocalPlayerAimRootsSeh(m_localPlayerRoot, m_localWeaponRoot);
		uintptr_t rk = 0; float rPos[3]{}, rQ[4]{}; bool rFl = false;
		if (m_localPlayerRoot && ReadFrameLtmSeh(m_localPlayerRoot, rk, rPos, rQ, rFl)) {
			if (m_prevLocalRootFr + 1u == frameId) {
				const float rx = m_prevLocalRootPos[0] - rPos[0];
				const float ry = m_prevLocalRootPos[1] - rPos[1];
				const float rz = m_prevLocalRootPos[2] - rPos[2];
				if (rx * rx + ry * ry + rz * rz <= 144.0f) {
					m_localRootNegDp[0] = rx; m_localRootNegDp[1] = ry; m_localRootNegDp[2] = rz;
				}
			}
			m_prevLocalRootPos[0] = rPos[0]; m_prevLocalRootPos[1] = rPos[1]; m_prevLocalRootPos[2] = rPos[2];
			m_prevLocalRootFr = frameId;
		} else {
			m_prevLocalRootFr = UINT64_MAX;
		}
	} else {
		m_localPlayerRoot = nullptr; m_localWeaponRoot = nullptr;
		m_prevLocalRootFr = UINT64_MAX;
	}
	if ((frameId & 0xFFu) == 0u) {
		for (size_t i = 0; i < kTableSize; ++i) {
			if (m_keys[i] != 0u && (frameId > m_table[i].lastFrame + 64u)) {
				m_keys[i] = 0u;
				m_table[i].key = 0u;
			}
		}
	}
}

MotionTracker::Entry *MotionTracker::FindOrAlloc(uintptr_t key)
{
	uint32_t h = static_cast<uint32_t>(key >> 4u);
	h ^= h >> 16u;
	h *= 0x85EBCA6Bu;
	h ^= h >> 13u;
	const size_t idx = static_cast<size_t>(h) & kTableMask;
	size_t oldestIdx = kTableSize;
	uint64_t oldestFrame = UINT64_MAX;
	for (size_t probe = 0; probe < 16u; ++probe) {
		const size_t s = (idx + probe) & kTableMask;
		const uintptr_t k = m_keys[s];
		if (k == key) return &m_table[s];
		if (k == 0u) {
			m_keys[s] = key;
			m_table[s] = Entry{};
			m_table[s].key = key;
			return &m_table[s];
		}
		if (m_table[s].lastFrame < oldestFrame) {
			oldestFrame = m_table[s].lastFrame;
			oldestIdx   = s;
		}
	}
	if (oldestIdx < kTableSize && oldestFrame != m_curFrameId) {
		m_keys[oldestIdx] = key;
		m_table[oldestIdx] = Entry{};
		m_table[oldestIdx].key = key;
		return &m_table[oldestIdx];
	}
	return nullptr;
}

uint32_t MotionTracker::TrackFrame(rw::RwFrame *targetFr, uint64_t frameId, float &outDispPad, int depth,
                                   const rw::RwMatrix *precomputedLtm)
{
	outDispPad = 0.0f;
	if (!targetFr)
		return 0u;

	const uintptr_t key = reinterpret_cast<uintptr_t>(targetFr);
	Entry *e = FindOrAlloc(key);
	if (!e) return 0u;
	if (e->lastFrame == frameId) {
		outDispPad = e->dispPad;
		return e->motionId;
	}

	const rw::RwFrame *frRoot = (targetFr->root && reinterpret_cast<uintptr_t>(targetFr->root) >= 0x10000u)
		? targetFr->root : targetFr;
	const bool isLocalAim = m_localAiming && ((m_localPlayerRoot && frRoot == m_localPlayerRoot) ||
	                                          (m_localWeaponRoot && frRoot == m_localWeaponRoot));

	float m12[12]{};
	if (precomputedLtm) {
		m12[0] = precomputedLtm->right.x; m12[1] = precomputedLtm->right.y; m12[2]  = precomputedLtm->right.z;
		m12[3] = precomputedLtm->up.x;    m12[4] = precomputedLtm->up.y;    m12[5]  = precomputedLtm->up.z;
		m12[6] = precomputedLtm->at.x;    m12[7] = precomputedLtm->at.y;    m12[8]  = precomputedLtm->at.z;
		m12[9] = precomputedLtm->pos.x;   m12[10]= precomputedLtm->pos.y;   m12[11] = precomputedLtm->pos.z;
		// Fast stationary skip: exact 48-byte LTM match avoids 6x sqrtf, 8x div, quat extraction & SEH!
		if (!isLocalAim && e->hasMat && memcmp(e->prevMat, m12, sizeof(m12)) == 0) {
			if (e->lastFrame == frameId) { outDispPad = e->dispPad; return e->motionId; }
			if (e->lastFrame + 1u == frameId) { e->lastFrame = frameId; e->motionId = 0u; e->dispPad = 0.0f; e->hasPrevDelta = false; return 0u; }
		}
	}

	uintptr_t sehKey = key;
	float currPos[3]{}, currQuat[4]{};
	bool flipped = false;
	if (precomputedLtm) {
		float c0[3] = { m12[0], m12[1], m12[2] };
		float c1[3] = { m12[3], m12[4], m12[5] };
		float c2[3] = { m12[6], m12[7], m12[8] };
		Vec3Norm(c0); Vec3Norm(c1); Vec3Norm(c2);
		const float det = c0[0] * (c1[1] * c2[2] - c1[2] * c2[1])
		                - c0[1] * (c1[0] * c2[2] - c1[2] * c2[0])
		                + c0[2] * (c1[0] * c2[1] - c1[1] * c2[0]);
		flipped = (det < 0.0f);
		if (flipped) { c0[0] = -c0[0]; c0[1] = -c0[1]; c0[2] = -c0[2]; }
		BasisToQuatMt(c0, c1, c2, currQuat);
		currPos[0] = m12[9]; currPos[1] = m12[10]; currPos[2] = m12[11];
	} else if (!ReadFrameLtmSeh(targetFr, sehKey, currPos, currQuat, flipped)) {
		return 0u;
	}

	if (e->lastFrame == frameId) {
		const float sdx = currPos[0] - e->pos[0];
		const float sdy = currPos[1] - e->pos[1];
		const float sdz = currPos[2] - e->pos[2];
		if (sdx * sdx + sdy * sdy + sdz * sdz <= 1e-4f) {
			outDispPad = e->dispPad;
			return e->motionId;
		}
		// Same RwFrame reused at a second position in the same frame (e.g. WEAPONINFO_TWIN_PISTOL left hand).
		e = FindOrAlloc(key ^ 0x9E3779B9u);
		if (!e) return 0u;
		if (e->lastFrame == frameId) {
			const float s2x = currPos[0] - e->pos[0];
			const float s2y = currPos[1] - e->pos[1];
			const float s2z = currPos[2] - e->pos[2];
			if (s2x * s2x + s2y * s2y + s2z * s2z <= 1e-4f) {
				outDispPad = e->dispPad;
				return e->motionId;
			}
			// 3+ distinct positions sharing one RwFrame in the same frame (e.g. shared SA-MP CObject template) -> never borrow bogus delta!
			return 0u;
		}
	}

	uint32_t mid = 0u;
	float dispPad = 0.0f;
	if (e->lastFrame + 1u == frameId && e->flipped == flipped) {
		const float ndx = isLocalAim ? m_localRootNegDp[0] : (e->pos[0] - currPos[0]);
		const float ndy = isLocalAim ? m_localRootNegDp[1] : (e->pos[1] - currPos[1]);
		const float ndz = isLocalAim ? m_localRootNegDp[2] : (e->pos[2] - currPos[2]);
		const float d2  = ndx * ndx + ndy * ndy + ndz * ndz;

		float backQ[4];
		if (isLocalAim) {
			backQ[0] = 0.0f; backQ[1] = 0.0f; backQ[2] = 0.0f; backQ[3] = 1.0f;
		} else {
			QuatMulConjB(e->quat, currQuat, backQ);
		}

		// Fast-spinning child frame (wheels/rotors > 60 deg/tick at 20-30 Hz; bike lean/forks/doors stay < 30 deg/tick):
		// walk up to parent frame (e.g. BIKE_WHEEL_F -> leaning BIKE_FORKS, BIKE_WHEEL_R -> leaning BIKE_SWINGARM,
		// car wheel -> chassis) instead of dropping to motionId = 0 or upright non-leaning root!
		rw::RwFrame *parentFr = (!isLocalAim && depth < 4) ? GetParentFrameSeh(targetFr) : nullptr;
		if (parentFr && d2 <= 144.0f && backQ[3] < 0.866f) {
			++m_frameWheelFb;
			e->pos[0] = currPos[0]; e->pos[1] = currPos[1]; e->pos[2] = currPos[2];
			memcpy(e->quat, currQuat, sizeof(currQuat));
			e->flipped      = flipped;
			e->lastFrame    = frameId;
			e->hasPrevDelta = false;
			const uint32_t parentMid = TrackFrame(parentFr, frameId, dispPad, depth + 1);
			e->motionId  = parentMid;
			e->dispPad   = dispPad;
			outDispPad   = dispPad;
			return parentMid;
		}

		// Teleport / extreme spin guard (> 12 m/tick = 240 m/s @ 20 Hz or > 150 deg/tick -> snap cleanly)
		// Stationary skip (< 1 mm and < 0.06 deg -> motionId = 0, prevents static CObject tiebreaker flicker)
		if (d2 > 144.0f || backQ[3] < 0.258f) {
			++m_frameSnaps;
			e->hasPrevDelta = false;
		} else if (isLocalAim || d2 > 1e-6f || backQ[3] < 0.9999995f) {
			if (m_deltas.size() < gfx::RetainedGpuRenderer::kMaxMotionEntities) {
				mid = static_cast<uint32_t>(m_deltas.size());
				dispPad = sqrtf(d2);
				gfx::GpuMotionDelta gd{};
				gd.pivot[0]       = currPos[0];
				gd.pivot[1]       = currPos[1];
				gd.pivot[2]       = currPos[2];
				gd.pivot[3]       = dispPad;
				gd.negDeltaPos[0] = (d2 > 1e-6f) ? ndx : 0.0f;
				gd.negDeltaPos[1] = (d2 > 1e-6f) ? ndy : 0.0f;
				gd.negDeltaPos[2] = (d2 > 1e-6f) ? ndz : 0.0f;
				gd.negDeltaPos[3] = isLocalAim ? 1.0f : 0.0f;
				gd.backQuat[0]    = backQ[0];
				gd.backQuat[1]    = backQ[1];
				gd.backQuat[2]    = backQ[2];
				gd.backQuat[3]    = backQ[3];
				m_deltas.push_back(gd);
				m_deltaEntries.push_back(e);
				m_dirtyUpload = true;
				m_hasMoving   = true;
			}
		} else {
			e->hasPrevDelta = false;
		}
	} else if (isLocalAim && m_deltas.size() < gfx::RetainedGpuRenderer::kMaxMotionEntities) {
		mid = static_cast<uint32_t>(m_deltas.size());
		const float rd2 = m_localRootNegDp[0] * m_localRootNegDp[0] + m_localRootNegDp[1] * m_localRootNegDp[1] + m_localRootNegDp[2] * m_localRootNegDp[2];
		dispPad = sqrtf(rd2);
		gfx::GpuMotionDelta gd{};
		gd.pivot[0] = currPos[0]; gd.pivot[1] = currPos[1]; gd.pivot[2] = currPos[2]; gd.pivot[3] = dispPad;
		gd.negDeltaPos[0] = m_localRootNegDp[0]; gd.negDeltaPos[1] = m_localRootNegDp[1]; gd.negDeltaPos[2] = m_localRootNegDp[2];
		gd.negDeltaPos[3] = 1.0f;
		gd.backQuat[3]    = 1.0f;
		m_deltas.push_back(gd);
		m_deltaEntries.push_back(e);
		m_dirtyUpload = true;
		m_hasMoving   = true;
	}

	e->pos[0] = currPos[0]; e->pos[1] = currPos[1]; e->pos[2] = currPos[2];
	memcpy(e->quat, currQuat, sizeof(currQuat));
	if (precomputedLtm) { memcpy(e->prevMat, m12, sizeof(m12)); e->hasMat = true; }
	else                { e->hasMat = false; }
	e->flipped   = flipped;
	e->lastFrame = frameId;
	e->motionId  = mid;
	e->dispPad   = dispPad;
	outDispPad   = dispPad;
	return mid;
}

uint32_t MotionTracker::TrackAtomic(const rw::RpAtomic *atomic, uint64_t frameId, float &outDispPad,
                                    bool useRootFrame, const rw::RwMatrix *precomputedLtm)
{
	outDispPad = 0.0f;
	if (!IsSubTickInterpActive() || !atomic)
		return 0u;

	BeginFrameIfNeeded(frameId);
	if (precomputedLtm && !useRootFrame && atomic->object.object.parent) {
		auto *fr = static_cast<rw::RwFrame *>(atomic->object.object.parent);
		if (reinterpret_cast<uintptr_t>(fr) >= 0x10000u)
			return TrackFrame(fr, frameId, outDispPad, 0, precomputedLtm);
	}
	rw::RwFrame *targetFr = ResolveAtomicFrameSeh(atomic, useRootFrame);
	return targetFr ? TrackFrame(targetFr, frameId, outDispPad, 0, nullptr) : 0u;
}

uint32_t MotionTracker::TrackEntity(const void *entity, uint64_t frameId)
{
	if (!IsSubTickInterpActive() || !entity)
		return 0u;

	BeginFrameIfNeeded(frameId);

	// Fast O(1) same-frame hit before calling RwFrameGetLtm + 3x Vec3Norm + BasisToQuatMt.
	rw::RwFrame *rootFr = ResolveEntityRootFrameSeh(entity);
	if (!rootFr) return 0u;
	const uintptr_t fastKey = reinterpret_cast<uintptr_t>(rootFr);
	Entry *fastE = FindOrAlloc(fastKey);
	if (!fastE) return 0u;
	if (fastE->lastFrame == frameId)
		return fastE->motionId;

	uintptr_t key = 0;
	float currPos[3]{}, currQuat[4]{};
	bool flipped = false;
	if (!ReadFrameLtmSeh(rootFr, key, currPos, currQuat, flipped))
		return 0u;

	Entry *e = fastE;

	uint32_t mid = 0u;
	float dispPad = 0.0f;
	if (e->lastFrame + 1u == frameId && e->flipped == flipped) {
		const float ndx = e->pos[0] - currPos[0];
		const float ndy = e->pos[1] - currPos[1];
		const float ndz = e->pos[2] - currPos[2];
		const float d2  = ndx * ndx + ndy * ndy + ndz * ndz;

		float backQ[4];
		QuatMulConjB(e->quat, currQuat, backQ);
		if (d2 > 144.0f || backQ[3] < 0.258f) {
			++m_frameSnaps;
			e->hasPrevDelta = false;
		} else if (d2 > 1e-8f || backQ[3] < 0.9999995f) {
			if (m_deltas.size() < gfx::RetainedGpuRenderer::kMaxMotionEntities) {
				mid = static_cast<uint32_t>(m_deltas.size());
				dispPad = sqrtf(d2);
				gfx::GpuMotionDelta gd{};
				gd.pivot[0]       = currPos[0];
				gd.pivot[1]       = currPos[1];
				gd.pivot[2]       = currPos[2];
				gd.pivot[3]       = dispPad;
				gd.negDeltaPos[0] = ndx;
				gd.negDeltaPos[1] = ndy;
				gd.negDeltaPos[2] = ndz;
				gd.backQuat[0]    = backQ[0];
				gd.backQuat[1]    = backQ[1];
				gd.backQuat[2]    = backQ[2];
				gd.backQuat[3]    = backQ[3];
				m_deltas.push_back(gd);
				m_deltaEntries.push_back(e);
				m_dirtyUpload = true;
				m_hasMoving   = true;
			}
		} else {
			e->hasPrevDelta = false;
		}
	}

	e->pos[0] = currPos[0]; e->pos[1] = currPos[1]; e->pos[2] = currPos[2];
	memcpy(e->quat, currQuat, sizeof(currQuat));
	e->flipped   = flipped;
	e->lastFrame = frameId;
	e->motionId  = mid;
	e->dispPad   = dispPad;
	return mid;
}

uint32_t MotionTracker::AddTranslationMotion(uint64_t frameId, const float currPos[3], const float negDelta[3])
{
	BeginFrameIfNeeded(frameId);
	if (m_particleDeltas >= 768u || m_deltas.size() >= gfx::RetainedGpuRenderer::kMaxMotionEntities)
		return 0u;
	const uint32_t mid = static_cast<uint32_t>(m_deltas.size());
	gfx::GpuMotionDelta gd{};
	gd.pivot[0]       = currPos[0];
	gd.pivot[1]       = currPos[1];
	gd.pivot[2]       = currPos[2];
	gd.pivot[3]       = sqrtf(negDelta[0] * negDelta[0] + negDelta[1] * negDelta[1] + negDelta[2] * negDelta[2]);
	gd.negDeltaPos[0] = negDelta[0];
	gd.negDeltaPos[1] = negDelta[1];
	gd.negDeltaPos[2] = negDelta[2];
	gd.backQuat[3]    = 1.0f;
	m_deltas.push_back(gd);
	m_deltaEntries.push_back(nullptr);
	++m_particleDeltas;
	m_dirtyUpload = true;
	m_hasMoving   = true;
	return mid;
}

uint32_t MotionTracker::FindNearestMovingMotionId(float wx, float wy, float wz, float maxDistSq) const
{
	if (!m_hasMoving || m_deltas.size() <= 1u)
		return 0u;
	uint32_t bestId = 0u;
	float bestD2 = maxDistSq;
	const uint32_t n = static_cast<uint32_t>(m_deltas.size());
	for (uint32_t i = 1u; i < n; ++i) {
		if (i >= m_deltaEntries.size() || !m_deltaEntries[i]) continue;
		const auto &gd = m_deltas[i];
		const float dx = gd.pivot[0] - wx;
		const float dy = gd.pivot[1] - wy;
		const float dz = gd.pivot[2] - wz;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < bestD2) {
			bestD2 = d2;
			bestId = i;
		}
	}
	return bestId;
}

uint32_t MotionTracker::FindNearestMovingMotionIdByVelocity(float wx, float wy, float wz,
                                                            float corDx, float corDy, float corDz, float maxDistSq) const
{
	if (!m_hasMoving || m_deltas.size() <= 1u)
		return 0u;
	uint32_t bestId = 0u;
	float bestD2 = maxDistSq;
	const uint32_t n = static_cast<uint32_t>(m_deltas.size());
	for (uint32_t i = 1u; i < n; ++i) {
		if (i >= m_deltaEntries.size() || !m_deltaEntries[i]) continue;
		const auto &gd = m_deltas[i];
		const float dx = gd.pivot[0] - wx;
		const float dy = gd.pivot[1] - wy;
		const float dz = gd.pivot[2] - wz;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 >= bestD2) continue;
		const float vx = -gd.negDeltaPos[0];
		const float vy = -gd.negDeltaPos[1];
		const float vz = -gd.negDeltaPos[2];
		const float dot = corDx * vx + corDy * vy + corDz * vz;
		if (dot <= 0.0f) continue;
		const float ddx = corDx - vx;
		const float ddy = corDy - vy;
		const float ddz = corDz - vz;
		if (ddx * ddx + ddy * ddy + ddz * ddz >= 0.36f) continue; // |corDelta - vehDelta| < 0.6 m
		bestD2 = d2;
		bestId = i;
	}
	return bestId;
}

bool MotionTracker::GetDeltaNegPos(uint32_t motionId, float outNegDelta[3]) const
{
	if (!outNegDelta || motionId == 0u || motionId >= m_deltas.size())
		return false;
	const auto &gd = m_deltas[motionId];
	outNegDelta[0] = gd.negDeltaPos[0];
	outNegDelta[1] = gd.negDeltaPos[1];
	outNegDelta[2] = gd.negDeltaPos[2];
	return true;
}

void MotionTracker::FlushToDevice(mc::gfx::ProxyD3D11Device9 *dev)
{
	if (!dev || !m_dirtyUpload || m_deltas.size() <= 1u)
		return;
	dev->SubmitRetainedMotionDeltas(m_deltas.data(), static_cast<uint32_t>(m_deltas.size()));
	m_dirtyUpload = false;
}

void MotionTracker::PatchHandoffUPrev(mc::gfx::ProxyD3D11Device9 *dev, float uPrev)
{
	const uint32_t cnt = static_cast<uint32_t>(m_deltas.size());
	float maxCarryCm = 0.0f, maxCarryDeg = 0.0f;
	const bool applyCarry = (fabsf(uPrev) > 1e-4f);
	bool anyPatched = false;
	for (uint32_t i = 1u; i < cnt; ++i) {
		Entry *e = (i < m_deltaEntries.size()) ? m_deltaEntries[i] : nullptr;
		auto &gd = m_deltas[i];
		if (e && e->hasPrevDelta && applyCarry) {
			const float cx = uPrev * e->prevNegDelta[0];
			const float cy = uPrev * e->prevNegDelta[1];
			const float cz = uPrev * e->prevNegDelta[2];
			gd.negDeltaPos[0] += cx;
			gd.negDeltaPos[1] += cy;
			gd.negDeltaPos[2] += cz;
			gd.pivot[3] = sqrtf(gd.negDeltaPos[0] * gd.negDeltaPos[0] +
			                    gd.negDeltaPos[1] * gd.negDeltaPos[1] +
			                    gd.negDeltaPos[2] * gd.negDeltaPos[2]);
			const float cCm = sqrtf(cx * cx + cy * cy + cz * cz) * 100.0f;
			if (cCm > maxCarryCm) maxCarryCm = cCm;

			float qc[4] = {
				e->prevBackQuat[0] * uPrev,
				e->prevBackQuat[1] * uPrev,
				e->prevBackQuat[2] * uPrev,
				(1.0f - uPrev) + e->prevBackQuat[3] * uPrev
			};
			const float qn = sqrtf(qc[0] * qc[0] + qc[1] * qc[1] + qc[2] * qc[2] + qc[3] * qc[3]);
			if (qn > 1e-6f) { const float inv = 1.0f / qn; qc[0] *= inv; qc[1] *= inv; qc[2] *= inv; qc[3] *= inv; }
			else            { qc[0] = qc[1] = qc[2] = 0.0f; qc[3] = 1.0f; }
			const float cDeg = 2.0f * acosf((qc[3] < -1.0f) ? -1.0f : ((qc[3] > 1.0f) ? 1.0f : qc[3])) * 57.2957795f;
			if (cDeg > maxCarryDeg) maxCarryDeg = cDeg;

			float rawQ[4];
			memcpy(rawQ, gd.backQuat, sizeof(rawQ));
			QuatMulMt(qc, rawQ, gd.backQuat);
			anyPatched = true;
		}
		if (e) {
			e->prevNegDelta[0] = gd.negDeltaPos[0];
			e->prevNegDelta[1] = gd.negDeltaPos[1];
			e->prevNegDelta[2] = gd.negDeltaPos[2];
			memcpy(e->prevBackQuat, gd.backQuat, sizeof(e->prevBackQuat));
			e->hasPrevDelta = true;
		}
	}
	if (dev && anyPatched && cnt > 1u)
		dev->PatchSubmittedMotionDeltas(m_deltas.data(), cnt);
	if (IsDebugSessionActive())
		DebugSessionRecordMotionFrame((cnt > 1u) ? (cnt - 1u) : 0u, m_frameWheelFb, m_frameSnaps, uPrev, maxCarryCm, maxCarryDeg);
}

} // namespace mc::retained
