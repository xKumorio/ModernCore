// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "world2d_anchors.h"
#include "world2d_anchor_filter.h"
#include "leaf_capture.h"
#include "local_live_pose.h"
#include "../core/gta_addrs.h"
#include "motion_tracker.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/rw_types.h"
#include "../gfx/d3d11_device9.h"

#include <intrin.h>
#include <math.h>
#include <string.h>

namespace mc::retained {

namespace {

constexpr uintptr_t kCalcScreenCoorsAddr = 0x0070CE30u;

using CalcScreenCoorsFn = bool(__cdecl *)(const rw::RwV3d *in, rw::RwV3d *out, float *w, float *h,
                                          bool checkMaxVis, bool checkMinVis);

CalcScreenCoorsFn g_origCalcScreenCoors = nullptr;
bool              g_hookPatched         = false;
bool              g_collectorActive     = false;

bool __cdecl hkCalcScreenCoors(const rw::RwV3d *in, rw::RwV3d *out, float *w, float *h,
                               bool checkMaxVis, bool checkMinVis)
{
	const bool ret = g_origCalcScreenCoors(in, out, w, h, checkMaxVis, checkMinVis);
	if (g_collectorActive && IsSubTickInterpActive() && ret && in && out &&
	    isfinite(in->x) && isfinite(in->y) && isfinite(in->z) &&
	    isfinite(out->x) && isfinite(out->y) && isfinite(out->z) && out->z > 0.01f) {
		const uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
		if (retAddr == gta::kMoonProjectionReturn && capture::g_dev)
			capture::g_dev->MarkMoonProjection(out->x, out->y);
		// Skip vanilla gta_sa.exe internal callers (clouds, coronas, radar, birds, markers):
		// only external modules (samp.dll, aggmain.asi, arizona.asi, MoonLoader, SAMPFUNCS) draw 2D world-projected UI.
		const bool isGtaExe = (retAddr >= 0x00401000u && retAddr < 0x00856000u);
		if (!isGtaExe) {
			World2DAnchorCollector::Instance().RecordCalcScreenAnchor(
				in->x, in->y, in->z, out->x, out->y, out->z, retAddr);
		}
	}
	return ret;
}

bool ProjectWorldToScreen(const float w[3], const D3DMATRIX &view, const D3DMATRIX &proj,
                          float vpW, float vpH, float &outSx, float &outSy, float &outDepthZ)
{
	const float vx = w[0] * view._11 + w[1] * view._21 + w[2] * view._31 + view._41;
	const float vy = w[0] * view._12 + w[1] * view._22 + w[2] * view._32 + view._42;
	const float vz = w[0] * view._13 + w[1] * view._23 + w[2] * view._33 + view._43;
	const float cx = vx * proj._11 + vy * proj._21 + vz * proj._31 + proj._41;
	const float cy = vx * proj._12 + vy * proj._22 + vz * proj._32 + proj._42;
	const float cw = vx * proj._14 + vy * proj._24 + vz * proj._34 + proj._44;
	if (!(cw > 0.05f) || !isfinite(cw))
		return false;
	const float invW = 1.0f / cw;
	const float ndcX = cx * invW;
	const float ndcY = cy * invW;
	if (!isfinite(ndcX) || !isfinite(ndcY))
		return false;
	if (ndcX < -1.5f || ndcX > 1.5f || ndcY < -1.5f || ndcY > 1.5f)
		return false;
	outSx     = (ndcX * 0.5f + 0.5f) * vpW;
	outSy     = (0.5f - ndcY * 0.5f) * vpH;
	outDepthZ = cw;
	return true;
}

inline uint32_t Hash2DCell(int gx, int gy)
{
	return ((static_cast<uint32_t>(gx) * 73856093u) ^ (static_cast<uint32_t>(gy) * 19349663u)) & 1023u;
}

inline uint32_t Hash3DCell(int gx, int gy, int gz)
{
	return ((static_cast<uint32_t>(gx) * 73856093u) ^ (static_cast<uint32_t>(gy) * 19349663u) ^
	        (static_cast<uint32_t>(gz) * 83492791u)) & 1023u;
}

} // namespace

void World2DAnchorCollector::SpatialGrid::Reset()
{
	if (++curGen == 0u) {
		memset(gen, 0, sizeof(gen));
		curGen = 1u;
	}
}

void World2DAnchorCollector::SpatialGrid::Insert2D(uint16_t idx1, float sx, float sy)
{
	if (idx1 == 0u || idx1 > mc::gfx::kMaxWorld2DAnchors) return;
	const uint32_t b = Hash2DCell(static_cast<int>(floorf(sx * 0.25f)), static_cast<int>(floorf(sy * 0.25f)));
	next[idx1] = (gen[b] == curGen) ? head[b] : 0u;
	head[b]    = idx1;
	gen[b]     = curGen;
}

void World2DAnchorCollector::WorldGrid::Insert3D(uint16_t idx1, float wx, float wy, float wz)
{
	if (idx1 == 0u || idx1 > mc::gfx::kMaxWorld2DAnchors) return;
	const uint32_t b = Hash3DCell(static_cast<int>(floorf(wx)),
	                              static_cast<int>(floorf(wy)),
	                              static_cast<int>(floorf(wz)));
	next[idx1] = head[b];
	head[b]    = idx1;
}

uint16_t World2DAnchorCollector::FindNearScreenGrid(const SpatialGrid &g, const std::vector<RawCalcAnchor> &list,
                                                    float sx, float sy) const
{
	constexpr float kMinDistSq = 16.0f; // 4px * 4px
	const int gx = static_cast<int>(floorf(sx * 0.25f));
	const int gy = static_cast<int>(floorf(sy * 0.25f));
	for (int dy = -1; dy <= 1; ++dy) {
		for (int dx = -1; dx <= 1; ++dx) {
			const uint32_t b = Hash2DCell(gx + dx, gy + dy);
			if (g.gen[b] != g.curGen) continue;
			for (uint16_t k = g.head[b]; k != 0u; k = g.next[k]) {
				const auto &a = list[k - 1u];
				const float ox = a.screenPos[0] - sx, oy = a.screenPos[1] - sy;
				if (ox * ox + oy * oy < kMinDistSq) return k;
			}
		}
	}
	return 0u;
}

bool World2DAnchorCollector::IsNearOutScreenGrid(float sx, float sy) const
{
	constexpr float kMinDistSq = 16.0f; // 4px * 4px
	const int gx = static_cast<int>(floorf(sx * 0.25f));
	const int gy = static_cast<int>(floorf(sy * 0.25f));
	for (int dy = -1; dy <= 1; ++dy) {
		for (int dx = -1; dx <= 1; ++dx) {
			const uint32_t b = Hash2DCell(gx + dx, gy + dy);
			if (m_outScreenGrid.gen[b] != m_outScreenGrid.curGen) continue;
			for (uint16_t k = m_outScreenGrid.head[b]; k != 0u; k = m_outScreenGrid.next[k]) {
				const auto &a = m_outAnchors[k - 1u];
				const float ox = a.screenPos[0] - sx, oy = a.screenPos[1] - sy;
				if (ox * ox + oy * oy < kMinDistSq) return true;
			}
		}
	}
	return false;
}

World2DAnchorCollector &World2DAnchorCollector::Instance()
{
	static World2DAnchorCollector s_inst;
	return s_inst;
}

World2DAnchorCollector::World2DAnchorCollector()
{
	m_calcAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
	m_pedAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
	m_vehAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
	m_prevCalcAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
	m_nextPrevCalcAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
	m_outAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
}

bool World2DAnchorCollector::Install()
{
	if (m_installed)
		return true;

	if (!g_hookPatched && IsGta10US()) {
		static constexpr uint8_t kExpectCalcScreen[8] = {
			0x83, 0xEC, 0x14, 0xA1, 0xA0, 0xEF, 0xC3, 0x00
		};
		g_hookPatched = PatchTrampoline(kCalcScreenCoorsAddr, 8u, kExpectCalcScreen,
		                                reinterpret_cast<void *>(&hkCalcScreenCoors),
		                                reinterpret_cast<void **>(&g_origCalcScreenCoors));
	}

	m_installed       = true;
	g_collectorActive = true;
	LogInfo("World2DAnchors: installed (CalcScreenCoors=%d)", g_hookPatched ? 1 : 0);
	return g_hookPatched;
}

void World2DAnchorCollector::Shutdown()
{
	g_collectorActive = false;
	m_installed       = false;
	ResetFrame();
}

void World2DAnchorCollector::ResetFrame()
{
	ClearCapturedAnchors();
	m_prevCalcAnchors.clear();
	m_nextPrevCalcAnchors.clear();
	m_callerFilter.Reset();
}

void World2DAnchorCollector::PurgeCalcCaller(uintptr_t callerRet)
{
	if (callerRet == 0u || m_calcAnchors.empty())
		return;
	size_t dst = 0u;
	for (size_t i = 0u; i < m_calcAnchors.size(); ++i) {
		if (m_calcAnchors[i].callerRet != callerRet)
			m_calcAnchors[dst++] = m_calcAnchors[i];
	}
	if (dst == m_calcAnchors.size())
		return;
	m_calcAnchors.resize(dst);
	m_calcScreenGrid.Reset();
	for (size_t i = 0u; i < m_calcAnchors.size(); ++i)
		m_calcScreenGrid.Insert2D(static_cast<uint16_t>(i + 1u), m_calcAnchors[i].screenPos[0], m_calcAnchors[i].screenPos[1]);
}

void World2DAnchorCollector::ClearCapturedAnchors()
{
	m_calcAnchors.clear();
	m_pedAnchors.clear();
	// Vehicle grid indices are valid only for the lifetime of this frame's vector contents.
	m_vehAnchors.clear();
	m_outAnchors.clear();
	m_calcScreenGrid.Reset();
	if (++m_vehGridGen == 0u) {
		memset(m_vehGrid, 0, sizeof(m_vehGrid));
		m_vehGridGen = 1u;
	}
}

void World2DAnchorCollector::RecordCalcScreenAnchor(float wx, float wy, float wz,
                                                    float sx, float sy, float depthZ,
                                                    uintptr_t callerRet)
{
	if (!m_installed || !IsSubTickInterpActive())
		return;
	if (m_callerFilter.Observe(callerRet, depthZ)) {
		if (m_callerFilter.JustSuppressed())
			PurgeCalcCaller(callerRet);
		return;
	}
	// Drop wildly offscreen projections (e.g. near-plane explosions scr=(65924, 1631)) before consuming anchor slots.
	const float maxW = (m_lastVpW > 0u) ? static_cast<float>(m_lastVpW) : 4096.0f;
	const float maxH = (m_lastVpH > 0u) ? static_cast<float>(m_lastVpH) : 4096.0f;
	if (!IsCalcScreenAnchorInBounds(sx, sy, maxW, maxH))
		return;
	if (const uint16_t nearIdx1 = FindNearScreenGrid(m_calcScreenGrid, m_calcAnchors, sx, sy)) {
		auto &existing = m_calcAnchors[nearIdx1 - 1u];
		// Depth-aware dedup: when two peds overlap in screen space within 4px, keep the closer (front) ped.
		if (depthZ < existing.depthZ - 0.05f) {
			existing.worldPos[0]  = wx; existing.worldPos[1]  = wy; existing.worldPos[2]  = wz;
			existing.screenPos[0] = sx; existing.screenPos[1] = sy; existing.depthZ       = depthZ;
			existing.callerRet    = callerRet;
		}
		return;
	}
	if (!ShouldAcceptCalcScreenAnchor(sx, sy, depthZ, maxW, maxH, m_calcAnchors.size(), mc::gfx::kMaxWorld2DAnchors))
		return;
	RawCalcAnchor r{};
	r.worldPos[0]  = wx;
	r.worldPos[1]  = wy;
	r.worldPos[2]  = wz;
	r.screenPos[0] = sx;
	r.screenPos[1] = sy;
	r.depthZ       = depthZ;
	r.kind         = mc::gfx::kW2DKindCalcScreen;
	r.motionId     = 0u;
	r.callerRet    = callerRet;
	m_calcAnchors.push_back(r);
	m_calcScreenGrid.Insert2D(static_cast<uint16_t>(m_calcAnchors.size()), sx, sy);
}

void World2DAnchorCollector::RecordPedAnchor(const float worldPos[3], float headOffsetZ, uint32_t motionId)
{
	if (!m_installed || !IsSubTickInterpActive() || !worldPos || m_pedAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
		return;
	if (!isfinite(worldPos[0]) || !isfinite(worldPos[1]) || !isfinite(worldPos[2]) || !isfinite(headOffsetZ))
		return;
	RawEntityAnchor e{};
	e.worldPos[0] = worldPos[0];
	e.worldPos[1] = worldPos[1];
	e.worldPos[2] = worldPos[2] + headOffsetZ;
	e.motionId    = motionId;
	m_pedAnchors.push_back(e);
}

void World2DAnchorCollector::RecordVehicleAnchor(const float worldPos[3], float topOffsetZ, uint32_t motionId)
{
	if (!m_installed || !IsSubTickInterpActive() || !worldPos)
		return;
	if (m_vehAnchors.size() >= mc::gfx::kMaxWorld2DAnchors && motionId == 0u)
		return;
	const float wx = worldPos[0];
	const float wy = worldPos[1];
	const float wz = worldPos[2] + topOffsetZ;
	if (!isfinite(wx) || !isfinite(wy) || !isfinite(wz))
		return;
	const int32_t cx = static_cast<int32_t>(floorf(wx));
	const int32_t cy = static_cast<int32_t>(floorf(wy));
	const int32_t cz = static_cast<int32_t>(floorf(wz));
	uint32_t slot = (static_cast<uint32_t>(cx) * 73856093u ^
	                 static_cast<uint32_t>(cy) * 19349663u ^
	                 static_cast<uint32_t>(cz) * 83492791u) & kVehGridMask;
	for (uint32_t p = 0; p < 4u; ++p) {
		VehGridSlot &g = m_vehGrid[(slot + p) & kVehGridMask];
		if (g.gen != m_vehGridGen) {
			if (m_vehAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
				return;
			g.cx  = cx;
			g.cy  = cy;
			g.cz  = cz;
			g.idx = static_cast<uint16_t>(m_vehAnchors.size());
			g.gen = m_vehGridGen;
			RawEntityAnchor e{};
			e.worldPos[0] = wx;
			e.worldPos[1] = wy;
			e.worldPos[2] = wz;
			e.motionId    = motionId;
			m_vehAnchors.push_back(e);
			return;
		}
		if (g.cx == cx && g.cy == cy && g.cz == cz) {
			auto &existing = m_vehAnchors[g.idx];
			if (existing.motionId == 0u && motionId != 0u)
				existing.motionId = motionId;
			return;
		}
	}
	if (m_vehAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
		return;
	RawEntityAnchor e{};
	e.worldPos[0] = wx;
	e.worldPos[1] = wy;
	e.worldPos[2] = wz;
	e.motionId    = motionId;
	m_vehAnchors.push_back(e);
}

bool World2DAnchorCollector::FindPrevCalcAnchor(float wx, float wy, float wz,
                                                float outPrevWorld[3], float outPrevScreen[2],
                                                float outPrevNegDelta[3], bool &outHasPrevDelta, float &outDistSq) const
{
	outHasPrevDelta = false;
	if (m_prevCalcAnchors.empty()) return false;
	const WorldGrid &g = m_prevWorldGrid[m_prevGridIdx];
	const int gx = static_cast<int>(floorf(wx));
	const int gy = static_cast<int>(floorf(wy));
	const int gz = static_cast<int>(floorf(wz));
	// The masked XOR hash allows each X contribution to be reused without changing bucket order.
	const uint32_t xBuckets[] = {
		Hash3DCell(gx - 4, 0, 0), Hash3DCell(gx - 3, 0, 0), Hash3DCell(gx - 2, 0, 0), Hash3DCell(gx - 1, 0, 0),
		Hash3DCell(gx, 0, 0),     Hash3DCell(gx + 1, 0, 0), Hash3DCell(gx + 2, 0, 0), Hash3DCell(gx + 3, 0, 0),
		Hash3DCell(gx + 4, 0, 0)
	};
	float bestD2 = 4.0f * 4.0f; // up to 4.0m/tick (covers 150 mph even down to 16.7Hz ticks)
	const PrevCalcEntry *best = nullptr;
	for (int dz = -4; dz <= 4; ++dz) {
		for (int dy = -4; dy <= 4; ++dy) {
			const uint32_t yz = Hash3DCell(0, gy + dy, gz + dz);
			const uint16_t heads[] = {
				g.head[xBuckets[0] ^ yz], g.head[xBuckets[1] ^ yz], g.head[xBuckets[2] ^ yz], g.head[xBuckets[3] ^ yz],
				g.head[xBuckets[4] ^ yz], g.head[xBuckets[5] ^ yz], g.head[xBuckets[6] ^ yz], g.head[xBuckets[7] ^ yz],
				g.head[xBuckets[8] ^ yz]
			};
			if ((heads[0] | heads[1] | heads[2] | heads[3] | heads[4] | heads[5] | heads[6] | heads[7] | heads[8]) == 0u) continue;
			for (const uint16_t head : heads) {
				for (uint16_t k = head; k != 0u; k = g.next[k]) {
					const auto &p = m_prevCalcAnchors[k - 1u];
					const float ox = p.worldPos[0] - wx, oy = p.worldPos[1] - wy;
					const float xyD2 = ox * ox + oy * oy;
					if (xyD2 >= bestD2) continue;
					const float oz = p.worldPos[2] - wz;
					const float d2 = xyD2 + oz * oz;
					if (d2 < bestD2) {
						bestD2 = d2;
						best = &p;
						if (d2 == 0.0f)
							goto matched;
					}
				}
			}
		}
	}
matched:
	outDistSq = bestD2;
	if (!best) return false;
	memcpy(outPrevWorld, best->worldPos, sizeof(best->worldPos));
	memcpy(outPrevScreen, best->screenPos, sizeof(best->screenPos));
	memcpy(outPrevNegDelta, best->prevNegDelta, sizeof(best->prevNegDelta));
	outHasPrevDelta = best->hasPrevDelta;
	return true;
}

void World2DAnchorCollector::FinalizeAndSubmit(mc::gfx::ProxyD3D11Device9 *dev,
                                               const D3DMATRIX &simView, const D3DMATRIX &simProj,
                                               uint32_t vpW, uint32_t vpH, float uPrev, bool camSnapped)
{
	if (!m_installed || !dev || vpW == 0u || vpH == 0u) {
		ResetFrame();
		return;
	}

	const auto &mt = MotionTracker::Instance();
	const bool spikeClear = (uPrev < 0.0f);
	const float effU = spikeClear ? 0.0f : ((uPrev > 0.98f) ? 0.98f : uPrev);
	if (vpW != m_lastVpW || vpH != m_lastVpH || camSnapped)
		m_prevCalcAnchors.clear();
	m_lastVpW = vpW;
	m_lastVpH = vpH;
	const float fVpW = static_cast<float>(vpW);
	const float fVpH = static_cast<float>(vpH);

	m_outAnchors.clear();
	m_nextPrevCalcAnchors.clear();
	m_outScreenGrid.Reset();
	const uint8_t nextPrevIdx = static_cast<uint8_t>(m_prevGridIdx ^ 1u);
	WorldGrid &nextPrevGrid = m_prevWorldGrid[nextPrevIdx];
	// Every linked entry is inserted anew, so clearing the bucket heads also invalidates old links.
	memset(nextPrevGrid.head, 0, sizeof(nextPrevGrid.head));

	// 1. Source A (CSprite::CalcScreenCoors) first so 4px screen dedup prefers CalcScreen over Ped/Vehicle.
	for (const auto &c : m_calcAnchors) {
		if (m_outAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
			break;
		if (!IsCalcScreenAnchorInBounds(c.screenPos[0], c.screenPos[1], fVpW, fVpH))
			continue;
		if (IsNearOutScreenGrid(c.screenPos[0], c.screenPos[1]))
			continue;

		mc::gfx::World2DAnchor a{};
		a.worldPos[0]  = c.worldPos[0];
		a.worldPos[1]  = c.worldPos[1];
		a.worldPos[2]  = c.worldPos[2];
		a.simDepthZ    = c.depthZ;
		a.flags        = mc::gfx::kW2DKindCalcScreen;
		a.screenPos[0] = c.screenPos[0];
		a.screenPos[1] = c.screenPos[1];

		// Always check prior-frame world displacement FIRST so stationary AFK nametags & 3D panels
		// NEVER steal a passing player's / local player's velocity!
		float prevW[3]{}, prevS[2]{}, prevNeg[3]{}, prevD2 = 0.0f;
		bool prevHasDelta = false;
		const bool foundPrev = FindPrevCalcAnchor(c.worldPos[0], c.worldPos[1], c.worldPos[2],
		                                          prevW, prevS, prevNeg, prevHasDelta, prevD2);

		uint32_t mid = c.motionId;
		if (mid == 0u) {
			if (foundPrev) {
				if (prevD2 >= 2.5e-5f) { // moved >= 5mm in world space -> require velocity-aligned motion!
					const float dx = c.worldPos[0] - prevW[0];
					const float dy = c.worldPos[1] - prevW[1];
					const float dz = c.worldPos[2] - prevW[2];
					// Prefer a rendered ped head directly under this nametag (covers standing riders on scooters/bikes/trucks).
					float bestPd2 = 0.5625f; // <= 0.75 m XY
					for (const auto &p : m_pedAnchors) {
						if (p.motionId == 0u) continue;
						const float pdx = p.worldPos[0] - c.worldPos[0], pdy = p.worldPos[1] - c.worldPos[1];
						const float pd2 = pdx * pdx + pdy * pdy;
						if (pd2 < bestPd2 && fabsf(p.worldPos[2] - c.worldPos[2]) < 1.25f &&
						    mt.MotionIdMatchesVelocityAtPoint(p.motionId, c.worldPos, dx, dy, dz)) {
							bestPd2 = pd2;
							mid = p.motionId;
						}
					}
					if (mid == 0u)
						mid = mt.FindNearestMovingMotionIdByVelocity(c.worldPos[0], c.worldPos[1], c.worldPos[2], dx, dy, dz, 9.0f);
				}
			} else {
				// Frame-1 brand-new anchor: only inherit motion if directly above a rendered ped (0 for stationary peds).
				float bestPd2 = 0.25f;
				for (const auto &p : m_pedAnchors) {
					const float pdx = p.worldPos[0] - c.worldPos[0], pdy = p.worldPos[1] - c.worldPos[1];
					const float pd2 = pdx * pdx + pdy * pdy;
					if (pd2 < bestPd2 && fabsf(p.worldPos[2] - c.worldPos[2]) < 1.0f) {
						bestPd2 = pd2;
						mid = p.motionId;
					}
				}
			}
		}
		if (mid == 0u || !IsLocalVehicleMotionId(mid)) {
			// Also match occupant/surfer peds welded to localOrContactVeh (even on frame-1 or stationary->moving transitions).
			float bestVehPd2 = 0.36f;
			for (const auto &p : m_pedAnchors) {
				if (p.motionId == 0u || !IsLocalVehicleMotionId(p.motionId)) continue;
				const float pdx = p.worldPos[0] - c.worldPos[0], pdy = p.worldPos[1] - c.worldPos[1];
				const float pd2 = pdx * pdx + pdy * pdy;
				if (pd2 < bestVehPd2 && fabsf(p.worldPos[2] - c.worldPos[2]) < 1.25f) {
					bestVehPd2 = pd2;
					mid = p.motionId;
				}
			}
			// If occupant ped was culled behind tinted glass, velocity-verify against local vehicle anchor too.
			if ((mid == 0u || !IsLocalVehicleMotionId(mid)) && foundPrev && prevD2 >= 2.5e-5f) {
				const float corDx = c.worldPos[0] - prevW[0], corDy = c.worldPos[1] - prevW[1], corDz = c.worldPos[2] - prevW[2];
				float bestVehD2 = 6.25f;
				for (const auto &v : m_vehAnchors) {
					if (v.motionId == 0u || !IsLocalVehicleMotionId(v.motionId)) continue;
					const float vdx = v.worldPos[0] - c.worldPos[0], vdy = v.worldPos[1] - c.worldPos[1];
					const float vd2 = vdx * vdx + vdy * vdy;
					if (vd2 < bestVehD2 && fabsf(v.worldPos[2] - c.worldPos[2]) < 3.0f &&
					    mt.MotionIdMatchesVelocityAtPoint(v.motionId, c.worldPos, corDx, corDy, corDz)) {
						bestVehD2 = vd2;
						mid = v.motionId;
					}
				}
			}
		}
		float nextPrevNeg[3]{};
		bool nextHasPrevDelta = false;
		if (mid != 0u) {
			mt.GetDeltaNegPosAtPoint(mid, c.worldPos, a.negDeltaPos);
			if (IsLocalVehicleMotionId(mid)) a.flags |= mc::gfx::kW2DFlagLocalVeh;
			if (!spikeClear) {
				memcpy(nextPrevNeg, a.negDeltaPos, sizeof(nextPrevNeg));
				nextHasPrevDelta = true;
			}
		} else if (foundPrev && prevD2 >= 2.5e-5f) {
			// Self-displacement fallback for moving custom/untracked riders (e.g. scooters) after 2 consistent ticks.
			const float rx = prevW[0] - c.worldPos[0];
			const float ry = prevW[1] - c.worldPos[1];
			const float rz = prevW[2] - c.worldPos[2];
			if (prevHasDelta && (rx * prevNeg[0] + ry * prevNeg[1] + rz * prevNeg[2]) > 0.0f) {
				a.negDeltaPos[0] = rx + effU * prevNeg[0];
				a.negDeltaPos[1] = ry + effU * prevNeg[1];
				a.negDeltaPos[2] = rz + effU * prevNeg[2];
			}
			if (!spikeClear) {
				nextPrevNeg[0] = (a.negDeltaPos[0] != 0.0f || a.negDeltaPos[1] != 0.0f || a.negDeltaPos[2] != 0.0f) ? a.negDeltaPos[0] : rx;
				nextPrevNeg[1] = (a.negDeltaPos[0] != 0.0f || a.negDeltaPos[1] != 0.0f || a.negDeltaPos[2] != 0.0f) ? a.negDeltaPos[1] : ry;
				nextPrevNeg[2] = (a.negDeltaPos[0] != 0.0f || a.negDeltaPos[1] != 0.0f || a.negDeltaPos[2] != 0.0f) ? a.negDeltaPos[2] : rz;
				nextHasPrevDelta = true;
			}
		}
		if (foundPrev && (prevD2 <= 1.50f * 1.50f || mid != 0u || (a.negDeltaPos[0] != 0.0f || a.negDeltaPos[1] != 0.0f || a.negDeltaPos[2] != 0.0f))) {
			a.prevScreenPos[0] = prevS[0];
			a.prevScreenPos[1] = prevS[1];
			a.flags |= 0x10u; // hasPrevScreen
		}
		if ((a.flags & mc::gfx::kW2DFlagLocalVeh) == 0u) {
			uint8_t pedBone = 0u;
			if (MatchLocalPedSimPoint(c.worldPos, foundPrev, prevW, pedBone))
				a.flags |= mc::gfx::kW2DFlagLocalPed | (static_cast<uint32_t>(pedBone) << 8u);
		}

		m_outAnchors.push_back(a);
		m_outScreenGrid.Insert2D(static_cast<uint16_t>(m_outAnchors.size()), a.screenPos[0], a.screenPos[1]);
		m_nextPrevCalcAnchors.push_back({
			{ c.worldPos[0], c.worldPos[1], c.worldPos[2] },
			{ c.screenPos[0], c.screenPos[1] },
			{ nextPrevNeg[0], nextPrevNeg[1], nextPrevNeg[2] },
			nextHasPrevDelta
		});
		nextPrevGrid.Insert3D(static_cast<uint16_t>(m_nextPrevCalcAnchors.size()),
		                      c.worldPos[0], c.worldPos[1], c.worldPos[2]);
	}

	// 2. Source B — Rendered Peds.
	for (const auto &p : m_pedAnchors) {
		if (m_outAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
			break;
		float sx = 0.0f, sy = 0.0f, depthZ = 0.0f;
		if (!ProjectWorldToScreen(p.worldPos, simView, simProj, fVpW, fVpH, sx, sy, depthZ))
			continue;
		if (IsNearOutScreenGrid(sx, sy))
			continue;

		mc::gfx::World2DAnchor a{};
		a.worldPos[0]  = p.worldPos[0];
		a.worldPos[1]  = p.worldPos[1];
		a.worldPos[2]  = p.worldPos[2];
		a.simDepthZ    = depthZ;
		a.flags        = mc::gfx::kW2DKindPed;
		a.screenPos[0] = sx;
		a.screenPos[1] = sy;
		if (p.motionId != 0u) {
			mt.GetDeltaNegPosAtPoint(p.motionId, p.worldPos, a.negDeltaPos);
			if (IsLocalVehicleMotionId(p.motionId)) a.flags |= mc::gfx::kW2DFlagLocalVeh;
		}
		if ((a.flags & mc::gfx::kW2DFlagLocalVeh) == 0u) {
			uint8_t pedBone = 0u;
			if (MatchLocalPedSimPoint(p.worldPos, false, nullptr, pedBone))
				a.flags |= mc::gfx::kW2DFlagLocalPed | (static_cast<uint32_t>(pedBone) << 8u);
		}
		m_outAnchors.push_back(a);
		m_outScreenGrid.Insert2D(static_cast<uint16_t>(m_outAnchors.size()), sx, sy);
	}

	// 3. Source B — Rendered Vehicles.
	for (const auto &v : m_vehAnchors) {
		if (m_outAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
			break;
		float sx = 0.0f, sy = 0.0f, depthZ = 0.0f;
		if (!ProjectWorldToScreen(v.worldPos, simView, simProj, fVpW, fVpH, sx, sy, depthZ))
			continue;
		if (IsNearOutScreenGrid(sx, sy))
			continue;

		mc::gfx::World2DAnchor a{};
		a.worldPos[0]  = v.worldPos[0];
		a.worldPos[1]  = v.worldPos[1];
		a.worldPos[2]  = v.worldPos[2];
		a.simDepthZ    = depthZ;
		a.flags        = mc::gfx::kW2DKindVehicle;
		a.screenPos[0] = sx;
		a.screenPos[1] = sy;
		if (v.motionId != 0u) {
			mt.GetDeltaNegPosAtPoint(v.motionId, v.worldPos, a.negDeltaPos);
			if (IsLocalVehicleMotionId(v.motionId)) a.flags |= mc::gfx::kW2DFlagLocalVeh;
		}
		m_outAnchors.push_back(a);
		m_outScreenGrid.Insert2D(static_cast<uint16_t>(m_outAnchors.size()), sx, sy);
	}

	m_prevCalcAnchors.swap(m_nextPrevCalcAnchors);
	m_prevGridIdx = nextPrevIdx;

	const auto moon = dev->CurrentMoon();
	if (moon.start != UINT32_MAX && m_outAnchors.size() < mc::gfx::kMaxWorld2DAnchors &&
	    fabsf(simProj._11) > 1e-5f && fabsf(simProj._22) > 1e-5f && simProj._34 == 1.0f &&
	    simProj._44 == 0.0f && moon.x >= 0 && moon.x <= fVpW && moon.y >= 0 && moon.y <= fVpH) {
		// Recover the actual ray from the sprite center, including off-axis projection.
		const float x = (2.0f * moon.x / fVpW - 1.0f - simProj._31) / simProj._11;
		const float y = (1.0f - 2.0f * moon.y / fVpH - simProj._32) / simProj._22;
		mc::gfx::World2DAnchor a{};
		a.flags = mc::gfx::kW2DKindMoon;
		a.worldPos[0] = x * simView._11 + y * simView._12 + simView._13;
		a.worldPos[1] = x * simView._21 + y * simView._22 + simView._23;
		a.worldPos[2] = x * simView._31 + y * simView._32 + simView._33;
		m_outAnchors.push_back(a);
	}

	if (!m_outAnchors.empty()) {
		dev->SubmitWorld2DAnchors(simView, simProj, vpW, vpH,
		                          m_outAnchors.data(), static_cast<uint32_t>(m_outAnchors.size()));
	}

	ClearCapturedAnchors();
	m_callerFilter.EndFrame();
}

} // namespace mc::retained
