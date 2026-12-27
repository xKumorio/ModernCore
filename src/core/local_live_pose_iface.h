// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

// Layer-0 POD contract for 100+ Hz local live pose queries and simulation publishes.
// Implemented in src/retained/local_live_pose.cpp; included by Layer-0/1 modules without depending on src/retained/.
namespace mc::retained {

constexpr uint32_t kMaxLocalLiveBones    = 64u;
constexpr uint32_t kMaxLocalMotionSlots  = 512u;
constexpr uint32_t kMaxLocalTrailerSlots = 256u;
constexpr uint32_t kMaxLocalAttachBones  = 12u;

struct LocalBonePose {
	float pos[3];
	float quat[4];
};

struct LiveRigidDelta {
	float pivot[3];     // captured anchor world position (P_0)
	float deltaPos[3];  // livePos - P_0
	float deltaQuat[4]; // Q_live * conj(Q_0)
};

struct LiveAttachBatch {
	uint32_t       boneCount;
	LiveRigidDelta deltas[kMaxLocalAttachBones];
	uint32_t       idCount;
	uint32_t       ids[kMaxLocalMotionSlots];
	uint8_t        groupOfId[kMaxLocalMotionSlots];
};

struct LocalLivePoseStats {
	uint32_t origSyncs          = 0;
	uint32_t subPublishes       = 0;
	uint32_t pedHits            = 0;
	uint32_t pedMisses          = 0;
	uint32_t vehHits            = 0;
	uint32_t vehSeqMisses       = 0;
	uint32_t vehSlotsMax        = 0;
	uint32_t weapHits           = 0;
	uint32_t weapSeqMisses      = 0;
	uint32_t weapSlotsMax       = 0;
	float    pedMaxJumpCm       = 0.0f;
	float    vehMaxJumpCm       = 0.0f;
	float    weapMaxJumpCm      = 0.0f;
	uint32_t pedPosRev          = 0;
	uint32_t pedJumpGe3cm       = 0;
	float    pedMaxBoneDeg      = 0.0f;
	uint32_t pedBoneRev         = 0;
	uint32_t pedBoneJumpGe8     = 0;
	uint32_t pedFlipSnaps       = 0;
	float    pedMaxStaleMs      = 0.0f;
	uint32_t pedExtrapCnt       = 0;
	uint32_t weapPosRev         = 0;
	float    weapMaxAngDeg      = 0.0f;
	float    weapHandMaxDriftCm = 0.0f;
	uint32_t vehPosRev          = 0;
	uint32_t vehAngRev          = 0;
	float    vehMaxAngDeg       = 0.0f;
};

// SimThread publish / handoff / lifecycle
void SyncLocalLivePoseFrameSeq(uint32_t frameSeq, int64_t overridePubQpc = 0, int64_t overridePeriodQpc = 0, bool forceSnap = false);
void PublishLocalLivePose(int64_t periodQpc, bool isSubtick, int64_t overridePubQpc = 0, bool isPreRender = false, bool forceSnap = false);
void PublishLocalVehPosePreRender(int64_t periodQpc, int64_t pubQpc, bool forceSnap = false);
void PublishLocalPedRootPreRender(int64_t periodQpc, int64_t pubQpc, bool forceSnap = false);
void SetLocalPreRenderRejected(bool rejected);
bool EvalLocalPedExitBoneDeltas(int64_t evalQpc, LiveRigidDelta *outDeltas, uint32_t maxBones, uint32_t &outCount);
void HandoffLocalLivePoseOnExit(int64_t evalQpc, uint32_t exitFrameSeq = 0u);
void DeactivateLocalLivePose();
void ResetLocalLivePose();

// RenderThread lock-free seqlock queries
bool HasLocalLivePose();
bool HasLocalLivePoseForFrame(uint32_t frameSeq);
bool IsLocalLivePosePendingExit();
void BeginRtLocalLivePoseFrame(int64_t evalQpc = 0, uint32_t frameSeq = 0u);
void LatchRtLocalLivePose(int64_t nowQpc);
bool RtVehicleHistoryReset(int64_t nowQpc, int64_t pubQpc);
bool ReadLocalPedLivePose(float *outBones3x4, uint32_t &outBoneCount, int64_t nowQpc);
bool ReadRtLocalPedRootPos(float outPos[3], int64_t nowQpc);
bool ReadRtLocalVehRootPos(float outPos[3], int64_t nowQpc);
bool ReadLocalAttachLiveDeltas(uint32_t frameSeq, LiveAttachBatch &outBatch, int64_t nowQpc);
bool ReadLocalVehicleLiveDelta(uint32_t frameSeq, uint32_t *outIds, uint32_t &outCount, LiveRigidDelta &outDelta, int64_t nowQpc);
bool ReadLocalVehicleLiveDeltaOnly(uint32_t frameSeq, LiveRigidDelta &outDelta, int64_t nowQpc);
bool ReadLocalTrailerLiveDelta(uint32_t frameSeq, uint32_t *outIds, uint32_t &outCount, LiveRigidDelta &outDelta, int64_t nowQpc);
bool EvalLocalVehLiveDeltaForPoint(uint32_t frameSeq, const float inPos[3], int64_t nowQpc, float outPos[3]);
bool MatchLocalPedSimPoint(const float worldPos[3], bool hasPrev, const float prevWorld[3], uint8_t &outBoneIdx);
bool MatchLocalVehPoint(const float worldPos[3]);
bool MatchLocalVehOccupantPoint(const float worldPos[3]);
const void *ResolveLocalOrSurfVehicle(const void *localPed, bool *outIsSurfing = nullptr);
const void *ResolveLinkedTrailerVehicle(const void *veh);
bool ReadLocalPedLiveBoneDeltaOnly(uint32_t frameSeq, uint32_t boneIdx, float outDeltaPos[3], int64_t nowQpc);
bool EvalLocalPedLiveDeltaForPoint(uint32_t frameSeq, uint32_t boneIdx, const float inPos[3], int64_t nowQpc, float outPos[3]);

void ResetLocalLivePoseStats();
LocalLivePoseStats ReadLocalLivePoseStats();

} // namespace mc::retained
