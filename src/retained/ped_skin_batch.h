// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/local_live_pose_iface.h"
#include "../core/rw_types.h"
#include "../gfx/retained_gpu.h"
#include "ped_skin_pack.h"

#include <stdint.h>
#include <unordered_map>
#include <vector>

namespace mc::gfx { class ProxyD3D11Device9; }

namespace mc::retained {

struct CachedSkinnedSubmesh {
	uint32_t indexStart     = 0;
	uint32_t indexCount     = 0;
	bool     hasVertexAlpha = false;
};

struct CachedSkinnedGeometry {
	uint32_t                          baseVertex   = 0;
	uint32_t                          vertCount    = 0;
	uint32_t                          firstIndex   = 0;
	uint32_t                          totalIndices = 0;
	uint16_t                          meshSerial   = 0;
	uint32_t                          numBones     = 0;
	uint64_t                          lastUsedFid  = 0;
	bool                              hasNormals   = false;
	std::vector<rw::RwMatrix>         invBind;
	std::vector<CachedSkinnedSubmesh> submeshes;
};

// [SimThread] Variable-length (1..256 bones) skinned geometry cache + SSE2 parallel JobSystem bone solver.
class PedSkinBatcher {
public:
	static PedSkinBatcher &Instance();
	PedSkinBatcher();

	bool CaptureSkinnedAtomic(mc::gfx::ProxyD3D11Device9 *dev, rw::RpAtomic *atomic,
	                          const rw::RpSkin *skin, const rw::RpHAnimHierarchy *hier);
	void Flush(mc::gfx::ProxyD3D11Device9 *dev);
	void PatchHandoffUPrev(mc::gfx::ProxyD3D11Device9 *dev, float uPrev);
	void HandoffLocalPedExitCarry(mc::gfx::ProxyD3D11Device9 *dev, const LiveRigidDelta *deltas = nullptr, uint32_t count = 0u);
	void EvictGeometry(const rw::RpGeometry *geom);
	void ClearCache();
	void SetCapacity(uint32_t maxVerts, uint32_t maxIndices, uint32_t maxBoneFloat4s);
	uint32_t MaxVerts() const { return m_maxVerts; }
	uint32_t MaxIndices() const { return m_maxIndices; }
	uint32_t MaxBoneFloat4s() const { return m_maxBoneFloat4s; }
	void ResetFrame();

	bool HasPending() const { return !m_draws.empty(); }

private:
	struct Span {
		uint32_t offset;
		uint32_t count;
	};
	struct DeferredSpan {
		uint32_t offset;
		uint32_t count;
		uint64_t retireFid;
	};
	static constexpr uint64_t kRetireDelayFrames = 16u;

	struct BoneJob {
		const rw::RwMatrix *invBind;       // pointer-stable into m_cache entry (eviction always flushes first)
		uintptr_t           atomicKey;     // unique RpAtomic* key for previous-tick skeletal interpolation
		uint32_t            srcMatOffset;  // offset in m_snapMats
		uint32_t            boneCount;
		uint32_t            dstBoneOffset;
		uint32_t            drawStart;
		uint32_t            drawCount;
		rw::RwMatrix        atomicLtm;
		bool                localSpace;
		bool                isLocalPlayer;
		const rw::RpHAnimHierarchy *hier = nullptr; // skeleton hierarchy pointer for modular-clump dedup (#175)
	};

	struct BonePose {
		float   pos[3];
		float   quat[4];
		uint8_t flipped;
	};

	struct BonePrevDelta {
		float   negDelta[3] = {};
		float   backQuat[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		uint8_t hasPrev     = 0;
	};

	struct BoneFrame {
		uint64_t                   frameId   = UINT64_MAX;
		uint32_t                   boneCount = 0;
		uint32_t                   poseOff   = 0;
		float                      rootPos[3]{};
	};

