// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {
namespace {

// GTA:SA 1.0 US addresses
constexpr uintptr_t kIdleCallSite             = 0x0053ECBDu;
constexpr uintptr_t kGameProcessFn            = 0x0053BEE0u;
constexpr uintptr_t kTimerUpdateFn            = 0x00561B10u;
constexpr uintptr_t kSampMouseLockSite        = 0x0053F417u;
constexpr uintptr_t kSampKeyLockSite          = 0x00541DF5u;
constexpr uintptr_t kTheCameraObj             = 0x00B6F028u;
constexpr uintptr_t kCamGetFadeStatusFn       = 0x0050AE20u;
constexpr uintptr_t kMenuActiveAddr           = 0x00BA67A4u;
constexpr uintptr_t kGameStateAddr            = 0x00C8D4C0u;
constexpr uintptr_t kHwndAddr                 = 0x00C97C1Cu;
constexpr uintptr_t kPlayerInFocusAddr        = 0x00B7CD74u;
constexpr uintptr_t kPlayersArrayPedAddr      = 0x00B7CD98u;
constexpr uintptr_t kCodePauseAddr            = 0x00B7CB48u;
constexpr uintptr_t kUserPauseAddr            = 0x00B7CB49u;
constexpr uintptr_t kCutsceneProcAddr         = 0x00B5F852u;
constexpr uintptr_t kEnableReqListPurgeAddr   = 0x008E4CA4u;
constexpr uintptr_t kUpdateRwMatrix           = 0x00446F90u;
constexpr uintptr_t kUpdateRwFrame            = 0x00532B00u;
constexpr uintptr_t kUpdateRpHAnim            = 0x00532B20u;
constexpr uintptr_t kPedIkPitchForSlope       = 0x005FE0E0u;
constexpr uintptr_t kShoulderBoneRotation     = 0x005DF560u;
constexpr uintptr_t kPedIntelAfterPreRender   = 0x006019B0u;
constexpr uintptr_t kPedIntelGetTaskUseGun    = 0x00600F70u;
constexpr uintptr_t kPedIntelGetTaskSwim      = 0x00601070u;
constexpr uintptr_t kPedIntelGetTaskJetPack   = 0x00601110u;
constexpr uintptr_t kPedIntelGetTaskInAir     = 0x00601150u;
constexpr uintptr_t kTaskSwimApplyRollAndPitch = 0x0068A8E0u;
constexpr uintptr_t kPad0Addr                 = 0x00B73458u;
constexpr uintptr_t kTimerMsRatioAddr         = 0x00B7CB2Cu;
constexpr uintptr_t kTimerTimeScaleAddr       = 0x00B7CB64u;
constexpr uintptr_t kTimerTimeInMsPauseAddr   = 0x00B7CB7Cu;
constexpr uintptr_t kTimerTimeInMsNonClipAddr = 0x00B7CB80u;
constexpr uintptr_t kTimerTimeInMsAddr        = 0x00B7CB84u;
constexpr uintptr_t kTimerSkipProcessAddr     = 0x00B7CB89u;
constexpr uintptr_t kCallTimerUpdateVars      = 0x00561C58u;
constexpr uintptr_t kDuckProcessPedVtblSlot   = 0x00870BE0u;
constexpr uintptr_t kCallDuckedDuckJustDown   = 0x00687FFAu;
constexpr uintptr_t kCallDuckedGetSprint      = 0x00688009u;
constexpr uintptr_t kCallDuckedJumpJustDown   = 0x00688018u;
constexpr uintptr_t kCallUpdatePads           = 0x0053BEE6u;
constexpr uintptr_t kCallStreamingUpdate      = 0x0053BF0Bu;
constexpr uintptr_t kCallAudioZonesUpdate     = 0x0053BF7Du;
constexpr uintptr_t kCallSprite2dInitFrame    = 0x0053BFAEu;
constexpr uintptr_t kCallFontInitFrame        = 0x0053BFB3u;
constexpr uintptr_t kCallPathsStreamUpdate    = 0x0053BFD8u;
constexpr uintptr_t kCallSkidmarksUpdate      = 0x0053BFECu;
constexpr uintptr_t kCallPopUpdateA           = 0x0053C030u;
constexpr uintptr_t kCallPopUpdateB           = 0x0053C054u;
constexpr uintptr_t kCallGameProcessEvent     = 0x0053C077u;
constexpr uintptr_t kCallCloudsUpdate         = 0x0053C07Cu;
constexpr uintptr_t kCallMovingThingsUpdate   = 0x0053C081u;
constexpr uintptr_t kCallUserDisplayProcess   = 0x0053C08Bu;
constexpr uintptr_t kCallPostEffectsUpdate    = 0x0053C0D5u;
constexpr uintptr_t kCallTimeCycleUpdate      = 0x0053C0DAu;
constexpr uintptr_t kCallCoronasSunMoon       = 0x0053C136u;
constexpr uintptr_t kCallCoronasUpdate        = 0x0053C13Bu;
constexpr uintptr_t kCallPermShadowsUpdate    = 0x0053C140u;
constexpr uintptr_t kCallPlantMgrUpdate       = 0x0053C159u;
constexpr uintptr_t kCallCustBldRendUpdate    = 0x0053C15Eu;
constexpr uintptr_t kCallStencilShadowsProc   = 0x0053C1ABu;
constexpr uintptr_t kCallGenRandomCars        = 0x0053C1C1u;
constexpr uintptr_t kCallGenRoadBlocks        = 0x0053C1C6u;
constexpr uintptr_t kCallRemDistantCars       = 0x0053C1CBu;
constexpr uintptr_t kCallRemCarsPoolFull      = 0x0053C1D0u;
constexpr uintptr_t kCallFxUpdate             = 0x0053C1F0u;
constexpr uintptr_t kCallInteriorManUpdate    = 0x0053C20Bu;
constexpr uintptr_t kJmpPreRenderWater        = 0x0053C23Au;

} // namespace
} // namespace mc::sim
