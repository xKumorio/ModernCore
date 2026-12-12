// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

#include "../gfx/world2d_reproj.h"

#include <stdint.h>
#include <vector>

namespace mc::gfx { class ProxyD3D11Device9; }

namespace mc::retained {

// [SimThread] Collects 3D->2D world anchors from CSprite::CalcScreenCoors (Source A) and
// rendered peds/vehicles (Source B), enriches them with C0-carry-patched sub-tick motion
// deltas, deduplicates in screen space, and submits them to the D3D11 command stream.
class World2DAnchorCollector {
public:
	static World2DAnchorCollector &Instance();

	bool Install();
	void Shutdown();
	void ResetFrame();

	// Source B: Rendered Ped & Vehicle anchors (called on [SimThread]).
	void RecordPedAnchor(const float worldPos[3], float headOffsetZ, uint32_t motionId);
	void RecordVehicleAnchor(const float worldPos[3], float topOffsetZ, uint32_t motionId);

	// Called in PublishSimViewToCamera AFTER MotionTracker::PatchHandoffUPrev.
	void FinalizeAndSubmit(mc::gfx::ProxyD3D11Device9 *dev,
	                       const D3DMATRIX &simView, const D3DMATRIX &simProj,
	                       uint32_t vpW, uint32_t vpH, float uPrev);

	// Internal entry point for CSprite::CalcScreenCoors hook.
	void RecordCalcScreenAnchor(float wx, float wy, float wz, float sx, float sy, float depthZ);

private:
	World2DAnchorCollector();

	struct RawCalcAnchor {
		float    worldPos[3];
		float    screenPos[2];
		float    depthZ;
		uint32_t kind;
		uint32_t motionId;
	};

	struct RawEntityAnchor {
		float    worldPos[3];
		uint32_t motionId;
	};

	struct PrevCalcEntry {
		float worldPos[3];
		float screenPos[2];
	};

	static constexpr uint32_t kVehGridSize = 512u;
	static constexpr uint32_t kVehGridMask = kVehGridSize - 1u;
	struct VehGridSlot {
		int32_t  cx  = 0;
		int32_t  cy  = 0;
		int32_t  cz  = 0;
		uint16_t idx = 0;
		uint16_t gen = 0;
	};

	static bool FindPrevCalcScreen(const std::vector<PrevCalcEntry> &prevList,
	                               float wx, float wy, float wz,
	                               float &outPrevSx, float &outPrevSy);

	bool     m_installed  = false;
	uint16_t m_vehGridGen = 1u;
	VehGridSlot m_vehGrid[kVehGridSize]{};

	std::vector<RawCalcAnchor>          m_calcAnchors;
	std::vector<RawEntityAnchor>        m_pedAnchors;
	std::vector<RawEntityAnchor>        m_vehAnchors;
	std::vector<PrevCalcEntry>          m_prevCalcAnchors;
	std::vector<PrevCalcEntry>          m_nextPrevCalcAnchors;
	std::vector<mc::gfx::World2DAnchor> m_outAnchors;
};

} // namespace mc::retained
