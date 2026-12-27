// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "subtick_engine.h"
#include "renderer_opt.h"
#include "../core/debug_activity.h"
#include "subtick_policy.h"
#include "subtick_game_process_bypass.h"
#include "interop_chain.h"
#include "subtick_scroll.h"
#include "decoupled_loop.h"
#include "world_priority_budget.h"
#include "../core/config.h"
#include "../core/debug_session.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/client_site.h"
#include "../core/patch.h"
#include "../core/sentinel.h"
#include "../core/subtick_state.h"
#include "../core/rw_types.h"
#include "../core/samp_detect.h"
#include "../input/camera_1000hz.h"
#include "../input/cam_target_smooth_patch.h"
#include "../input/raw_input_thread.h"
#include "../core/local_live_pose_iface.h"

#include <algorithm>
#include <intrin.h>
#include <mmsystem.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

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

constexpr int64_t kMinSafeSimUs      = 1015;
constexpr int64_t kRenderHeadroomUs  = 350;
// 32 ms minimum crouch dwell (matches ModernTick v1.0.5: ~64 ms total bIsDucking lifetime with blend-in/out).
constexpr int64_t kDuckMinDwellUs    = 32000;
constexpr int64_t kVanillaTaskStepUs = 16667;
constexpr DWORD   kHiResTimerFlag    = 0x00000002u;

using IdleFn = void(__cdecl *)(void *); using VoidFn = void(__cdecl *)();
using TimerUpdateVarsFn = void(__cdecl *)(float); using VecBoolFn = uint8_t(__cdecl *)(const void *);
using TaskProcessPedFn = uint8_t(__thiscall *)(void *, void *); using PadBoolFn = uint8_t(__thiscall *)(void *);
using GetTaskUseGunFn = void *(__thiscall *)(void *); using CamGetFadeStatusFn = int(__thiscall *)(void *);
using BoolArgFn = void(__cdecl *)(uint8_t); using AudioZonesFn = void(__cdecl *)(uint32_t, float, float, float);
using PathsStreamFn = void(__thiscall *)(void *, uint8_t); using FxUpdateFn = void(__thiscall *)(void *, void *, float);
using ThisVoidFn = void(__thiscall *)(void *);
using NtSetTimerResFn = LONG(NTAPI *)(ULONG, BOOLEAN, PULONG);
using CreateWaitTimerExFn = HANDLE(WINAPI *)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);

struct Rel32Guard { uintptr_t site; uint8_t opcode; void *hookFn; uintptr_t origTarget; bool installed; };

int64_t         g_qpcFreq = 10000000LL;
HANDLE          g_waitTimer = nullptr;
bool            g_highResTimer = false, g_timerBoosted = false, g_ntTimerBoosted = false;
NtSetTimerResFn g_ntSetTimerRes = nullptr;
ULONG           g_actualTimerRes100ns = 10000;
bool            g_installed = false, g_idleHookInstalled = false, g_gpEventInstalled = false, g_duckVtblInstalled = false;
uintptr_t       g_duckOrigTarget = 0;

constexpr int   kMaxChain = 6;
constexpr int   kMaxRechains = 8;
IdleFn          g_idleChain[kMaxChain]{};
VoidFn          g_gpEventChain[kMaxChain]{};
int             g_idleChainLen = 0, g_gpEventChainLen = 0, g_idleRechainCount = 0, g_gpEventRechainCount = 0;

struct ChainWarnings {
	bool full = false;
	bool exhausted = false;
};
ChainWarnings g_idleWarnings, g_eventWarnings; // [SimThread]

void DescribeChainTarget(const void *fn, char *out, size_t cap)
{
	if (!out || !cap) return;
	out[0] = '\0';
	HMODULE mod = nullptr;
	if (fn && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                             reinterpret_cast<LPCSTR>(fn), &mod) && mod) {
		char path[MAX_PATH]{};
		const DWORD len = GetModuleFileNameA(mod, path, MAX_PATH);
		if (len && len < MAX_PATH) {
			const char *base = path;
			for (const char *p = path; *p; ++p)
				if (*p == '\\' || *p == '/') base = p + 1;
			_snprintf_s(out, cap, _TRUNCATE, "%s+0x%X", base,
			            static_cast<unsigned>(reinterpret_cast<uintptr_t>(fn) - reinterpret_cast<uintptr_t>(mod)));
			return;
		}
	}
	_snprintf_s(out, cap, _TRUNCATE, "%p", const_cast<void *>(fn));
}

void ReportChainRefusal(bool &reported, const char *name, uintptr_t site, uintptr_t cur, const char *reason)
{
	if (reported) return;
	reported = true;
	char target[160]{};
	DescribeChainTarget(reinterpret_cast<const void *>(cur), target, sizeof(target));
	LogWarn("SubtickEngine: %s %s at 0x%X, call target unchanged (%s)",
	        name, reason, static_cast<unsigned>(site), target);
}

int             g_inHookedIdle = 0, g_inGpEventGuard = 0, g_bypassedIdleFrames = 0;
void           *g_stockGameProcStub = nullptr; // [SimThread] W^X stub bypassing foreign 0x53BEE0 detours on renderless subticks
bool            g_loggedGameProcBypass = false; // [SimThread]
std::atomic<bool>    &g_subtickActive     = mc::SubtickFlags().active;
std::atomic<bool>    &g_subtickExiting    = mc::SubtickFlags().exiting;
std::atomic<bool>    &g_subtickDownsample = mc::SubtickFlags().downsample;
std::atomic<bool>     g_subtickClampDuck{ false }, g_inSimOnlyTick{ false };
uint32_t              g_lastActiveMode = 0;
ThisVoidFn            g_origIdleAudioService = nullptr; // [SimThread]
std::atomic<uint32_t> g_lastTargetSimHz{ 0u }, g_lastRenderSubmitHz{ 0u };
int64_t g_nextSimQpc = 0, g_nextRenderQpc = 0, g_lastTickQpc = 0, g_lastTimerUpdateQpc = 0, g_subtickPaceSleepQpc = 0;
int64_t g_lastVehSyncQpc = 0, g_lastFullIdleDurQpc = 0, g_emaSubDurQpc = 0, g_streamGraceUntilQpc = 0, g_lastPedPosQpc = 0, g_lastAudioServiceQpc = 0;
bool g_hasLastPedPos = false;
CpuBoundPedLatch g_cpuPedLatch{};
float g_lastPedPos[3] = {}; int32_t g_lastCurrArea = -1;
uint8_t g_heavySubProbe = 0u;
bool g_overduePlayerWindow = false; // [SimThread]
int g_simTicksSinceRender = 0;
float g_fxAccumDt = 0.0f;
double g_timerFracMs = 0.0, g_timerNonClipFracMs = 0.0, g_timerPauseFracMs = 0.0;
uint32_t g_lastPauseMs = 0;
bool g_hasLastPauseMs = false;

struct PlayerSyncSnapshot {
	bool    valid = false, isDucking = false, hasUseGunAnim = false;
	uint8_t combatKeys = 0;
	int16_t stickX = 0, stickY = 0;
	int8_t  activeSlot = -1;
	int32_t activeAmmo = 0;
};

int64_t            g_duckDwellUntilQpc = 0, g_duckCdLastQpc = 0;
bool               g_duckPendingDuck = false, g_duckPendingSprint = false, g_duckPendingJump = false;
PlayerSyncSnapshot g_lastSyncedSnap = {};

int64_t QpcNow() { LARGE_INTEGER li{}; QueryPerformanceCounter(&li); return li.QuadPart; }

