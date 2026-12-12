// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

#include "../core/rw_types.h"
#include "../gfx/retained_gpu.h"

#include <stdint.h>
#include <vector>

namespace mc::gfx { class ProxyD3D11Device9; }

namespace mc::retained {

// [SimThread] Tracks moving dynamic entities (vehicles, peds, weapons, accessories) by RwFrame::root
// so all parts of a vehicle (chassis, wheels, doors, bumpers, spoilers) share one exact sub-tick motion delta.
class MotionTracker {
public:
	static MotionTracker &Instance();

	// Resolves or records sub-tick motionId for `atomic` on `frameId`. Returns 0 for static/snapped/disabled.
	// useRootFrame=true groups vehicle sub-parts (chassis/doors/wheels) under RwFrame::root; false tracks the atomic's own frame (held weapons/attachments).
	uint32_t TrackAtomic(const rw::RpAtomic *atomic, uint64_t frameId, float &outDispPad,
	                     bool useRootFrame = true, const rw::RwMatrix *precomputedLtm = nullptr);

	// Resolves or records sub-tick motionId for a CEntity* (e.g. CVehicle*) via its RwObject->parent->root frame,
	// sharing the exact same motionId slot as TrackAtomic(..., useRootFrame=true) for zero-drift lights/shadows/coronas!
	uint32_t TrackEntity(const void *entity, uint64_t frameId);

	// Registers a pure-translation GpuMotionDelta (backQuat = identity) for an Im3D FX particle quad.
	uint32_t AddTranslationMotion(uint64_t frameId, const float currPos[3], const float negDelta[3]);

	// Uploads any newly added GpuMotionDelta entries for the current frame into the command stream.
	void FlushToDevice(mc::gfx::ProxyD3D11Device9 *dev);
	// Applies exact C0-continuous handoff uPrev from Camera1000Hz::PublishSimView to all moving entities
	// in-place before SubmitSlot so bikes/cars never snap relative to the camera on Sim jitter!
	void PatchHandoffUPrev(mc::gfx::ProxyD3D11Device9 *dev, float uPrev);

	// Resets frame table on device reset.
	void ResetAll();

	// Resolves nearest moving entity's motionId within sqrt(maxDistSq) meters on the current frame (for unattached nitro/headlight coronas & additive FX).
	uint32_t FindNearestMovingMotionId(float wx, float wy, float wz, float maxDistSq) const;
	// Resolves nearest moving entity whose velocity aligns with (corDx, corDy, corDz): dot > 0 and |corDelta - vehDelta| < 0.6 m.
	uint32_t FindNearestMovingMotionIdByVelocity(float wx, float wy, float wz,
	                                             float corDx, float corDy, float corDz, float maxDistSq) const;
	// Reads the current-frame negDeltaPos (prevPos - currPos, uPrev carry-patched after PatchHandoffUPrev) for motionId.
	bool GetDeltaNegPos(uint32_t motionId, float outNegDelta[3]) const;

	bool HasMovingEntities() const { return m_hasMoving; }

private:
	MotionTracker();

	struct Entry {
		uintptr_t key        = 0;
		uint64_t  lastFrame  = 0;
		float     pos[3]     = {};
		float     quat[4]    = { 0.0f, 0.0f, 0.0f, 1.0f };
		float     prevMat[12]= {};
		bool      flipped    = false;
		bool      hasMat     = false;
		uint32_t  motionId        = 0;
		float     dispPad         = 0.0f;
		float     prevNegDelta[3] = {};
		float     prevBackQuat[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		bool      hasPrevDelta    = false;
	};

	static constexpr size_t kTableSize = 16384u; // Power of 2, <20% load on dense scenes
	static constexpr size_t kTableMask = kTableSize - 1u;

	void BeginFrameIfNeeded(uint64_t frameId);
	Entry *FindOrAlloc(uintptr_t key);
	uint32_t TrackFrame(rw::RwFrame *targetFr, uint64_t frameId, float &outDispPad, int depth,
	                    const rw::RwMatrix *precomputedLtm = nullptr);

	std::vector<uintptr_t>           m_keys;  // Hot 4B/slot key array (16 keys/cache-line)
	std::vector<Entry>               m_table;
	std::vector<gfx::GpuMotionDelta> m_deltas;
	std::vector<Entry *>             m_deltaEntries;
	uint64_t                         m_curFrameId   = UINT64_MAX;
	uint32_t                         m_frameWheelFb = 0;
	uint32_t                         m_frameSnaps     = 0;
	uint32_t                         m_particleDeltas = 0;
	bool                             m_dirtyUpload     = false;
	bool                             m_hasMoving       = false;
	bool                             m_localAiming       = false;
	rw::RwFrame                     *m_localPlayerRoot   = nullptr;
	rw::RwFrame                     *m_localWeaponRoot   = nullptr;
	uint64_t                         m_prevLocalRootFr   = UINT64_MAX;
	float                            m_prevLocalRootPos[3] = {};
	float                            m_localRootNegDp[3]   = {};
};

} // namespace mc::retained