	struct PrevBoneSnap {
		BoneFrame                  poses[2]{};
		uint64_t                   deltaFrame = UINT64_MAX;
		uint32_t                   lastDeltaOff = UINT32_MAX;
		std::vector<BonePrevDelta> prevDeltas;
	};

	struct FramePatchJob {
		uintptr_t atomicKey;
		uint32_t  sliceIdx;
		uint32_t  deltaBoneOff;
		uint32_t  boneCount;
		uint32_t  deltaDataOff;
		bool      isLocalPlayer;
	};

	struct BoneJobOut {
		const BoneFrame    *prevSnap;
		PrevBoneSnap       *mutSnap;
		const BonePose     *prevPoses;
		uint32_t            deltaBoneOff; // 0xFFFFFFFFu if no prev delta slot allocated
		float               dispPad;
		bool                anyMoved;
	};
	struct GeomFastSlot {
		const rw::RpGeometry  *geom = nullptr;
		CachedSkinnedGeometry *cg   = nullptr;
	};
	static constexpr uint32_t kGeomFastMask = 63u;

	const CachedSkinnedGeometry *GetOrExtract(mc::gfx::ProxyD3D11Device9 *dev,
	                                          const rw::RpGeometry *geom, const rw::RpSkin *skin);
	bool AllocSpan(std::vector<Span> &freeList, uint32_t count, uint32_t &outOffset);
	void FreeSpan(std::vector<Span> &freeList, uint32_t offset, uint32_t count);
	void DrainDeferred(uint64_t curFid);

	static void SolveBoneJobsRange(uint32_t begin, uint32_t end, void *ctx);

	std::vector<Span>                                                  m_vbFree;
	std::vector<Span>                                                  m_ibFree;
	std::vector<DeferredSpan>                                          m_vbDeferred;
	std::vector<DeferredSpan>                                          m_ibDeferred;
	uint32_t                                                           m_maxVerts       = mc::gfx::RetainedGpuRenderer::kSkinVbMaxVerts;
	uint32_t                                                           m_maxIndices     = mc::gfx::RetainedGpuRenderer::kSkinIbMaxIndices;
	uint32_t                                                           m_maxBoneFloat4s = mc::gfx::RetainedGpuRenderer::kMaxBoneFloat4s;
	uint64_t                                                           m_lastFid = 0u;
	std::unordered_map<const rw::RpGeometry *, CachedSkinnedGeometry>  m_cache;
	GeomFastSlot                                                       m_geomFast[64]{};
	std::vector<mc::gfx::CanonicalSkinnedVertex>                       m_scratchVerts;
	std::vector<uint32_t>                                              m_scratchIndices;

	// Current batch state (reused across frames, zero steady-state heap allocs).
	SkinHardPass                           m_lastHardPass;
	std::vector<mc::gfx::SkinnedDrawSubmit> m_draws;
	std::vector<BoneJob>                    m_jobs;
	std::vector<BoneJobOut>                 m_jobOut;
	std::vector<rw::RwMatrix>               m_snapMats;
	std::vector<float>                      m_boneFloat4s;
	float                                  *m_solveBonesDst = nullptr;
	std::vector<BonePose>                   m_posesBuf[2];
	uint64_t                                m_posesFrameId[2] = { UINT64_MAX, UINT64_MAX };
	uint32_t                                m_solvePoseBase   = 0;
	uint8_t                                 m_solvePoseBuf    = 0;
	std::unordered_map<uintptr_t, PrevBoneSnap> m_prevBones;
	std::vector<FramePatchJob>              m_framePatchJobs;
	std::vector<float>                      m_frameDeltas;
	uint64_t                                m_framePatchId = UINT64_MAX;
	uint32_t                                m_totalBones   = 0;
	bool                                    m_solveSubTick     = false;
	bool                                    m_solveLocalAiming = false;
	float                                   m_solveMaxDistSq   = 144.0f;
};

} // namespace mc::retained