void PacerWaitUntil(int64_t targetQpc)
{
	const int64_t now = QpcNow();
	if (now >= targetQpc) return;
	g_simInPaceSleep.store(true, std::memory_order_relaxed);
	const bool fineWake = g_highResTimer && (g_actualTimerRes100ns <= 6000u);
	const PacerWaitPlan plan = ComputePacerWaitPlan(targetQpc - now, g_qpcFreq, fineWake);
	if (g_waitTimer && plan.shouldSleep) {
		LARGE_INTEGER due{};
		due.QuadPart = -plan.sleep100ns;
		if (SetWaitableTimer(g_waitTimer, &due, 0, nullptr, nullptr, FALSE)) {
			for (;;) {
				const int64_t leftQpc = targetQpc - QpcNow();
				if (leftQpc <= plan.spinGuardQpc) break;
				const DWORD remMs = static_cast<DWORD>((leftQpc * 1000LL) / g_qpcFreq) + 10u;
				if (MsgWaitForMultipleObjects(1, &g_waitTimer, FALSE, remMs, QS_SENDMESSAGE) != WAIT_OBJECT_0 + 1)
					break;
				MSG msg{};
				PeekMessageA(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
			}
		}
	}
	while (QpcNow() < targetQpc)
		_mm_pause();
	const int64_t endQpc = QpcNow();
	if (endQpc > now) g_subtickPaceSleepQpc += (endQpc - now);
	g_simInPaceSleep.store(false, std::memory_order_relaxed);
}

inline uint8_t *GetLocalPlayerPed()
{
	const uint8_t idx = *reinterpret_cast<const uint8_t *>(kPlayerInFocusAddr);
	return (idx < 2u) ? *reinterpret_cast<uint8_t *const *>(kPlayersArrayPedAddr + static_cast<size_t>(idx) * 0x190u) : nullptr;
}

void ResetDuckLatch() { g_duckDwellUntilQpc = 0; g_duckPendingDuck = g_duckPendingSprint = g_duckPendingJump = false; }
void ResetTimerCarry() { g_timerFracMs = g_timerNonClipFracMs = g_timerPauseFracMs = 0.0; g_hasLastPauseMs = false; }

void ResetClocks(bool keepLatchedKeys = false)
{
	g_nextSimQpc = g_nextRenderQpc = g_lastTickQpc = g_emaSubDurQpc = g_lastAudioServiceQpc = 0;
	g_simTicksSinceRender = 0; g_heavySubProbe = 0u;
	g_overduePlayerWindow = false;
	ResetTimerCarry(); ResetDuckLatch();
	g_duckCdLastQpc = 0; g_fxAccumDt = 0.0f; g_lastSyncedSnap.valid = false; SubtickScrollReset(keepLatchedKeys); SubtickGpEventReset();
}

uintptr_t ReadRel32Target(uintptr_t site, uint8_t expectedOp)
{
	__try {
		const auto *p = reinterpret_cast<const uint8_t *>(site);
		if (p[0] != expectedOp) return 0;
		int32_t rel = 0;
		memcpy(&rel, p + 1, 4);
		return site + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return 0;
	}
}

struct VehicleStreamingStep {
	VoidFn advance = nullptr;
	const int32_t *pending = nullptr;
	const uint8_t *disabled = nullptr, *scene = nullptr, *draining = nullptr;
	bool driving = false, handoff = false;
	bool observe = false, forwarded = false, reported = false;
	bool CanAdvance() const { return advance && (!observe || forwarded); }
};
VehicleStreamingStep g_streamStep; // [SimThread]

template <typename Match>
bool MatchesStreamingLoader(const EnvInfo &env, Match match)
{
	if (!env.isGta10US || !env.hasArizona || env.hasAmazing) return false;
	constexpr uintptr_t original = gta::kStreamingUpdate;
	constexpr uint8_t count[] = {0xA1, 0xB8, 0x4C, 0x8E, 0x00, 0xA3, 0xBC, 0x29, 0xB7, 0x00};
	constexpr uint8_t call[] = {0xE8, 0xA0, 0xFB, 0xFF, 0xFF, 0x8D, 0x44, 0x24, 0x04};
	constexpr uint8_t entry[] = {0xE9, 0xFB, 0x8C, 0x15, 0x01};
	constexpr uint8_t body[] = {0xA0, 0x58, 0x4A, 0x8E, 0x00, 0x84, 0xC0, 0x74, 0x09};
	// FLA relocates the first five bytes. Verify the same counter independently in LoadAllRequestedModels.
	constexpr uint8_t jump[] = {0xE9};
	constexpr uint8_t resume[] = {0xA3, 0xBC, 0x29, 0xB7, 0x00, 0xA0, 0x49, 0xCB, 0xB7, 0x00};
	constexpr uint8_t queue[] = {0xA1, 0xB8, 0x4C, 0x8E, 0x00, 0x03, 0xC0, 0x83, 0xF8, 0x0A};
	const bool counter = match(original, count) ||
	                     (env.hasFLA && match(original, jump) && match(original + 5, resume) &&
	                      match(gta::kLoadAllCountRead, queue));
	return counter && match(gta::kLoadRequestedCall, call) &&
	       match(gta::kLoadRequestedModels, entry) && match(gta::kRequestedModelsBody, body);
}

template <typename Match>
bool MatchesStreamingStep(const EnvInfo &env, uintptr_t original, Match match)
{
	return original == gta::kStreamingUpdate && MatchesStreamingLoader(env, match);
}

void __cdecl GuardStreamingUpdate();
template <size_t Idx> void __cdecl GuardVoid();
uint8_t __cdecl GuardPlantMgrUpdate(const void *pos);
uint8_t __cdecl GuardStencilShadowsProc(const void *pos);
void __cdecl HookedTimerUpdateVariables(float timeElapsed);
uint8_t __fastcall HookedDuckedDuckJustDown(void *pad, void *);
uint8_t __fastcall HookedDuckedGetSprint(void *pad, void *);
uint8_t __fastcall HookedDuckedJumpJustDown(void *pad, void *);
void __cdecl GuardAudioZones(uint32_t force, float x, float y, float z);
void __fastcall GuardPathsStream(void *self, void *, uint8_t force);
template <size_t Idx> void __cdecl GuardBoolArg(uint8_t flag);
void __fastcall GuardFxUpdate(void *self, void *, void *rwCam, float dt);
void __fastcall GuardInteriorMan(void *self, void *);
void __cdecl GuardPreRenderWater();
void __cdecl GuardGameProcessEvent();
void __cdecl HookedUpdatePads();
void __cdecl HookedIdle(void *param);
bool InstallIdleHook(uintptr_t site = kIdleCallSite);
bool InstallGpEventGuard(uintptr_t site = kCallGameProcessEvent);

Rel32Guard g_guards[] = {
	{ kCallSkidmarksUpdate,    0xE8, reinterpret_cast<void *>(&GuardVoid<0>),               0, false },
	{ kCallCoronasSunMoon,     0xE8, reinterpret_cast<void *>(&GuardVoid<1>),               0, false },
	{ kCallCoronasUpdate,      0xE8, reinterpret_cast<void *>(&GuardVoid<2>),               0, false },
	{ kCallPlantMgrUpdate,     0xE8, reinterpret_cast<void *>(&GuardPlantMgrUpdate),        0, false },
	{ kCallStencilShadowsProc, 0xE8, reinterpret_cast<void *>(&GuardStencilShadowsProc),    0, false },
	{ kJmpPreRenderWater,      0xE9, reinterpret_cast<void *>(&GuardPreRenderWater),        0, false },
	{ kCallTimerUpdateVars,    0xE8, reinterpret_cast<void *>(&HookedTimerUpdateVariables), 0, false },
	{ kCallDuckedDuckJustDown, 0xE8, reinterpret_cast<void *>(&HookedDuckedDuckJustDown),   0, false },
	{ kCallDuckedGetSprint,    0xE8, reinterpret_cast<void *>(&HookedDuckedGetSprint),      0, false },
	{ kCallDuckedJumpJustDown, 0xE8, reinterpret_cast<void *>(&HookedDuckedJumpJustDown),   0, false },
	{ kCallSprite2dInitFrame,  0xE8, reinterpret_cast<void *>(&GuardVoid<10>),              0, false },
	{ kCallFontInitFrame,      0xE8, reinterpret_cast<void *>(&GuardVoid<11>),              0, false },
	// Heavyweight non-local-player CGame::Process subsystems skipped on g_inSimOnlyTick:
	{ kCallStreamingUpdate,    0xE8, reinterpret_cast<void *>(&GuardStreamingUpdate),       0, false },
	{ kCallAudioZonesUpdate,   0xE8, reinterpret_cast<void *>(&GuardAudioZones),            0, false },
	{ kCallPathsStreamUpdate,  0xE8, reinterpret_cast<void *>(&GuardPathsStream),           0, false },
	{ kCallPopUpdateA,         0xE8, reinterpret_cast<void *>(&GuardBoolArg<15>),           0, false },
	{ kCallPopUpdateB,         0xE8, reinterpret_cast<void *>(&GuardBoolArg<16>),           0, false },
	{ kCallCloudsUpdate,       0xE8, reinterpret_cast<void *>(&GuardVoid<17>),              0, false },
	{ kCallMovingThingsUpdate, 0xE8, reinterpret_cast<void *>(&GuardVoid<18>),              0, false },
	{ kCallUserDisplayProcess, 0xE8, reinterpret_cast<void *>(&GuardVoid<19>),              0, false },
	{ kCallPostEffectsUpdate,  0xE8, reinterpret_cast<void *>(&GuardVoid<20>),              0, false },
	{ kCallTimeCycleUpdate,    0xE8, reinterpret_cast<void *>(&GuardVoid<21>),              0, false },
	{ kCallPermShadowsUpdate,  0xE8, reinterpret_cast<void *>(&GuardVoid<22>),              0, false },
	{ kCallCustBldRendUpdate,  0xE8, reinterpret_cast<void *>(&GuardVoid<23>),              0, false },
	{ kCallGenRandomCars,      0xE8, reinterpret_cast<void *>(&GuardVoid<24>),              0, false },
	{ kCallGenRoadBlocks,      0xE8, reinterpret_cast<void *>(&GuardVoid<25>),              0, false },
	{ kCallRemDistantCars,     0xE8, reinterpret_cast<void *>(&GuardVoid<26>),              0, false },
	{ kCallRemCarsPoolFull,    0xE8, reinterpret_cast<void *>(&GuardVoid<27>),              0, false },
	{ kCallFxUpdate,           0xE8, reinterpret_cast<void *>(&GuardFxUpdate),              0, false },
	{ kCallInteriorManUpdate,  0xE8, reinterpret_cast<void *>(&GuardInteriorMan),           0, false },
	{ kCallUpdatePads,         0xE8, reinterpret_cast<void *>(&HookedUpdatePads),           0, false },
};

// The Arizona building pipeline calls the saved ConstructRenderList through a module-local slot.
template <typename Read>
bool MatchesRenderListCall(const uint8_t (&site)[10], uintptr_t client, uintptr_t end, Read read)
{
	constexpr uint8_t preRender[] = {0xE8, 0x0D, 0x4F, 0x01, 0x00};
	if (site[0] != 0xE8 || memcmp(site + 5, preRender, sizeof(preRender))) return false;
	const auto word = [](const uint8_t *at) {
		uint32_t value;
		memcpy(&value, at, sizeof(value));
		return value;
	};
	const auto target = gta::kIdleConstructRenderCall + 5u + word(site + 1);
	if (target == gta::kConstructRenderList) return true;
	uint8_t code[32]{};
	if (!client || end <= client || target < client || target >= end || end - target < sizeof(code) ||
	    !read(reinterpret_cast<const void *>(target), code, sizeof(code))) return false;
	constexpr uint8_t load[] = {0x00, 0x56, 0x8B, 0x35};
	constexpr uint8_t test[] = {0x84, 0xC0, 0x74, 0x05, 0xE8};
	constexpr uint8_t dispatch[] = {0xFF, 0xD6, 0x5E, 0xC3};
	if (code[0] != 0xA0 || code[5] != 0xC6 || code[6] != 0x05 || word(code + 1) != word(code + 7) ||
	    memcmp(code + 11, load, sizeof(load)) || memcmp(code + 19, test, sizeof(test)) ||
	    memcmp(code + 28, dispatch, sizeof(dispatch))) return false;
	const auto flag = word(code + 1), slot = word(code + 15), prepare = target + 28u + word(code + 24);
	uintptr_t original = 0;
	return flag >= client && flag < end && prepare >= client && prepare < end &&
	       slot >= client && slot < end && end - slot >= sizeof(original) &&
	       read(reinterpret_cast<const void *>(slot), &original, sizeof(original)) &&
	       original == gta::kConstructRenderList;
}

// Arizona R3 invokes the same 038B descriptor from both the generic and object-specific paths.
template <typename Read>
bool MatchesSectorHandoff(uintptr_t base, uintptr_t end, Read read, uintptr_t client = 0, uintptr_t clientEnd = 0)
{
	if (!base || end <= base || end - base < 0xEC52Au) return false;
	uint8_t world[10]{};
	constexpr uint8_t drain[] = {0xE8, 0xF0, 0xDB, 0x0D, 0x00, 0x6A, 0x00, 0xE8, 0x29, 0xAC, 0xF8, 0xFF};
	const auto matches = [&](uintptr_t at, const auto &signature) {
		uint8_t bytes[sizeof(signature)]{};
		return read(reinterpret_cast<const void *>(at), bytes, sizeof(bytes)) &&
		       memcmp(bytes, signature, sizeof(bytes)) == 0;
	};
	const auto descriptor = base + 0xEC528u;
	constexpr uint8_t opcode[] = {0x8B, 0x03};
	if (!read(reinterpret_cast<const void *>(gta::kIdleConstructRenderCall), world, sizeof(world)) ||
	    !MatchesRenderListCall(world, client, clientEnd, read) || !matches(gta::kScriptLoadAllModels, drain) ||
	    !matches(descriptor, opcode)) return false;
	for (uintptr_t offset : {0xA0250u, 0xA0B00u}) {
		uint8_t code[10]{};
		if (!read(reinterpret_cast<const void *>(base + offset), code, sizeof(code))) return false;
		uint32_t operand = 0, relative = 0;
		memcpy(&operand, code + 1, 4);
		memcpy(&relative, code + 6, 4);
		if (code[0] != 0x68 || operand != descriptor || code[5] != 0xE8 ||
		    offset + 10u + relative != 0xB1A80u) return false;
	}
	return true;
}

void RunVehicleIdle(IdleFn idle, void *param, void(__cdecl *request)(int, int))
{
	SectorHandoff batch;
	g_sectorHandoff = &batch;
	__try {
		idle(param);
	} __finally {
		g_sectorHandoff = nullptr;
	}
	batch.Flush(request);
}

// Only a load called inside this thread's original full update proves that a client wrapper delegates.
thread_local bool *g_observedStreamLoad = nullptr;

void InvokeStreamLoad(VoidFn load)
{
	if (g_observedStreamLoad) *g_observedStreamLoad = true;
	load();
}

void __cdecl ObserveStreamLoad()
{
	InvokeStreamLoad(reinterpret_cast<VoidFn>(gta::kLoadRequestedModels));
}

bool SetStreamObserver(bool enable)
{
	constexpr uintptr_t site = gta::kLoadRequestedCall;
	static_assert(((site + 1) & 3u) == 0);
	const auto observer = reinterpret_cast<uintptr_t>(&ObserveStreamLoad);
	const auto from = enable ? gta::kLoadRequestedModels : observer;
	const auto to = enable ? observer : gta::kLoadRequestedModels;
	if (ReadRel32Target(site, 0xE8) != from) return false;
	const uint32_t expected = from - (site + 5);
	const uint32_t replacement = to - (site + 5);
	return PatchBytes(site + 1, &expected, &replacement, sizeof(expected));
}

void ForwardStreamUpdate(VehicleStreamingStep &s, VoidFn update)
{
	if (!s.observe || g_observedStreamLoad) {
		update();
		return;
	}
	bool called = false;
	g_observedStreamLoad = &called;
	__try {
		update();
	} __finally {
		g_observedStreamLoad = nullptr;
	}
	s.forwarded = called;
	if (called && !s.reported) {
		s.reported = true;
		LogInfo("SubtickEngine: Arizona original update reached native loader (step=1, only between full ticks)");
	}
}

template <typename Match, typename Observe>
VehicleStreamingStep PlanVehicleStream(const EnvInfo &env, uintptr_t target, bool sector, Match match, Observe observe)
{
	if (!env.isGta10US || !env.hasArizona || env.hasAmazing) return {};
	VehicleStreamingStep s{nullptr, reinterpret_cast<const int32_t *>(gta::kNumModelsRequested),
	                       reinterpret_cast<const uint8_t *>(gta::kStreamingDisabled),
	                       reinterpret_cast<const uint8_t *>(gta::kStreamingScene),
	                       reinterpret_cast<const uint8_t *>(gta::kStreamingLoadAll)};
	// Deferring ordinary requests needs neither a second update nor the address of the outer callback.
	s.handoff = sector;
	if (!target) return s;
	if (!MatchesStreamingStep(env, target, match)) {
		if (target == gta::kStreamingUpdate || !MatchesStreamingLoader(env, match) || !observe()) return s;
		s.observe = true;
	}
	s.advance = reinterpret_cast<VoidFn>(gta::kLoadRequestedModels);
	return s;
}

bool VehicleStreamingRate(uint32_t worldHz, uint32_t localHz)
{
	return worldHz && worldHz <= localHz;
}

bool CanBatchVehicleRequests(const VehicleStreamingStep &s, bool eligible)
{
	return eligible && s.handoff && !*s.disabled && !*s.scene && !*s.draining;
}

void RunWorldIdle(IdleFn idle, void *param, bool eligible)
{
	// A full tick skipped by another client must not leave the previous tick's proof active.
	g_streamStep.forwarded = false;
	if (CanBatchVehicleRequests(g_streamStep, eligible))
		RunVehicleIdle(idle, param, reinterpret_cast<void(__cdecl *)(int, int)>(gta::kRequestModel));
	else
		idle(param);
}

void BindVehicleStreamingStep()
{
	g_streamStep = {};
	const auto &env = SentinelEnv();
	if (!env.isGta10US || !env.hasArizona || env.hasAmazing) return;
	uintptr_t mismatch = 0;
	const auto match = [&](uintptr_t at, const auto &signature) {
		uint8_t bytes[sizeof(signature)]{};
		if (IsExecutableCodeAddr(at) && SafeReadBytes(reinterpret_cast<const void *>(at), bytes, sizeof(bytes)) &&
		    !memcmp(bytes, signature, sizeof(bytes))) return true;
		mismatch = at;
		return false;
	};
	uintptr_t base = 0, end = 0, client = 0, clientEnd = 0;
	GetModuleImageRange(GetModuleHandleW(L"arizona.asi"), client, clientEnd);
	const bool ranges = IsReadableRange(reinterpret_cast<const void *>(gta::kStreamingDisabled), 1) &&
	                    IsReadableRange(reinterpret_cast<const void *>(gta::kStreamingScene), 1) &&
	                    IsReadableRange(reinterpret_cast<const void *>(gta::kStreamingLoadAll), 1) &&
	                    IsReadableRange(reinterpret_cast<const void *>(gta::kNumModelsRequested), sizeof(int32_t));
	if (!ranges) {
		LogInfo("SubtickEngine: unavailable Arizona streaming state");
		return;
	}
	const bool sector = GetModuleImageRange(GetModuleHandleW(L"samp.dll"), base, end) &&
	                    MatchesSectorHandoff(base, end, SafeReadBytes, client, clientEnd) &&
	                    ValidateJumpChainExecutable(reinterpret_cast<void *>(gta::kRequestModel));
	const uintptr_t target = g_guards[12].installed ? g_guards[12].origTarget : 0;
	const bool valid = target && IsExecutableCodeAddr(target) &&
	                   ValidateJumpChainExecutable(reinterpret_cast<void *>(gta::kStreamingUpdate));
	g_streamStep = PlanVehicleStream(env, valid ? target : 0, sector, match, [] { return SetStreamObserver(true); });
	char site[96]{};
	DescribeClientSite(target, site, sizeof(site));
	LogInfo("SubtickEngine: Arizona vehicle streaming step=%d sectorHandoff=%d observe=%d valid=%d target=%s probeRva=0x%X",
	        g_streamStep.CanAdvance(), g_streamStep.handoff, g_streamStep.observe, valid, site,
	        !g_streamStep.advance && mismatch ? static_cast<unsigned>(mismatch - 0x400000u) : 0u);
}

void __cdecl GuardStreamingUpdate()
{
	if (!g_inSimOnlyTick.load(std::memory_order_relaxed)) {
		if (auto fn = reinterpret_cast<VoidFn>(g_guards[12].origTarget)) ForwardStreamUpdate(g_streamStep, fn);
		return;
	}
	// At 20/100 Hz four opportunities to start queued reads precede the next full world scan.
	const auto &s = g_streamStep;
	if (!s.driving || !s.CanAdvance() || *s.disabled || *s.scene || *s.draining || *s.pending <= 0) return;
	const int64_t start = StartDebugTimer();
	s.advance();
	if (start) {
		auto &stats = g_tickTimers.sectors;
		++stats.steps;
		stats.stepUs += static_cast<uint32_t>((QpcNow() - start) * 1000000LL / g_qpcFreq);
	}
}

template <size_t Idx> void __cdecl GuardVoid() { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return; if (auto f = reinterpret_cast<VoidFn>(g_guards[Idx].origTarget)) f(); }
uint8_t *GetLocalOrContactVeh(uint8_t *p);
bool HasLocalPedSwimTask();
struct PreRenderSlopeBackup { bool applied = false; uint8_t *ped = nullptr; float ikFloats[4]{}; };
void SyncLocalRootsPreRender(bool hasVeh, bool syncPed, bool dirtyVehOnly, PreRenderSlopeBackup *slopeBackup = nullptr);
void RestorePreRenderSlopePitch(const PreRenderSlopeBackup &b);
void __cdecl GuardPreRenderWater()
{
	if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return;
	if (auto f = reinterpret_cast<VoidFn>(g_guards[5].origTarget)) f();
	// Publish camera, local/contact veh & ped root at the exact same (pubQpc, perQpc) before Scene3D; skip ped while swimming.
	const uint32_t tSimHz = g_lastTargetSimHz.load(std::memory_order_relaxed);
	// Keep publishing during the exit origIdle(N) so frame N-1 never starves for 20-40ms before Present(N);
	// only skip if a prior exit frameSeq is still pending on RenderThread (blocks immediate N->N+1 race).
	if (g_subtickActive.load(std::memory_order_relaxed) && !g_subtickDownsample.load(std::memory_order_relaxed) && tSimHz > 0u &&
	    mc::retained::HasLocalLivePose() && !mc::retained::IsLocalLivePosePendingExit()) {
		const int64_t per = (std::max)((g_qpcFreq * kMinSafeSimUs) / 1000000LL, g_qpcFreq / static_cast<int64_t>(tSimHz));
		const int64_t preT0 = QpcNow();
		const bool hasVeh = (GetLocalOrContactVeh(GetLocalPlayerPed()) != nullptr);
		const bool isSwim = HasLocalPedSwimTask();
		PreRenderSlopeBackup slopeBak{};
		SyncLocalRootsPreRender(hasVeh, !isSwim, false, &slopeBak);
		auto &cam = mc::input::Camera1000Hz::Instance();
		cam.PublishSubtickCamera(per, true);
		const int64_t camPub = cam.LastSubAcceptedPublishQpc(), camPer = cam.LastSubAcceptedPeriodQpc();
		const bool camAccepted = (camPub >= preT0 && camPer > 0), camSnap = cam.LastSubSnapped();
		mc::retained::SetLocalPreRenderRejected(!camAccepted);
		if (camAccepted) {
			if (hasVeh) mc::retained::PublishLocalVehPosePreRender(camPer, camPub, camSnap);
			if (!isSwim) mc::retained::PublishLocalPedRootPreRender(camPer, camPub, camSnap);
		}
		if (slopeBak.applied) RestorePreRenderSlopePitch(slopeBak);
		if (hasVeh) SyncLocalRootsPreRender(true, false, true); // re-dirty root so CAutomobile::PreRender doors/wheels sync
	}
}
template <size_t Idx> void __cdecl GuardBoolArg(uint8_t flag) { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return; if (auto f = reinterpret_cast<BoolArgFn>(g_guards[Idx].origTarget)) f(flag); }
uint8_t __cdecl GuardPlantMgrUpdate(const void *p)     { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return 1; auto f = reinterpret_cast<VecBoolFn>(g_guards[3].origTarget); return f ? f(p) : 1; }
uint8_t __cdecl GuardStencilShadowsProc(const void *p) { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return 0; auto f = reinterpret_cast<VecBoolFn>(g_guards[4].origTarget); return f ? f(p) : 0; }
void __cdecl GuardAudioZones(uint32_t force, float x, float y, float z) { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return; if (auto f = reinterpret_cast<AudioZonesFn>(g_guards[13].origTarget)) f(force, x, y, z); }
void __fastcall GuardPathsStream(void *self, void *, uint8_t force) { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return; if (auto f = reinterpret_cast<PathsStreamFn>(g_guards[14].origTarget)) f(self, force); }
void __fastcall GuardInteriorMan(void *self, void *) { if (g_inSimOnlyTick.load(std::memory_order_relaxed)) return; if (auto f = reinterpret_cast<ThisVoidFn>(g_guards[29].origTarget)) f(self); }
void __fastcall GuardFxUpdate(void *self, void *, void *rwCam, float dt)
{
	if (g_inSimOnlyTick.load(std::memory_order_relaxed)) {
		g_fxAccumDt = (std::min)(0.1f, g_fxAccumDt + ((dt > 0.0f && dt < 0.1f) ? dt : 0.0f));
		if (rwCam) reinterpret_cast<void(__thiscall *)(void *, void *)>(0x004A9140u)(reinterpret_cast<void *>(0x00A9AE80u), rwCam);
		return;
	}
	const float totalDt = dt + g_fxAccumDt;
	g_fxAccumDt = 0.0f;
	if (auto f = reinterpret_cast<FxUpdateFn>(g_guards[28].origTarget))
		f(self, rwCam, totalDt);
}

void __cdecl GuardGameProcessEvent()
{
	const int depth = g_inGpEventGuard++;
	if (depth > 0) {
		if (g_manualTrace.load(std::memory_order_relaxed)) ++g_tickTimers.event.nested;
		const int idx = (depth < g_gpEventChainLen) ? depth : (g_gpEventChainLen - 1);
		if (idx >= 0 && g_gpEventChain[idx]) g_gpEventChain[idx]();
		--g_inGpEventGuard;
		return;
	}
	const DebugTimer timer{TickActivity::GameEvent};
	const bool simOnly = g_inSimOnlyTick.load(std::memory_order_relaxed);
	if (timer.start && simOnly) ++g_tickTimers.event.simOnly;
	SubtickGpEventInvoke((g_gpEventChainLen > 0) ? g_gpEventChain[0] : nullptr, simOnly);
	--g_inGpEventGuard;
}
void __cdecl HookedUpdatePads()
{
	const DebugTimer timer{TickActivity::Pads};
	SubtickScrollBeforeUpdatePads();
	if (auto f = reinterpret_cast<VoidFn>(g_guards[30].origTarget)) f();
	SubtickScrollAfterUpdatePads(g_inSimOnlyTick.load(std::memory_order_relaxed), g_lastRenderSubmitHz.load(std::memory_order_relaxed));
}

void __cdecl HookedTimerUpdateVariables(float timeElapsed)
{
	auto origFn = reinterpret_cast<TimerUpdateVarsFn>(g_guards[6].origTarget);
	if (!origFn) return;
	int gameState = 0;
	__try { gameState = *reinterpret_cast<const int *>(kGameStateAddr); } __except (EXCEPTION_EXECUTE_HANDLER) {}
	if (gameState == 9 && g_inHookedIdle == 0 && (g_idleRechainCount < kMaxRechains || !g_idleWarnings.exhausted)) {
		if (++g_bypassedIdleFrames >= 5) {
			g_bypassedIdleFrames = 0;
			if (g_idleRechainCount < kMaxRechains) {
				++g_idleRechainCount;
				InstallIdleHook();
			} else {
				const uintptr_t cur = ReadRel32Target(kIdleCallSite, 0xE8u);
				if (cur && cur != reinterpret_cast<uintptr_t>(&HookedIdle))
					ReportChainRefusal(g_idleWarnings.exhausted, "idle", kIdleCallSite, cur, "rechain limit reached");
			}
		}
	} else { g_bypassedIdleFrames = 0; }
	g_lastTimerUpdateQpc = QpcNow();
	if (!g_subtickActive.load(std::memory_order_relaxed) || !(timeElapsed > 0.0f)) { ResetTimerCarry(); origFn(timeElapsed); return; }
	uint32_t prevMs = 0, prevNC = 0, msRatio = 0;
	__try {
		prevMs = *reinterpret_cast<const uint32_t *>(kTimerTimeInMsAddr);
		prevNC = *reinterpret_cast<const uint32_t *>(kTimerTimeInMsNonClipAddr);
		msRatio = *reinterpret_cast<const uint32_t *>(kTimerMsRatioAddr);
	} __except (EXCEPTION_EXECUTE_HANDLER) { origFn(timeElapsed); return; }
	origFn(timeElapsed);
	if (msRatio == 0u) return;

	__try {
		const bool paused = (*reinterpret_cast<const uint8_t *>(kUserPauseAddr) != 0) ||
		                    (*reinterpret_cast<const uint8_t *>(kCodePauseAddr) != 0);
		double dtMs = static_cast<double>(timeElapsed) / static_cast<double>(msRatio);
		if (dtMs > 300.0) dtMs = 300.0;
		const float rawScale = *reinterpret_cast<const float *>(kTimerTimeScaleAddr);
		const double timeScale = (rawScale > 0.0f && rawScale <= 4.0f) ? static_cast<double>(rawScale) : 1.0;

		if (!paused) {
			const uint32_t curMs = *reinterpret_cast<const uint32_t *>(kTimerTimeInMsAddr);
			const uint32_t addMs = curMs - prevMs;
			if (addMs <= 300u) {
				g_timerFracMs += dtMs * timeScale - static_cast<double>(addMs);
				if (g_timerFracMs >= 1.0) {
					const uint32_t c = static_cast<uint32_t>(g_timerFracMs);
					g_timerFracMs -= static_cast<double>(c);
					*reinterpret_cast<uint32_t *>(kTimerTimeInMsAddr) = curMs + c;
				}
				if (g_timerFracMs < -2.0 || g_timerFracMs > 10.0) g_timerFracMs = 0.0;
			}

			uint32_t curNC = *reinterpret_cast<const uint32_t *>(kTimerTimeInMsNonClipAddr);
			const uint32_t addNC = curNC - prevNC;
			if (addNC <= 300u) {
				g_timerNonClipFracMs += dtMs - static_cast<double>(addNC);
				if (g_timerNonClipFracMs >= 1.0) {
					const uint32_t c = static_cast<uint32_t>(g_timerNonClipFracMs);
					g_timerNonClipFracMs -= static_cast<double>(c);
					curNC += c;
					*reinterpret_cast<uint32_t *>(kTimerTimeInMsNonClipAddr) = curNC;
				}
				if (g_timerNonClipFracMs < -2.0 || g_timerNonClipFracMs > 10.0) g_timerNonClipFracMs = 0.0;
			}
			if (curNC == prevNC) {
				*reinterpret_cast<uint32_t *>(kTimerTimeInMsNonClipAddr) = prevNC + 1u;
				g_timerNonClipFracMs -= 1.0;
			}
		}

		const uint32_t curP = *reinterpret_cast<const uint32_t *>(kTimerTimeInMsPauseAddr);
		if (g_hasLastPauseMs) {
			const uint32_t addP = curP - g_lastPauseMs;
			if (addP <= 300u) {
				g_timerPauseFracMs += dtMs - static_cast<double>(addP);
				if (g_timerPauseFracMs >= 1.0) {
					const uint32_t c = static_cast<uint32_t>(g_timerPauseFracMs);
					g_timerPauseFracMs -= static_cast<double>(c);
					*reinterpret_cast<uint32_t *>(kTimerTimeInMsPauseAddr) = curP + c;
					g_lastPauseMs = curP + c;
				} else {
					g_lastPauseMs = curP;
				}
				if (g_timerPauseFracMs < -2.0 || g_timerPauseFracMs > 10.0) g_timerPauseFracMs = 0.0;
			} else {
				g_lastPauseMs = curP;
			}
		} else {
			g_lastPauseMs = curP;
			g_hasLastPauseMs = true;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

void PrepareDuckProcessPed(void *task, void *ped)
{
	__try {
		if (!task || !ped || ped != static_cast<void *>(GetLocalPlayerPed())) return;
		const auto *p = static_cast<const uint8_t *>(ped);
		if (!(*reinterpret_cast<const float *>(p + 0x540) >= 1.0f)) return;
		auto *t = static_cast<uint8_t *>(task);
		const auto *moveAnim = *reinterpret_cast<const uint8_t *const *>(t + 0x14);
		const bool isRolling = (moveAnim && reinterpret_cast<uintptr_t>(moveAnim) >= 0x10000u) &&
		                       ((*reinterpret_cast<const uint16_t *>(moveAnim + 0x2C) == 0x39u) ||
		                        (*reinterpret_cast<const uint16_t *>(moveAnim + 0x2C) == 0x3Bu));
		if (isRolling) ResetDuckLatch();
		if (t[0x18]) { ResetDuckLatch(); return; }
		const int64_t now = QpcNow();
		if (t[0x1A]) {
			g_duckDwellUntilQpc = now + (g_qpcFreq * kDuckMinDwellUs) / 1000000LL;
			g_duckPendingDuck = g_duckPendingSprint = g_duckPendingJump = false;
			g_duckCdLastQpc = now;
			return;
		}
		if (t[0x19]) { ResetDuckLatch(); return; }
		if (t[0x1B]) { g_duckCdLastQpc = now; return; }
		// CTaskSimpleDuck::ProcessPed (0x6945DE) uses signed post-decrement: if (m_CountDownFrames-- == 0 && MakeAbortable(ped)).
		// When rolling, MakeAbortable returns false so 0 wraps to -1 (0xFF); never throttle negative values at 60 Hz (4.22s freeze!),
		// instead hold at 0 so MakeAbortable retries immediately the moment the roll animation finishes.
		const int8_t cd = static_cast<int8_t>(t[0x25]);
		if (cd <= 0) {
			if (cd < 0) t[0x25] = 0u;
			g_duckCdLastQpc = now;
			return;
		}
		const int64_t step = (g_qpcFreq * kVanillaTaskStepUs) / 1000000LL;
		if (g_duckCdLastQpc == 0) g_duckCdLastQpc = now;
		const int64_t el = now - g_duckCdLastQpc;
		if (el < step) {
			if (cd < 16) t[0x25] = static_cast<uint8_t>(cd + 1);
		} else {
			g_duckCdLastQpc = (el > step * 3) ? now : (g_duckCdLastQpc + step);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {}
}

uint8_t __fastcall HookedDuckProcessPed(void *task, void *, void *ped)
{
	if (g_subtickClampDuck.load(std::memory_order_relaxed)) PrepareDuckProcessPed(task, ped);
	auto fn = reinterpret_cast<TaskProcessPedFn>(g_duckOrigTarget);
	return fn ? fn(task, ped) : 1u;
}

uint8_t HandleDuckedStandup(void *pad, int idx, bool &pending)
{
	auto orig = reinterpret_cast<PadBoolFn>(g_guards[idx].origTarget);
	const uint8_t pressed = orig ? orig(pad) : 0u;
	if (!g_subtickClampDuck.load(std::memory_order_relaxed) || pad != reinterpret_cast<void *>(kPad0Addr)) return pressed;
	if (g_duckDwellUntilQpc > 0) {
		if (QpcNow() < g_duckDwellUntilQpc) {
			if (pressed) pending = true;
			return 0u;
		}
		g_duckDwellUntilQpc = 0;
	}
	if (pending) { ResetDuckLatch(); return 1u; }
	return pressed;
}

uint8_t __fastcall HookedDuckedDuckJustDown(void *pad, void *) { return HandleDuckedStandup(pad, 7, g_duckPendingDuck); }
uint8_t __fastcall HookedDuckedGetSprint(void *pad, void *)    { return HandleDuckedStandup(pad, 8, g_duckPendingSprint); }
uint8_t __fastcall HookedDuckedJumpJustDown(void *pad, void *) { return HandleDuckedStandup(pad, 9, g_duckPendingJump); }

PlayerSyncSnapshot CapturePlayerSyncSnapshot()
{
	PlayerSyncSnapshot s{};
	__try {
		const uint8_t *ped = GetLocalPlayerPed();
		if (!ped || !*reinterpret_cast<void *const *>(ped + 0x18)) return s;
		if (!(*reinterpret_cast<const float *>(ped + 0x540) > 0.0f)) return s;
		const uint32_t pedFlags = *reinterpret_cast<const uint32_t *>(ped + 0x46C);
		s.isDucking = (pedFlags & 0x04000000u) != 0u;

		const auto *pad0 = reinterpret_cast<const uint8_t *>(kPad0Addr);
		s.stickX = *reinterpret_cast<const int16_t *>(pad0 + 0x00);
		s.stickY = *reinterpret_cast<const int16_t *>(pad0 + 0x02);
		uint8_t keys = 0;
		if (*reinterpret_cast<const int16_t *>(pad0 + 0x24) != 0) keys |= 0x01u; // Crouch
		if (*reinterpret_cast<const int16_t *>(pad0 + 0x0C) != 0) keys |= 0x02u; // Aim
		if (*reinterpret_cast<const int16_t *>(pad0 + 0x22) != 0) keys |= 0x04u; // Fire
		if (*reinterpret_cast<const int16_t *>(pad0 + 0x20) != 0) keys |= 0x08u; // Sprint
		if (*reinterpret_cast<const int16_t *>(pad0 + 0x1C) != 0) keys |= 0x10u; // Jump
		s.combatKeys = keys;

		const int8_t slot = *reinterpret_cast<const int8_t *>(ped + 0x718);
		s.activeSlot = slot;
		if (slot >= 0 && slot < 13)
			s.activeAmmo = *reinterpret_cast<const int32_t *>(ped + 0x5A0 + static_cast<size_t>(slot) * 0x1Cu + 0x08u);

		void *intel = *reinterpret_cast<void *const *>(ped + 0x47C);
		if (intel) {
			void *useGun = reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskUseGun)(intel);
			if (useGun)
				s.hasUseGunAnim = *reinterpret_cast<void *const *>(static_cast<const uint8_t *>(useGun) + 0x2C) != nullptr;
		}
		s.valid = true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		s.valid = false;
	}
	return s;
}

bool NeedsUrgentCombatSync(const PlayerSyncSnapshot &last, const PlayerSyncSnapshot &cur)
{
	if (!last.valid || !cur.valid) return false;
	return cur.isDucking != last.isDucking ||
	       ((cur.combatKeys ^ last.combatKeys) & 0x17u) != 0u ||
	       cur.hasUseGunAnim != last.hasUseGunAnim ||
	       cur.activeSlot != last.activeSlot ||
	       (cur.activeSlot == last.activeSlot && cur.activeAmmo < last.activeAmmo);
}

bool NeedsLocalSync(const PlayerSyncSnapshot &last, const PlayerSyncSnapshot &cur)
{
	if (!last.valid || !cur.valid) return false;
	return NeedsUrgentCombatSync(last, cur) ||
	       cur.combatKeys != last.combatKeys ||
	       cur.stickX != last.stickX ||
	       cur.stickY != last.stickY;
}

bool CanRunSubtickNow(bool allowVehicle = false)
{
	__try {
		if (*reinterpret_cast<const uint8_t *>(kMenuActiveAddr) != 0 || *reinterpret_cast<const int *>(kGameStateAddr) != 9 ||
		    *reinterpret_cast<const uint8_t *>(kUserPauseAddr) != 0 || *reinterpret_cast<const uint8_t *>(kCodePauseAddr) != 0 ||
		    *reinterpret_cast<const uint8_t *>(kCutsceneProcAddr) != 0) return false;
		if (HWND hwnd = *reinterpret_cast<const HWND *>(kHwndAddr)) {
			if (IsIconic(hwnd)) return false;
			if (HWND fg = GetForegroundWindow(); fg && fg != hwnd) {
				DWORD fgPid = 0; GetWindowThreadProcessId(fg, &fgPid);
				if (fgPid != GetCurrentProcessId()) return false;
			}
		}
		if (reinterpret_cast<CamGetFadeStatusFn>(kCamGetFadeStatusFn)(reinterpret_cast<void *>(kTheCameraObj)) == 2) return false;
		if (*reinterpret_cast<const uint16_t *>(kPad0Addr + 0x10Eu) != 0) return false;
		if (mc::IsGtaInputLocked() || mc::input::RawInputThread::Instance().IsAnyCursorVisible() ||
		    mc::input::Camera1000Hz::Instance().IsPadMouseBlocked()) return false;
		const uint8_t *ped = GetLocalPlayerPed();
		if (!ped || !(*reinterpret_cast<const float *>(ped + 0x540) > 0.0f)) return false;
		if (!allowVehicle && ((*reinterpret_cast<const uint32_t *>(ped + 0x46C) & 0x100u) != 0u) &&
		    (*reinterpret_cast<void *const *>(ped + 0x58C) != nullptr)) return false;
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool IsLocalPedSwimmingOnFoot()
{
	__try {
		const uint8_t *ped = GetLocalPlayerPed();
		if (!ped || (((*reinterpret_cast<const uint32_t *>(ped + 0x46C) & 0x100u) != 0u) && (*reinterpret_cast<void *const *>(ped + 0x58C) != nullptr))) return false;
		return ((*reinterpret_cast<const uint32_t *>(ped + 0x40) & 0x100u) != 0u);
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool HasLocalPedSwimTask()
{
	__try {
		if (IsLocalPedSwimmingOnFoot()) return true;
		const uint8_t *ped = GetLocalPlayerPed();
		void *intel = ped ? *reinterpret_cast<void *const *>(ped + 0x47C) : nullptr;
		return intel && (reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskSwim)(intel) != nullptr);
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool IsLocalPedUsingSniperImpl()
{
	__try {
		const auto *camObj = reinterpret_cast<const uint8_t *>(kTheCameraObj);
		const uint8_t active = camObj[0x059u];
		if (active < 3u) {
			const uint16_t mode = *reinterpret_cast<const uint16_t *>(camObj + 0x174u + static_cast<size_t>(active) * 0x238u + 0x00Cu);
			if (mode == 7u) return true; // MODE_SNIPER
		}
		const uint8_t *ped = GetLocalPlayerPed();
		if (!ped) return false;
		const int8_t slot = *reinterpret_cast<const int8_t *>(ped + 0x718);
		if (slot < 0 || slot >= 13) return false;
		const uint32_t weapId = *reinterpret_cast<const uint32_t *>(ped + 0x5A0 + static_cast<size_t>(slot) * 0x1Cu);
		return weapId == 34u; // WEAPON_SNIPERRIFLE
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void SyncRwObjectRootLtm(void *rwObj)
{
	if (!rwObj || reinterpret_cast<uintptr_t>(rwObj) < 0x10000u) return;
	auto *fr = static_cast<rw::RwFrame *>(static_cast<rw::RwObject *>(rwObj)->parent);
	if (!fr || reinterpret_cast<uintptr_t>(fr) < 0x10000u) return;
	rw::RwFrame *root = (fr->root && reinterpret_cast<uintptr_t>(fr->root) >= 0x10000u) ? fr->root : fr;
	reinterpret_cast<rw::RwMatrix *(__cdecl *)(rw::RwFrame *)>(mc::gta::kRwFrameGetLtm)(root);
}

uint8_t *GetLocalOrContactVeh(uint8_t *p)
{
	return const_cast<uint8_t *>(static_cast<const uint8_t *>(mc::retained::ResolveLocalOrSurfVehicle(p, nullptr)));
}
void SyncEntityRootLtm(uint8_t *e, bool dirtyOnly = false)
{
	if (!e || !*reinterpret_cast<void *const *>(e + 0x18)) return;
	if (!dirtyOnly) reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwMatrix)(e);
	reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwFrame)(e);
	if (!dirtyOnly) SyncRwObjectRootLtm(*reinterpret_cast<void **>(e + 0x18));
}
void SyncLocalRootsPreRender(bool hasVeh, bool syncPed, bool dirtyVehOnly, PreRenderSlopeBackup *slopeBackup)
{
	__try {
		if (*reinterpret_cast<const uint8_t *>(kUserPauseAddr) != 0 || *reinterpret_cast<const uint8_t *>(kCodePauseAddr) != 0) return;
		uint8_t *p = GetLocalPlayerPed();
		if (syncPed && p && *reinterpret_cast<void *const *>(p + 0x18)) {
			SyncEntityRootLtm(p);
			if (slopeBackup && !dirtyVehOnly) {
				void *intel = *reinterpret_cast<void *const *>(p + 0x47C);
				const bool skipSlope = (intel != nullptr && (
					(reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskJetPack)(intel) != nullptr) ||
					(reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskInAir)(intel) != nullptr)));
				const uint32_t ikFlags = *reinterpret_cast<const uint32_t *>(p + 0x528);
				const uint32_t pedType598 = *reinterpret_cast<const uint32_t *>(p + 0x598);
				const float slopePitch = *reinterpret_cast<const float *>(p + 0x518);
				if (ShouldApplyPedSlopePitch(ikFlags, pedType598, slopePitch, skipSlope)) {
					memcpy(slopeBackup->ikFloats, p + 0x518, sizeof(slopeBackup->ikFloats));
					slopeBackup->ped = p; slopeBackup->applied = true;
					reinterpret_cast<void(__thiscall *)(void *)>(kPedIkPitchForSlope)(p + 0x50C);
					SyncRwObjectRootLtm(*reinterpret_cast<void **>(p + 0x18));
				}
			}
		}
		if (hasVeh) SyncEntityRootLtm(GetLocalOrContactVeh(p), dirtyVehOnly);
	} __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void RestorePreRenderSlopePitch(const PreRenderSlopeBackup &b)
{
	if (!b.applied || !b.ped) return;
	__try {
		memcpy(b.ped + 0x518, b.ikFloats, sizeof(b.ikFloats));
		if (*reinterpret_cast<void *const *>(b.ped + 0x18)) {
			reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwMatrix)(b.ped);
			reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwFrame)(b.ped);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {}
}

bool CheckTeleportOrAreaStreamGrace(int64_t nowQpc)
{
	__try {
		const int32_t area = *reinterpret_cast<const int32_t *>(gta::kCurrArea);
		if (const uint8_t *ped = GetLocalPlayerPed()) {
			const float *mat = *reinterpret_cast<const float *const *>(ped + 0x14);
			const float *p   = (mat && reinterpret_cast<uintptr_t>(mat) >= 0x10000u) ? (mat + 12) : reinterpret_cast<const float *>(ped + 0x04);
			if (g_hasLastPedPos) {
				const float dx = p[0] - g_lastPedPos[0], dy = p[1] - g_lastPedPos[1], dz = p[2] - g_lastPedPos[2];
				const float maxTpD = (std::clamp)(250.0f * ((g_lastPedPosQpc > 0 && nowQpc > g_lastPedPosQpc && g_qpcFreq > 0) ? static_cast<float>(static_cast<double>(nowQpc - g_lastPedPosQpc) / static_cast<double>(g_qpcFreq)) : 0.0f), 15.0f, 65.0f);
				if ((dx * dx + dy * dy + dz * dz) > maxTpD * maxTpD || area != g_lastCurrArea) {
					g_streamGraceUntilQpc = nowQpc + (g_qpcFreq * 1500LL) / 1000LL; g_cpuPedLatch.Reset();
				}
			}
			g_lastPedPos[0] = p[0]; g_lastPedPos[1] = p[1]; g_lastPedPos[2] = p[2]; g_lastPedPosQpc = nowQpc;
			g_lastCurrArea = area; g_hasLastPedPos = true;
		}
		if (nowQpc >= g_streamGraceUntilQpc) return false;
		if (*reinterpret_cast<const int32_t *>(gta::kNumModelsRequested) <= 0) {
			g_streamGraceUntilQpc = 0;
			return false;
		}
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

__declspec(noinline) void CallForeignSafe(uintptr_t fn, void *thisPtr)
{
	if (!fn) return;
	__asm {
		mov  eax, fn
		mov  ecx, thisPtr
		push ebx
		push esi
		push edi
		call eax
		pop  edi
		pop  esi
		pop  ebx
	}
}

void __fastcall ObserveIdleAudioService(void *engine, void *)
{
	if (g_inHookedIdle > 0) g_lastAudioServiceQpc = QpcNow();
	g_origIdleAudioService(engine);
}

bool InstallIdleAudioObserver(uintptr_t site = gta::kIdleAudioServiceCall)
{
	if (g_origIdleAudioService) return true;
	// The stock call loads CAudioEngine into ECX. A client may already wrap the same call.
	constexpr uint8_t loadAudioEngine[] = {0xB9u, 0x90u, 0xBCu, 0xB6u, 0x00u};
	uint8_t code[sizeof(loadAudioEngine) + 5]{};
	if (!SafeReadBytes(reinterpret_cast<const void *>(site - sizeof(loadAudioEngine)), code, sizeof(code)) ||
	    memcmp(code, loadAudioEngine, sizeof(loadAudioEngine)) != 0 || code[sizeof(loadAudioEngine)] != 0xE8u)
		return false;
	uint32_t rel = 0;
	memcpy(&rel, code + sizeof(loadAudioEngine) + 1u, sizeof(rel));
	const uintptr_t target = site + 5u + rel;
	if (target == reinterpret_cast<uintptr_t>(&ObserveIdleAudioService) ||
	    !ValidateJumpChainExecutable(reinterpret_cast<void *>(target))) return false;
	uint8_t call[5]{0xE8u};
	const uint32_t observerRel = reinterpret_cast<uintptr_t>(&ObserveIdleAudioService) - (site + 5u);
	memcpy(call + 1, &observerRel, sizeof(observerRel));
	g_origIdleAudioService = reinterpret_cast<ThisVoidFn>(target);
	if (PatchBytes(site, code + sizeof(loadAudioEngine), call, sizeof(call))) return true;
	g_origIdleAudioService = nullptr;
	return false;
}

uintptr_t ResolveSubtickGameProcessFn()
{
	uint8_t bytes[11]{};
	if (!FastReadGtaBytes(reinterpret_cast<const void *>(kGameProcessFn), bytes, sizeof(bytes)))
		return kGameProcessFn;
	const GameProcessPrologueKind kind = ClassifyGameProcessPrologue(bytes);
	if (kind != GameProcessPrologueKind::HookedDetour5 && kind != GameProcessPrologueKind::HookedDetour6)
		return kGameProcessFn;
	if (!IsExecutableCodeAddr(ReadRel32Target(kCallUpdatePads, 0xE8u)))
		return kGameProcessFn;
	if (!g_stockGameProcStub) {
		void *mem = VirtualAlloc(nullptr, 64u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		if (!mem) return kGameProcessFn;
		const uintptr_t stubAddr = reinterpret_cast<uintptr_t>(mem);
		BuildStockGameProcessStub(static_cast<uint8_t *>(mem), stubAddr, kGameProcessFn + kGameProcessResumeOffset);
		DWORD oldProt = 0;
		if (!VirtualProtect(mem, 64u, PAGE_EXECUTE_READ, &oldProt)) {
			VirtualFree(mem, 0u, MEM_RELEASE);
			return kGameProcessFn;
		}
		FlushInstructionCache(GetCurrentProcess(), mem, kStockGameProcessStubSize);
		g_stockGameProcStub = mem;
	}
	if (!g_loggedGameProcBypass) {
		g_loggedGameProcBypass = true;
		const uintptr_t hookTarget = ExtractGameProcessHookTarget(bytes, kGameProcessFn);
		char target[160]{};
		DescribeChainTarget(reinterpret_cast<const void *>(hookTarget), target, sizeof(target));
		LogInfo("SubtickEngine: CGame::Process (0x53BEE0) hooked by %s -> renderless subticks bypass foreign entry hook via stock prologue",
		        target);
	}
	return reinterpret_cast<uintptr_t>(g_stockGameProcStub);
}

void RunSimOnlyIdle()
{
	const int64_t start = StartDebugTimer();
	auto *purgeFlag = reinterpret_cast<volatile uint8_t *>(kEnableReqListPurgeAddr);
	const uint8_t savedPurge = *purgeFlag;
	if (savedPurge) *purgeFlag = 0;
	bool changedCycleDis = false; SubtickScrollBeginSubtick(g_lastRenderSubmitHz.load(std::memory_order_relaxed) >= 60u, changedCycleDis);
	g_inSimOnlyTick.store(true, std::memory_order_release);
	__try {
		CallForeignSafe(kTimerUpdateFn, nullptr);
		// Call stock CGame::Process during renderless subticks so 0x53E981 AND 0x53BEE0 detours (MoonLoader, SAMPFUNCS,
		// Amazing/Arizona vorbisfile+core.asi & plugin-sdk gameProcessEvent) run once per Present() in origIdle().
		CallForeignSafe(ResolveSubtickGameProcessFn(), nullptr);
		const int64_t nowAudio = QpcNow();
		if (ShouldRunSubtickAudioService(nowAudio, g_lastAudioServiceQpc, g_qpcFreq)) {
			const int64_t audioStart = StartDebugTimer();
			g_lastAudioServiceQpc = nowAudio;
			CallForeignSafe(gta::kAudioEngineService, reinterpret_cast<void *>(gta::kAudioEngine));
			EndDebugTimer(TickActivity::SubtickAudio, audioStart);
		}
	} __finally {
		g_inSimOnlyTick.store(false, std::memory_order_release); SubtickScrollEndSubtick(changedCycleDis);
		if (savedPurge && *purgeFlag == 0) *purgeFlag = savedPurge;
		EndDebugTimer(TickActivity::Subtick, start);
	}
}

void SyncLocalPedAndVehHierarchy(bool isPreRender)
{
	__try {
		if (*reinterpret_cast<const uint8_t *>(kUserPauseAddr) == 0 && *reinterpret_cast<const uint8_t *>(kCodePauseAddr) == 0) {
			uint8_t *player = GetLocalPlayerPed();
			if (player && *reinterpret_cast<void *const *>(player + 0x18)) {
				void *clump = *reinterpret_cast<void **>(player + 0x18);
				void *intel = *reinterpret_cast<void *const *>(player + 0x47C);
				reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwMatrix)(player);
				reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwFrame)(player);
				void *swimTask = intel ? reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskSwim)(intel) : nullptr;
				if (swimTask && !isPreRender)
					reinterpret_cast<void(__thiscall *)(void *, void *)>(kTaskSwimApplyRollAndPitch)(swimTask, player);
				const bool skipSlope = (swimTask != nullptr) || (intel != nullptr && (
					(reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskJetPack)(intel) != nullptr) ||
					(reinterpret_cast<GetTaskUseGunFn>(kPedIntelGetTaskInAir)(intel) != nullptr)));
				auto *ikFlags = reinterpret_cast<uint32_t *>(player + 0x528);
				if (skipSlope) *ikFlags &= ~0x08u;
				else if (ShouldApplyPedSlopePitch(*ikFlags, *reinterpret_cast<const uint32_t *>(player + 0x598),
				                                  *reinterpret_cast<const float *>(player + 0x518), false)) {
					reinterpret_cast<void(__thiscall *)(void *)>(kPedIkPitchForSlope)(player + 0x50C);
					if (isPreRender) *ikFlags &= ~0x08u; // prevent CPed::PreRenderAfterTest from double-applying slope pitch
				}
				SyncRwObjectRootLtm(clump);
				*reinterpret_cast<uint32_t *>(player + 0x474) |= 0x400u;
				reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRpHAnim)(player);
				if (*reinterpret_cast<const uint16_t *>(player + 0x22) == 0u)
					reinterpret_cast<void(__cdecl *)(void *)>(kShoulderBoneRotation)(clump);
				if (!isPreRender && intel) reinterpret_cast<void(__thiscall *)(void *)>(kPedIntelAfterPreRender)(intel);
				if (uint8_t *veh = GetLocalOrContactVeh(player); veh && *reinterpret_cast<void *const *>(veh + 0x18)) {
					reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwMatrix)(veh);
					reinterpret_cast<void(__thiscall *)(void *)>(kUpdateRwFrame)(veh);
					SyncRwObjectRootLtm(*reinterpret_cast<void **>(veh + 0x18));
				}
			}
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

void RunPlayerPostSimStep() { SyncLocalPedAndVehHierarchy(false); }

void __cdecl HookedIdle(void *param)
{
	const int depth = g_inHookedIdle++;
	if (depth > 0) {
		const int idx = (depth < g_idleChainLen) ? depth : (g_idleChainLen - 1);
		if (idx >= 0 && g_idleChain[idx]) g_idleChain[idx](param);
		--g_inHookedIdle;
		return;
	}

	const uintptr_t curSiteTarget = ReadRel32Target(kIdleCallSite, 0xE8u);
	if (curSiteTarget && curSiteTarget != reinterpret_cast<uintptr_t>(&HookedIdle) && g_idleRechainCount >= kMaxRechains)
		ReportChainRefusal(g_idleWarnings.exhausted, "idle", kIdleCallSite, curSiteTarget, "rechain limit reached");
	if (curSiteTarget && curSiteTarget != reinterpret_cast<uintptr_t>(&HookedIdle) && g_idleRechainCount < kMaxRechains) {
		IdleFn inner = (g_idleChainLen > 0) ? g_idleChain[0] : nullptr;
		g_subtickActive.store(false, std::memory_order_release); g_subtickDownsample.store(false, std::memory_order_release); g_subtickClampDuck.store(false, std::memory_order_release);
		g_lastActiveMode = 0; ResetClocks();
		if (inner) inner(param);
		++g_idleRechainCount; InstallIdleHook(); --g_inHookedIdle;
		return;
	}

	IdleFn origIdle = (g_idleChainLen > 0) ? g_idleChain[0] : nullptr;
	if (!origIdle) { --g_inHookedIdle; return; }

	const uint32_t simHz = g_cfg.simHz, capFps = GetMaxFps(), pedTickHz = g_cfg.pedTickHz;
	const int64_t  now0 = QpcNow();
	const uint32_t effBaseHz = ResolveSubtickBaseHz(simHz, capFps);
	const bool wantDown = g_cfg.decoupledTick && (param != nullptr) && (simHz > 0u) && (capFps > 0u) && (simHz > capFps);
	// Cap physics subticks for sniper (<=60 Hz, #314) and vehicle/swimming (<=100 Hz); full PedTick resumes on foot.
	uint8_t *lpVeh = GetLocalPlayerPed();
	const void *curVeh = GetLocalOrContactVeh(lpVeh);
	const bool vehicle = (curVeh != nullptr);
	bool passengerInDrivenVeh = false;
	if (lpVeh && curVeh) {
		__try {
			const bool inVehSeat = ((*reinterpret_cast<const uint32_t *>(lpVeh + 0x46C) & 0x100u) != 0u) && (*reinterpret_cast<void *const *>(lpVeh + 0x58C) == curVeh);
			const void *drv = *reinterpret_cast<void *const *>(static_cast<const uint8_t *>(curVeh) + 0x460);
			passengerInDrivenVeh = inVehSeat && drv != nullptr && drv != lpVeh;
		} __except (EXCEPTION_EXECUTE_HANDLER) { passengerInDrivenVeh = false; }
	}
	const uint32_t effPedHz = ResolveEffectivePedHz(pedTickHz, vehicle, IsLocalPedSwimmingOnFoot(), IsLocalPedUsingSniperImpl());
	const float measHz = DecoupledLoop::Instance().MeasuredSimHz();
	const bool streamGrace = CheckTeleportOrAreaStreamGrace(now0);
	const bool canSubDown  = wantDown && !streamGrace && CanRunSubtickNow(false);
	// Never dead-reckon another player's network-synced vehicle in renderless subticks (bypasses samp.dll 0x53BEE0 net sync).
	const bool canSubPed   = !streamGrace && !passengerInDrivenVeh && CanRunSubtickNow(true);
	if (!canSubPed || simHz == 0u) g_cpuPedLatch.Reset();
	const bool cpuBoundPed = (simHz > 0u) && canSubPed && g_cpuPedLatch.Update(
		now0, g_qpcFreq, g_lastFullIdleDurQpc, effBaseHz, effPedHz, measHz, WasWorldBudgetClampedRecently());
	const SubtickModePlan mode = ResolveSubtickMode({
		simHz, capFps, effPedHz, g_cfg.decoupledTick, g_cfg.cameraInterp,
		param != nullptr, canSubDown, canSubPed, cpuBoundPed
	});
	const bool forcedLowTick = mode.forcedLowTick;
	const bool modeDown      = mode.modeDown;
	const bool modePedTick   = mode.modePedTick;
	// A 100/100 drive still has a render list and a script drain, even with zero intermediate ticks.
	const bool batch = vehicle && canSubPed && !modeDown && param && g_cfg.decoupledTick && g_cfg.cameraInterp &&
	                   VehicleStreamingRate(simHz, effPedHz);
	if (!modeDown && !modePedTick) {
		const bool wasActive = g_subtickActive.load(std::memory_order_acquire);
		const uint32_t prevRenderHz = g_lastRenderSubmitHz.load(std::memory_order_relaxed);
		const int64_t exitWaitQpc = (prevRenderHz > 0u)
			? ComputeSubtickExitWaitTargetQpc(now0, g_nextRenderQpc, g_qpcFreq / static_cast<int64_t>(prevRenderHz), g_qpcFreq, wasActive, streamGrace)
			: 0LL;
		if (exitWaitQpc > now0) PacerWaitUntil(exitWaitQpc);
		if (wasActive) g_subtickExiting.store(true, std::memory_order_release);
		g_subtickDownsample.store(false, std::memory_order_release); g_subtickClampDuck.store(false, std::memory_order_release);
		g_lastActiveMode = 0; ResetClocks(/*keepLatchedKeys=*/wasActive);
		const int64_t tIdle0 = QpcNow();
		RunWorldIdle(origIdle, param, batch);
		const int64_t rawIdleDur = QpcNow() - tIdle0;
		const int64_t paceQpc    = DecoupledLoop::Instance().LastPaceSleepQpc();
		g_lastFullIdleDurQpc = (rawIdleDur > paceQpc) ? (rawIdleDur - paceQpc) : 0LL;
		SubtickScrollObserveSlot(false);
		if (g_subtickExiting.exchange(false, std::memory_order_acq_rel) || !wasActive) {
			g_subtickActive.store(false, std::memory_order_release);
			if (wasActive) mc::retained::DeactivateLocalLivePose();
		}
		--g_inHookedIdle; return;
	}
	const uint32_t activeMode = mode.activeMode, targetSimHz = mode.targetSimHz, renderSubmitHz = mode.renderSubmitHz;
	if (activeMode != g_lastActiveMode || targetSimHz != g_lastTargetSimHz.load(std::memory_order_relaxed) || renderSubmitHz != g_lastRenderSubmitHz.load(std::memory_order_relaxed)) {
		g_lastActiveMode = activeMode;
		g_lastTargetSimHz.store(targetSimHz, std::memory_order_release);
		g_lastRenderSubmitHz.store(renderSubmitHz, std::memory_order_release);
		ResetClocks();
	}

	g_subtickExiting.store(false, std::memory_order_release);
	g_subtickActive.store(true, std::memory_order_release);
	g_subtickDownsample.store(modeDown, std::memory_order_release);
	g_subtickClampDuck.store(mode.clampDuck, std::memory_order_release);
	if (g_gpEventRechainCount < kMaxRechains || !g_eventWarnings.exhausted) {
		const uintptr_t curGp = ReadRel32Target(kCallGameProcessEvent, 0xE8u);
		if (curGp && curGp != reinterpret_cast<uintptr_t>(&GuardGameProcessEvent)) {
			if (g_gpEventRechainCount < kMaxRechains) {
				++g_gpEventRechainCount;
				InstallGpEventGuard();
			} else {
				ReportChainRefusal(g_eventWarnings.exhausted, "gameProcessEvent", kCallGameProcessEvent, curGp, "rechain limit reached");
			}
		}
	}
	const int64_t renderInterval = g_qpcFreq / static_cast<int64_t>(renderSubmitHz);
	const int64_t minSafeTicks = (g_qpcFreq * kMinSafeSimUs) / 1000000LL, renderHeadroom = (g_qpcFreq * kRenderHeadroomUs) / 1000000LL;
	const int64_t simInterval = (std::max)(minSafeTicks, g_qpcFreq / static_cast<int64_t>(targetSimHz));
	const int64_t gridInterval = (std::min)(simInterval, renderInterval);

	if (g_nextSimQpc == 0 || g_nextRenderQpc == 0) {
		ComputeSubtickEntryClocks(now0, DecoupledLoop::Instance().LastSimTickQpc(), simInterval, renderInterval, g_nextSimQpc, g_nextRenderQpc);
		g_simTicksSinceRender = 0;
	}
	const int64_t lastTimerQpc = (g_lastTimerUpdateQpc > g_lastTickQpc) ? g_lastTimerUpdateQpc : g_lastTickQpc;
	const int maxSubticks = (std::min)(64, (std::max)(2, static_cast<int>(targetSimHz / renderSubmitHz) + 2));
	const SubtickStepDecision step = DecideSubtickStep(
		now0, g_nextSimQpc, g_nextRenderQpc, lastTimerQpc, minSafeTicks,
		gridInterval, renderInterval, g_emaSubDurQpc, renderHeadroom, g_simTicksSinceRender, maxSubticks,
		g_overduePlayerWindow);
	const bool dueForRender = step.dueForRender;

	if (step.waitTargetQpc > now0) PacerWaitUntil(step.waitTargetQpc);
	if (dueForRender) {
		const int64_t tStart = QpcNow();
		g_simTicksSinceRender = 0;
		g_lastTickQpc = tStart;
		// Keep the estimate when a client's Idle does not use the observed call site.
		g_lastAudioServiceQpc = tStart;
		RunWorldIdle(origIdle, param, batch);
		SubtickScrollObserveSlot(false);
		const int64_t tEnd = QpcNow();
		g_lastFullIdleDurQpc = tEnd - tStart;
		g_lastSyncedSnap = CapturePlayerSyncSnapshot();
		g_overduePlayerWindow = AdvanceSubtickAfterFullIdle(
			modePedTick, targetSimHz, effBaseHz, renderSubmitHz, g_qpcFreq, tStart, tEnd,
			g_lastFullIdleDurQpc, simInterval, renderInterval, gridInterval, minSafeTicks,
			renderHeadroom, g_emaSubDurQpc, g_heavySubProbe, g_nextRenderQpc, g_nextSimQpc);
		--g_inHookedIdle;
		return;
	}

	const int64_t simStart = QpcNow();
	g_lastTickQpc = simStart;
	g_streamStep.driving = vehicle && modePedTick && forcedLowTick;
	RunSimOnlyIdle(); SubtickScrollObserveSlot(true);
	g_streamStep.driving = false;
	RunPlayerPostSimStep();
	auto &cam = mc::input::Camera1000Hz::Instance();
	const bool lastSubBeforeRender = IsLastSubtickBeforeRender(simStart, g_nextSimQpc, g_nextRenderQpc, minSafeTicks, gridInterval, renderInterval, g_emaSubDurQpc, renderHeadroom, g_simTicksSinceRender, maxSubticks);
	cam.PublishSubtickCamera(gridInterval, false, lastSubBeforeRender);
	const int64_t rawSubPub = cam.LastSubAcceptedPublishQpc();
	if (rawSubPub >= simStart) {
		const int64_t subPer = cam.LastSubAcceptedPeriodQpc();
		mc::retained::PublishLocalLivePose((subPer > 0) ? subPer : gridInterval, true, rawSubPub, false, cam.LastSubSnapped());
	}
	const int64_t subDur = QpcNow() - simStart;
	g_emaSubDurQpc = UpdateSubtickEmaDur(g_emaSubDurQpc, subDur, renderInterval, g_qpcFreq);
	const PlayerSyncSnapshot curSnap = CapturePlayerSyncSnapshot();
	const bool needsSync = NeedsLocalSync(g_lastSyncedSnap, curSnap);
	bool inVeh = false;
	if (modePedTick && !passengerInDrivenVeh) {
		const uint8_t *lp = GetLocalPlayerPed();
		if (lp) inVeh = ((*reinterpret_cast<const uint32_t *>(lp + 0x46C) & 0x100u) != 0u) && (*reinterpret_cast<void *const *>(lp + 0x58C) != nullptr);
	}
	const int64_t vehSyncInterval = (g_qpcFreq * 20LL) / 1000LL; // cap vehicle SA-MP sync at <= 50 Hz (zero DrunkLevel/packet spam)
	const bool inVehSync = inVeh && ((simStart - g_lastVehSyncQpc) >= vehSyncInterval);
	if (needsSync || inVehSync) {
		if (mc::SampSyncLocalPlayer()) {
			g_lastSyncedSnap = curSnap;
			if (inVehSync) g_lastVehSyncQpc = simStart;
		} else if (ShouldForceRenderOnSyncFailure(NeedsUrgentCombatSync(g_lastSyncedSnap, curSnap),
		                                          g_lastFullIdleDurQpc, renderInterval, g_qpcFreq)) {
			g_nextRenderQpc = simStart;
		}
	}
	if (SubtickScrollHasPending() && g_lastFullIdleDurQpc <= renderInterval) g_nextRenderQpc = simStart;
	++g_simTicksSinceRender;
	g_nextSimQpc = (simStart - g_nextSimQpc > gridInterval / 2LL) ? (simStart + gridInterval) : (g_nextSimQpc + gridInterval);
	--g_inHookedIdle;
}

bool InstallIdleHook(uintptr_t site)
{
	__try {
		const uintptr_t cur = ReadRel32Target(site, 0xE8u);
		if (cur == 0) return false;
		if (cur == reinterpret_cast<uintptr_t>(&HookedIdle)) { g_idleHookInstalled = true; return true; }
		int existing = -1;
		for (int i = 0; i < g_idleChainLen; ++i)
			if (reinterpret_cast<uintptr_t>(g_idleChain[i]) == cur) { existing = i; break; }
		const ChainPlan plan = PlanChainNote(g_idleChainLen, kMaxChain, existing);
		if (plan.action == ChainAction::Full) {
			ReportChainRefusal(g_idleWarnings.full, "idle", site, cur, "chain full");
			return false;
		}
		DWORD oldProt = 0;
		if (!VirtualProtect(reinterpret_cast<void *>(site), 5, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
		if (plan.action == ChainAction::Promoted) {
			memmove(&g_idleChain[0], &g_idleChain[plan.existing], static_cast<size_t>(plan.keep) * sizeof(IdleFn));
		} else if (plan.action == ChainAction::Added) {
			if (g_idleChainLen > 0) memmove(&g_idleChain[1], &g_idleChain[0], static_cast<size_t>(g_idleChainLen) * sizeof(IdleFn));
			g_idleChain[0] = reinterpret_cast<IdleFn>(cur);
		}
		g_idleChainLen = plan.newLen;
		MemoryBarrier();
		const int32_t newRel = static_cast<int32_t>(reinterpret_cast<intptr_t>(&HookedIdle) - static_cast<intptr_t>(site + 5u));
		memcpy(reinterpret_cast<void *>(site + 1u), &newRel, 4);
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(site), 5);
		VirtualProtect(reinterpret_cast<void *>(site), 5, oldProt, &oldProt);
		g_idleHookInstalled = true;
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool InstallGpEventGuard(uintptr_t site)
{
	__try {
		const uintptr_t cur = ReadRel32Target(site, 0xE8u);
		if (cur == 0) return false;
		if (cur == reinterpret_cast<uintptr_t>(&GuardGameProcessEvent)) { g_gpEventInstalled = true; return true; }
		int existing = -1;
		for (int i = 0; i < g_gpEventChainLen; ++i)
			if (reinterpret_cast<uintptr_t>(g_gpEventChain[i]) == cur) { existing = i; break; }
		const ChainPlan plan = PlanChainNote(g_gpEventChainLen, kMaxChain, existing);
		if (plan.action == ChainAction::Full) {
			ReportChainRefusal(g_eventWarnings.full, "gameProcessEvent", site, cur, "chain full");
			return false;
		}
		DWORD oldProt = 0;
		if (!VirtualProtect(reinterpret_cast<void *>(site), 5, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
		if (plan.action == ChainAction::Promoted) {
			memmove(&g_gpEventChain[0], &g_gpEventChain[plan.existing], static_cast<size_t>(plan.keep) * sizeof(VoidFn));
		} else if (plan.action == ChainAction::Added) {
			if (g_gpEventChainLen > 0) memmove(&g_gpEventChain[1], &g_gpEventChain[0], static_cast<size_t>(g_gpEventChainLen) * sizeof(VoidFn));
			g_gpEventChain[0] = reinterpret_cast<VoidFn>(cur);
		}
		g_gpEventChainLen = plan.newLen;
		MemoryBarrier();
		const int32_t newRel = static_cast<int32_t>(reinterpret_cast<intptr_t>(&GuardGameProcessEvent) - static_cast<intptr_t>(site + 5u));
		memcpy(reinterpret_cast<void *>(site + 1u), &newRel, 4);
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(site), 5);
		VirtualProtect(reinterpret_cast<void *>(site), 5, oldProt, &oldProt);
		g_gpEventInstalled = true; return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

} // namespace

bool InstallSubtickEngine()
{
	if (g_installed || !IsGta10US()) return false;
	if (GetModuleHandleA("ModernTick.asi") != nullptr) { LogInfo("SubtickEngine: external ModernTick.asi detected -> deferring subtick hooks"); return false; }
	LARGE_INTEGER f{}; QueryPerformanceFrequency(&f);
	g_qpcFreq = (f.QuadPart > 0) ? f.QuadPart : 10000000LL;
	if (!g_timerBoosted && timeBeginPeriod(1) == TIMERR_NOERROR) g_timerBoosted = true;
	if (HMODULE ntdll = GetModuleHandleA("ntdll.dll")) {
		g_ntSetTimerRes = reinterpret_cast<NtSetTimerResFn>(GetProcAddress(ntdll, "NtSetTimerResolution"));
		ULONG cur = 0;
		if (!g_ntTimerBoosted && g_ntSetTimerRes && g_ntSetTimerRes(5000, TRUE, &cur) == 0) { g_ntTimerBoosted = true; if (cur > 0) g_actualTimerRes100ns = cur; }
	}
	if (HMODULE k32 = GetModuleHandleA("kernel32.dll")) {
		if (auto fn = reinterpret_cast<CreateWaitTimerExFn>(GetProcAddress(k32, "CreateWaitableTimerExW")); !g_waitTimer && fn) {
			g_waitTimer = fn(nullptr, nullptr, kHiResTimerFlag, TIMER_ALL_ACCESS); g_highResTimer = (g_waitTimer != nullptr);
		}
	}
	if (!g_waitTimer) g_waitTimer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
	int nGuards = 0;
	for (auto &g : g_guards) {
		// Idle can fail after these sites are live. A retry must not chain through our own hook or a later wrapper.
		if (g.installed) { ++nGuards; continue; }
		const uintptr_t orig = ReadRel32Target(g.site, g.opcode); DWORD oldProt = 0;
		if (!orig || orig == reinterpret_cast<uintptr_t>(g.hookFn) ||
		    !VirtualProtect(reinterpret_cast<void *>(g.site), 5, PAGE_EXECUTE_READWRITE, &oldProt)) continue;
		g.origTarget = orig;
		const int32_t rel = static_cast<int32_t>(reinterpret_cast<intptr_t>(g.hookFn) - static_cast<intptr_t>(g.site + 5u));
		memcpy(reinterpret_cast<void *>(g.site + 1u), &rel, 4); FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(g.site), 5);
		VirtualProtect(reinterpret_cast<void *>(g.site), 5, oldProt, &oldProt); g.installed = true; ++nGuards;
	}
	__try {
		const uintptr_t curDuck = *reinterpret_cast<const uintptr_t *>(kDuckProcessPedVtblSlot); DWORD oldProt = 0;
		if (!g_duckVtblInstalled && curDuck != 0 && curDuck != reinterpret_cast<uintptr_t>(&HookedDuckProcessPed) &&
		    VirtualProtect(reinterpret_cast<void *>(kDuckProcessPedVtblSlot), 4, PAGE_READWRITE, &oldProt)) {
			g_duckOrigTarget = curDuck; *reinterpret_cast<uintptr_t *>(kDuckProcessPedVtblSlot) = reinterpret_cast<uintptr_t>(&HookedDuckProcessPed);
			VirtualProtect(reinterpret_cast<void *>(kDuckProcessPedVtblSlot), 4, oldProt, &oldProt); g_duckVtblInstalled = true;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {}
	BindVehicleStreamingStep();
	mc::input::InstallCamTargetSmoothFix();
	InstallGpEventGuard(); const bool okIdle = InstallIdleHook(); g_installed = okIdle;
	const bool audioObserved = okIdle && InstallIdleAudioObserver();
	LogInfo("SubtickEngine: installed (idle=%d guards=%d/%u duck=%d gp=%d hiRes=%d audioObserved=%d)",
	        okIdle ? 1 : 0, nGuards, static_cast<unsigned>(sizeof(g_guards) / sizeof(g_guards[0])),
	        g_duckVtblInstalled ? 1 : 0, g_gpEventInstalled ? 1 : 0, g_highResTimer ? 1 : 0, audioObserved ? 1 : 0);
	return okIdle;
}

void ShutdownSubtickEngine()
{
	mc::input::RestoreCamTargetSmoothFix();
	if (g_streamStep.observe) SetStreamObserver(false);
	g_streamStep = {};
	mc::retained::ResetLocalLivePose();
	g_subtickActive.store(false, std::memory_order_release); g_subtickDownsample.store(false, std::memory_order_release); g_subtickClampDuck.store(false, std::memory_order_release);
	if (g_waitTimer) { CloseHandle(g_waitTimer); g_waitTimer = nullptr; }
	if (g_ntTimerBoosted && g_ntSetTimerRes) { ULONG cur = 0; g_ntSetTimerRes(5000, FALSE, &cur); g_ntTimerBoosted = false; }
	if (g_timerBoosted) { timeEndPeriod(1); g_timerBoosted = false; }
	if (g_stockGameProcStub) { VirtualFree(g_stockGameProcStub, 0u, MEM_RELEASE); g_stockGameProcStub = nullptr; }
	g_loggedGameProcBypass = false;
	g_subtickPaceSleepQpc = 0; g_installed = false;
}
bool IsSubtickEngineInstalled() { return g_installed; }
bool ShouldInstallSubtickEngine()
{
	const uint32_t cap = GetMaxFps();
	return g_cfg.pedTickHz > 0u || (g_cfg.simHz > 0u && cap > 0u && g_cfg.simHz > cap);
}
bool IsSubtickEngineActive() { return g_subtickActive.load(std::memory_order_acquire); }
bool IsSubtickDownsampleActive() { return g_subtickDownsample.load(std::memory_order_acquire); }
uint32_t GetSubtickRenderHz() { return g_subtickActive.load(std::memory_order_acquire) ? g_lastRenderSubmitHz.load(std::memory_order_acquire) : 0u; }
uint32_t GetSubtickTargetHz() { return g_subtickActive.load(std::memory_order_acquire) ? g_lastTargetSimHz.load(std::memory_order_acquire) : 0u; }
bool IsInSimOnlyTick() { return g_inSimOnlyTick.load(std::memory_order_acquire); }
bool IsLocalPedUsingSniper() { return IsLocalPedUsingSniperImpl(); }
int64_t ConsumeSubtickPaceSleepQpc() { const int64_t v = g_subtickPaceSleepQpc; g_subtickPaceSleepQpc = 0; return v; }
bool IsSubtickExiting() { return g_subtickExiting.load(std::memory_order_acquire); }
bool ConsumeSubtickExit() { return g_subtickExiting.exchange(false, std::memory_order_acq_rel); }
void FinishSubtickExit() { g_subtickActive.store(false, std::memory_order_release); }

} // namespace mc::sim
