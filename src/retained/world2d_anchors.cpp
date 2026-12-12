// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "world2d_anchors.h"
#include "motion_tracker.h"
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
	if (g_collectorActive && ret && in && out &&
	    isfinite(in->x) && isfinite(in->y) && isfinite(in->z) &&
	    isfinite(out->x) && isfinite(out->y) && isfinite(out->z) && out->z > 0.01f) {
		const uintptr_t retAddr = reinterpret_cast<uintptr_t>(_ReturnAddress());
		// Skip vanilla gta_sa.exe internal callers (clouds, coronas, radar, birds, markers):
		// only external modules (samp.dll, aggmain.asi, arizona.asi, MoonLoader, SAMPFUNCS) draw 2D world-projected UI.
		const bool isGtaExe = (retAddr >= 0x00401000u && retAddr < 0x00856000u);
		if (!isGtaExe) {
			World2DAnchorCollector::Instance().RecordCalcScreenAnchor(
				in->x, in->y, in->z, out->x, out->y, out->z);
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

bool IsNearExistingScreen(const std::vector<mc::gfx::World2DAnchor> &list, float sx, float sy)
{
	constexpr float kMinDistSq = 16.0f; // 4px * 4px
	for (const auto &a : list) {
		const float dx = a.screenPos[0] - sx;
		const float dy = a.screenPos[1] - sy;
		if (dx * dx + dy * dy < kMinDistSq)
			return true;
	}
	return false;
}

} // namespace

World2DAnchorCollector &World2DAnchorCollector::Instance()
{
	static World2DAnchorCollector s_inst;
	return s_inst;
}

World2DAnchorCollector::World2DAnchorCollector()
{
	m_calcAnchors.reserve(mc::gfx::kMaxWorld2DAnchors);
	m_pedAnchors.reserve(256u);
	m_vehAnchors.reserve(256u);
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
	m_calcAnchors.clear();
	m_pedAnchors.clear();
	m_vehAnchors.clear();
	m_prevCalcAnchors.clear();
	m_nextPrevCalcAnchors.clear();
	m_outAnchors.clear();
}

void World2DAnchorCollector::ResetFrame()
{
	m_calcAnchors.clear();
	m_pedAnchors.clear();
	m_vehAnchors.clear();
	m_outAnchors.clear();
	if (++m_vehGridGen == 0u) {
		memset(m_vehGrid, 0, sizeof(m_vehGrid));
		m_vehGridGen = 1u;
	}
}

void World2DAnchorCollector::RecordCalcScreenAnchor(float wx, float wy, float wz,
                                                    float sx, float sy, float depthZ)
{
	if (!m_installed || m_calcAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
		return;
	constexpr float kMinDistSq = 16.0f; // 4px * 4px dedup at insert time so late nametags/labels never overflow cap
	for (const auto &ex : m_calcAnchors) {
		const float dx = ex.screenPos[0] - sx;
		const float dy = ex.screenPos[1] - sy;
		if (dx * dx + dy * dy < kMinDistSq)
			return;
	}
	RawCalcAnchor r{};
	r.worldPos[0]  = wx;
	r.worldPos[1]  = wy;
	r.worldPos[2]  = wz;
	r.screenPos[0] = sx;
	r.screenPos[1] = sy;
	r.depthZ       = depthZ;
	r.kind         = mc::gfx::kW2DKindCalcScreen;
	r.motionId     = 0u;
	m_calcAnchors.push_back(r);
}

void World2DAnchorCollector::RecordPedAnchor(const float worldPos[3], float headOffsetZ, uint32_t motionId)
{
	if (!m_installed || !worldPos || m_pedAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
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
	if (!m_installed || !worldPos)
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

bool World2DAnchorCollector::FindPrevCalcScreen(const std::vector<PrevCalcEntry> &prevList,
                                                float wx, float wy, float wz,
                                                float &outPrevSx, float &outPrevSy)
{
	float bestD2 = 0.25f; // 0.5m world radius
	bool found = false;
	for (const auto &p : prevList) {
		const float dx = p.worldPos[0] - wx;
		const float dy = p.worldPos[1] - wy;
		const float dz = p.worldPos[2] - wz;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 < bestD2) {
			bestD2    = d2;
			outPrevSx = p.screenPos[0];
			outPrevSy = p.screenPos[1];
			found     = true;
		}
	}
	return found;
}

void World2DAnchorCollector::FinalizeAndSubmit(mc::gfx::ProxyD3D11Device9 *dev,
                                               const D3DMATRIX &simView, const D3DMATRIX &simProj,
                                               uint32_t vpW, uint32_t vpH, float /*uPrev*/)
{
	if (!m_installed || !dev || vpW == 0u || vpH == 0u) {
		ResetFrame();
		return;
	}

	const auto &mt = MotionTracker::Instance();
	const float fVpW = static_cast<float>(vpW);
	const float fVpH = static_cast<float>(vpH);

	m_outAnchors.clear();
	m_nextPrevCalcAnchors.clear();

	// 1. Source A (CSprite::CalcScreenCoors) first so 4px screen dedup prefers CalcScreen over Ped/Vehicle.
	for (const auto &c : m_calcAnchors) {
		if (m_outAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
			break;
		if (IsNearExistingScreen(m_outAnchors, c.screenPos[0], c.screenPos[1]))
			continue;

		uint32_t mid = c.motionId;
		if (mid == 0u)
			mid = mt.FindNearestMovingMotionId(c.worldPos[0], c.worldPos[1], c.worldPos[2], 2.25f);

		mc::gfx::World2DAnchor a{};
		a.worldPos[0]  = c.worldPos[0];
		a.worldPos[1]  = c.worldPos[1];
		a.worldPos[2]  = c.worldPos[2];
		a.simDepthZ    = c.depthZ;
		a.flags        = mc::gfx::kW2DKindCalcScreen;
		a.screenPos[0] = c.screenPos[0];
		a.screenPos[1] = c.screenPos[1];

		bool hasMotion = false;
		if (mid != 0u)
			hasMotion = mt.GetDeltaNegPos(mid, a.negDeltaPos);

		if (!hasMotion) {
			float psx = 0.0f, psy = 0.0f;
			if (FindPrevCalcScreen(m_prevCalcAnchors, c.worldPos[0], c.worldPos[1], c.worldPos[2], psx, psy)) {
				a.prevScreenPos[0] = psx;
				a.prevScreenPos[1] = psy;
				a.flags |= 0x10u; // hasPrevScreen
			}
		}

		m_outAnchors.push_back(a);
		m_nextPrevCalcAnchors.push_back({
			{ c.worldPos[0], c.worldPos[1], c.worldPos[2] },
			{ c.screenPos[0], c.screenPos[1] }
		});
	}

	// 2. Source B — Rendered Peds.
	for (const auto &p : m_pedAnchors) {
		if (m_outAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
			break;
		float sx = 0.0f, sy = 0.0f, depthZ = 0.0f;
		if (!ProjectWorldToScreen(p.worldPos, simView, simProj, fVpW, fVpH, sx, sy, depthZ))
			continue;
		if (IsNearExistingScreen(m_outAnchors, sx, sy))
			continue;

		mc::gfx::World2DAnchor a{};
		a.worldPos[0]  = p.worldPos[0];
		a.worldPos[1]  = p.worldPos[1];
		a.worldPos[2]  = p.worldPos[2];
		a.simDepthZ    = depthZ;
		a.flags        = mc::gfx::kW2DKindPed;
		a.screenPos[0] = sx;
		a.screenPos[1] = sy;
		if (p.motionId != 0u)
			mt.GetDeltaNegPos(p.motionId, a.negDeltaPos);
		m_outAnchors.push_back(a);
	}

	// 3. Source B — Rendered Vehicles.
	for (const auto &v : m_vehAnchors) {
		if (m_outAnchors.size() >= mc::gfx::kMaxWorld2DAnchors)
			break;
		float sx = 0.0f, sy = 0.0f, depthZ = 0.0f;
		if (!ProjectWorldToScreen(v.worldPos, simView, simProj, fVpW, fVpH, sx, sy, depthZ))
			continue;
		if (IsNearExistingScreen(m_outAnchors, sx, sy))
			continue;

		mc::gfx::World2DAnchor a{};
		a.worldPos[0]  = v.worldPos[0];
		a.worldPos[1]  = v.worldPos[1];
		a.worldPos[2]  = v.worldPos[2];
		a.simDepthZ    = depthZ;
		a.flags        = mc::gfx::kW2DKindVehicle;
		a.screenPos[0] = sx;
		a.screenPos[1] = sy;
		if (v.motionId != 0u)
			mt.GetDeltaNegPos(v.motionId, a.negDeltaPos);
		m_outAnchors.push_back(a);
	}

	m_prevCalcAnchors.swap(m_nextPrevCalcAnchors);

	if (!m_outAnchors.empty()) {
		dev->SubmitWorld2DAnchors(simView, simProj, vpW, vpH,
		                          m_outAnchors.data(), static_cast<uint32_t>(m_outAnchors.size()));
	}

	m_calcAnchors.clear();
	m_pedAnchors.clear();
	m_vehAnchors.clear();
}

} // namespace mc::retained
