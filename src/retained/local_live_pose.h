// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "core/local_live_pose_iface.h"
#include "core/rw_types.h"

namespace mc::retained {

// Called by PedSkinBatcher on SimThread during origIdle() when the local player's skinned atomic is captured.
// Returns true iff this atomic is the registered primary local ped skeleton (<= kMaxLocalLiveBones, matching invBind).
bool RegisterLocalPedSkeleton(const void *clump, const rw::RpHAnimHierarchy *hier,
                              const rw::RwFrame *atomicFrame, const rw::RwMatrix *invBind,
                              uint32_t boneCount, bool localSpace, bool noMats, uint64_t frameId = 0u,
                              bool *outPromoted = nullptr);

// Called by MotionTracker on SimThread during origIdle() to reset, sample ped bones & record local attachment / vehicle motionIds.
void BeginLocalLiveMotionFrame(const rw::RwFrame *localVehRoot, const rw::RwFrame *localTrailerRoot = nullptr);
bool SampleLocalPedBonesForFrame(LocalBonePose *outBones, uint32_t &outCount, int32_t &outRHandIdx);
void RecordLocalAttachMotionId(uint32_t motionId, uint32_t boneIdx, const LocalBonePose *matchedBone = nullptr);
void RecordLocalWeaponMotionId(uint32_t motionId);
void RecordLocalVehicleMotionId(uint32_t motionId);
void RecordLocalTrailerMotionId(uint32_t motionId);
bool IsLocalVehicleMotionId(uint32_t motionId);

// Occupants (driver + passengers) and bed/roof surfers on localOrContactVeh (refreshed once per Sim frame).
void RefreshLocalVehOccupants(const rw::RwFrame *localVehRoot);
bool IsLocalVehOccupantRoot(const rw::RwFrame *root);
bool IsLocalVehOccupantPed(const void *ped);

} // namespace mc::retained
