// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "debug_session.h"
#include "debug_activity.h"
#include "debug_frame_trace.h"
#include "debug_breakdown.h"
#include "../retained/local_live_pose.h"
#include "config.h"
#include "debug_cpu_profiler.h"

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <cstdio>
#include <cstring>

namespace mc {

namespace {

static constexpr uint32_t kMaxBuckets    = 16u;
static constexpr uint32_t kMaxExecSpikes = 24u;
static constexpr uint32_t kMaxSimCpuTop  = 10u;

struct BucketEntry {
	char     key[44]{};
	uint32_t count = 0;
	float    sumMs = 0.0f;
	float    maxMs = 0.0f;
};

struct ExecSlowEntry {
	uint32_t frameSeq  = 0;
	bool     isReplay  = false;
	float    totMs     = 0.0f;
	float    upBufMs   = 0.0f;
	uint32_t cUpBuf    = 0;
	float    upTexMs   = 0.0f;
	uint32_t cUpTex    = 0;
	float    retUpMs   = 0.0f;
	uint32_t cRetUp    = 0;
	float    retRMs    = 0.0f;
	float    retSMs    = 0.0f;
	float    retIMs    = 0.0f;
	float    retWMs    = 0.0f;
	uint32_t passDraws = 0;
	uint32_t arenaKB   = 0;
};

SRWLOCK       g_extraLock = SRWLOCK_INIT;
BucketEntry   g_fontBuckets[kMaxBuckets]{};
uint32_t      g_fontBucketCnt = 0;
BucketEntry   g_texBuckets[kMaxBuckets]{};
uint32_t      g_texBucketCnt = 0;
uint32_t      g_texTotalCnt  = 0;
float         g_texTotalMs   = 0.0f;
float         g_texMaxMs     = 0.0f;
ExecSlowEntry g_execSpikes[kMaxExecSpikes]{};
uint32_t      g_execSpikeCnt = 0;
uint32_t      g_execSpikeTot = 0;

std::atomic<uint64_t> g_passTot{ 0 }, g_passRhw{ 0 }, g_passStrip{ 0 };
std::atomic<uint64_t> g_passTex1{ 0 }, g_passCust{ 0 }, g_passOff{ 0 }, g_passOther{ 0 };

struct SimCpuAgg {
	uint64_t lastFrame = 0;
	float lastStepCm = -1.0f, lastTickMs = 0.0f;
	uint32_t n = 0;
	double   workSum = 0, paceSum = 0, gameSum = 0, sceneSum = 0, endPreSum = 0, presSum = 0, waitSum = 0, texCrSum = 0, texUpSum = 0;
	float    workMax = 0, gameMax = 0, sceneMax = 0, endPreMax = 0, presMax = 0, waitMax = 0;
	uint32_t over4ms = 0, over8ms = 0, waitOver1ms = 0;
	DebugSimCpuSample top[kMaxSimCpuTop]{};
	uint32_t topCnt = 0;
};
SimCpuAgg g_simCpu{};
DebugBreakdown g_breakdown{}; // [SimThread -> report worker] frozen during finalization
DebugFrameTrace g_trace; // [SimThread/RenderThread] protected by g_extraLock
double g_usPerCounter = 0.0;
LARGE_INTEGER g_extraOrigin{}; // [SimThread/Report worker] protected by g_extraLock

struct MotionAgg {
	uint32_t frames = 0;
	uint64_t movingSum = 0;
	uint32_t movingMax = 0, wheelFbTot = 0, snapsTot = 0, carryFrames = 0;
	double   uPrevAbsSum = 0.0;
	float    uPrevMin = 10.0f, uPrevMax = -10.0f;
	float    maxCarryCm = 0.0f, maxCarryDeg = 0.0f;
};
MotionAgg g_motionAgg{};

struct HiZCullSample {
	uint32_t submitted = 0;
	uint32_t drawn     = 0;
	float    cullPct   = 0.0f;
	bool     twoPhase  = false;
};
struct WorldTexIntegrityAgg {
	uint32_t      cullN = 0, cullGe80 = 0, cullGe80Big = 0;
	double        cullPctSum = 0.0;
	float         cullPctMax = 0.0f;
	HiZCullSample worstCull[6]{};
	uint32_t      worstCullCnt = 0;
	uint32_t      cpuHiZN = 0, cpuHiZNan = 0;
	float         cpuMinZ = 2.0f, cpuMaxZ = -1.0f;
	double        cpuAvgZSum = 0.0, cpuNzSum = 0.0, cpuGe99Sum = 0.0;
	uint64_t      sbPath[5]{};
	uint64_t      sbReplay = 0, fastCam = 0, visPrevClr = 0, cpuCutCulled = 0;
};
WorldTexIntegrityAgg g_wtiAgg{};
std::atomic<uint64_t> g_texPoolEvt[8]{};
std::atomic<uint64_t> g_vertAlphaEvt[3]{};
std::atomic<uint64_t> g_texUpPath[3]{};
std::atomic<uint64_t> g_sbPath[5]{};
std::atomic<uint64_t> g_sbReplay{ 0 }, g_sbFastCam{ 0 }, g_sbVisPrevClr{ 0 }, g_sbCpuCutCulled{ 0 };

struct PoseGlitchSample {
	uint8_t kind = 0; // 0=PED, 1=SKIN, 2=WEAP, 3=VEH
	uint8_t boneIdx = 0;
	bool    isRev = false, isFlip = false;
	float   dtMs = 0.0f, alpha = 0.0f, ageMs = 0.0f, dPosCm = 0.0f, dDeg = 0.0f, extraCm = 0.0f;
	float   score = 0.0f;
	uint32_t frameSeq = 0;
	int64_t evalQpc = 0;
};
struct W2dTagSample {
	bool     isRhw = false, isVertsOnly = false;
	float    minX = 0, minY = 0, maxX = 0, maxY = 0;
	uint32_t prims = 0, ancKind = 0, ancId = 0, hits = 0;
};
struct WeaponScrollSample {
	uint8_t evKind = 0; // 0=defer, 1=inject, 2=slotChange
	int8_t  prevSlot = -1, newSlot = -1;
	bool    inSub = false, padDis = false, wUp = false, wDn = false, cL = false, cR = false;
};

struct ResetEventRec {
	uint64_t tickMs   = 0;
	uint32_t reqW     = 0;
	uint32_t reqH     = 0;
	uint32_t hr       = 0;
	bool     windowed = false;
	bool     fse      = false;
	char     reason[28]{};
};
static constexpr uint32_t kMaxResetRecs = 12u;
SRWLOCK       g_resetLock = SRWLOCK_INIT;
ResetEventRec g_resetRing[kMaxResetRecs]{};
uint32_t      g_resetTotal = 0u;
std::atomic<void *> g_debugHwnd{ nullptr };

// Zero-overhead lock-free forensic counters (reset on DebugSessionExtraReset, updated only while active).
std::atomic<uint64_t> g_presSync0{ 0 }, g_presSync1{ 0 }, g_presTearOn{ 0 }, g_presTearOff{ 0 };
std::atomic<uint64_t> g_presTearEligible{ 0 }; // [Atomic: RenderThread->report]
std::atomic<uint64_t> g_presHist[6]{}; // <0.5, 0.5-2, 2-6, 6-12, 12-20, >20 ms
std::atomic<uint64_t> g_presGammaOn{ 0 }, g_presGammaOff{ 0 };
std::atomic<uint32_t> g_gammaMidLast{ 128u };
std::atomic<uint32_t> g_paceDepthMin{ 99u }, g_paceDepthMax{ 0u }, g_paceDepthLast{ 0u };
std::atomic<uint64_t> g_replayGate[7]{}; // 0=noSlot,1=capWait,2=presSleep,3=gpuPace,4=noLiveView,5=focusLost,6=execOk

std::atomic<uint64_t> g_visFogEn{ 0 }, g_visFogOff{ 0 };
std::atomic<uint32_t> g_visFogTmMask{ 0 }, g_visFogVmMask{ 0 }, g_visFogCol{ 0 };
std::atomic<uint32_t> g_visFogStartBits{ 0 }, g_visFogEndBits{ 0 };
std::atomic<uint64_t> g_visPsKind[3]{}; // 0=FFP, 1=SM1/2, 2=SM3
std::atomic<uint64_t> g_visMsaaAt{ 0 }, g_visStencilEn{ 0 }, g_visBlitGamma{ 0 };
std::atomic<uint32_t> g_visMsaaCount{ 1u }, g_visRtW{ 0u }, g_visRtH{ 0u };
std::atomic<uint64_t> g_visMsaa2dOn{ 0 }, g_visMsaa2dOff{ 0 };
std::atomic<uint32_t> g_visDnExtMod{ 0u };
struct WeaponScrollAgg {
	uint32_t           deferCnt = 0, injectCnt = 0, slotOrig = 0, slotSub = 0, padDisCnt = 0;
	uint32_t           wUpCnt = 0, wDnCnt = 0, cLCnt = 0, cRCnt = 0;
	WeaponScrollSample samples[16]{};
	uint32_t           sampleCnt = 0;
};
WeaponScrollAgg g_scrollAgg{};
struct PoseW2dAgg {
	uint32_t         glitchTot[4]{};
	PoseGlitchSample worstGlitch[8]{};
	uint32_t         worstGlitchCnt = 0;
	uint64_t         w2dSupHud = 0, w2dXhairGuard = 0, w2dClOverflow = 0;
	uint64_t         w2dTagRhw = 0, w2dTagVOnly = 0, w2dTagOrtho = 0;
	uint64_t         w2dTagByKind[5]{};
	W2dTagSample     w2dSamples[8]{};
	uint32_t         w2dSampleCnt = 0;
};
PoseW2dAgg g_pwAgg{};

void AddBucketLocked(BucketEntry *arr, uint32_t &cnt, const char *key, float ms)
{
	if (!key || !key[0]) key = "?";
	for (uint32_t i = 0; i < cnt; ++i) {
		if (strcmp(arr[i].key, key) == 0) {
			++arr[i].count;
			arr[i].sumMs += ms;
			if (ms > arr[i].maxMs) arr[i].maxMs = ms;
			return;
		}
	}
	if (cnt < kMaxBuckets) {
		auto &e = arr[cnt++];
		_snprintf_s(e.key, sizeof(e.key), _TRUNCATE, "%s", key);
		e.count = 1u;
		e.sumMs = ms;
		e.maxMs = ms;
	}
}

} // namespace

std::atomic<bool> g_simInPaceSleep{ false };

void DebugSessionExtraReset(bool enableSampler)
{
	AcquireSRWLockExclusive(&g_extraLock);
	g_fontBucketCnt = 0;
	g_texBucketCnt  = 0;
	g_texTotalCnt   = 0;
	g_texTotalMs    = 0.0f;
	g_texMaxMs      = 0.0f;
	g_execSpikeCnt  = 0;
	g_execSpikeTot  = 0;
	g_simCpu        = {};
	g_tickTimers = {};
	g_breakdown = {};
	g_trace.Reset(enableSampler);
	g_manualTrace.store(g_trace.Enabled(), std::memory_order_relaxed);
	LARGE_INTEGER freq{};
	QueryPerformanceFrequency(&freq);
	g_usPerCounter = 1000000.0 / static_cast<double>(freq.QuadPart);
	QueryPerformanceCounter(&g_extraOrigin);
	g_motionAgg     = {};
	g_wtiAgg        = {};
	g_pwAgg         = {};
	g_scrollAgg     = {};
	ReleaseSRWLockExclusive(&g_extraLock);
	mc::retained::ResetLocalLivePoseStats();
	for (auto &a : g_texPoolEvt) a.store(0, std::memory_order_relaxed);
	for (auto &a : g_texUpPath)  a.store(0, std::memory_order_relaxed);
	for (auto &a : g_vertAlphaEvt) a.store(0, std::memory_order_relaxed);
	for (auto &a : g_sbPath)     a.store(0, std::memory_order_relaxed);
	g_sbReplay.store(0, std::memory_order_relaxed);
	g_sbFastCam.store(0, std::memory_order_relaxed);
	g_sbVisPrevClr.store(0, std::memory_order_relaxed);
	g_sbCpuCutCulled.store(0, std::memory_order_relaxed);
	if (enableSampler) StartCpuProfiler(GetCurrentThreadId());
	else               StopCpuProfiler();
	g_passTot.store(0, std::memory_order_relaxed);
	g_passRhw.store(0, std::memory_order_relaxed);
	g_passStrip.store(0, std::memory_order_relaxed);
	g_passTex1.store(0, std::memory_order_relaxed);
	g_passCust.store(0, std::memory_order_relaxed);
	g_passOff.store(0, std::memory_order_relaxed);
	g_passOther.store(0, std::memory_order_relaxed);
	g_presSync0.store(0, std::memory_order_relaxed);
	g_presSync1.store(0, std::memory_order_relaxed);
	g_presTearOn.store(0, std::memory_order_relaxed);
	g_presTearOff.store(0, std::memory_order_relaxed);
	g_presTearEligible.store(0, std::memory_order_relaxed);
	for (auto &h : g_presHist) h.store(0, std::memory_order_relaxed);
	g_presGammaOn.store(0, std::memory_order_relaxed);
	g_presGammaOff.store(0, std::memory_order_relaxed);
	g_gammaMidLast.store(128u, std::memory_order_relaxed);
	g_paceDepthMin.store(99u, std::memory_order_relaxed);
	g_paceDepthMax.store(0u, std::memory_order_relaxed);
	g_paceDepthLast.store(0u, std::memory_order_relaxed);
	for (auto &r : g_replayGate) r.store(0, std::memory_order_relaxed);
	g_visFogEn.store(0, std::memory_order_relaxed);
	g_visFogOff.store(0, std::memory_order_relaxed);
	g_visFogTmMask.store(0, std::memory_order_relaxed);
	g_visFogVmMask.store(0, std::memory_order_relaxed);
	g_visFogCol.store(0, std::memory_order_relaxed);
	g_visFogStartBits.store(0, std::memory_order_relaxed);
	g_visFogEndBits.store(0, std::memory_order_relaxed);
	for (auto &p : g_visPsKind) p.store(0, std::memory_order_relaxed);
	g_visMsaaAt.store(0, std::memory_order_relaxed);
	g_visStencilEn.store(0, std::memory_order_relaxed);
	g_visBlitGamma.store(0, std::memory_order_relaxed);
	g_visMsaaCount.store(1u, std::memory_order_relaxed);
	g_visRtW.store(0u, std::memory_order_relaxed);
	g_visRtH.store(0u, std::memory_order_relaxed);
	g_visMsaa2dOn.store(0, std::memory_order_relaxed);
	g_visMsaa2dOff.store(0, std::memory_order_relaxed);
}

void DebugSessionSetHwnd(void *hwnd)
{
	g_debugHwnd.store(hwnd, std::memory_order_relaxed);
}

void DebugSessionRecordResetEvent(uint32_t reqW, uint32_t reqH, bool windowed, bool fse,
                                  uint32_t hr, const char *reason)
{
	AcquireSRWLockExclusive(&g_resetLock);
	ResetEventRec &r = g_resetRing[g_resetTotal % kMaxResetRecs];
	r.tickMs   = GetTickCount64();
	r.reqW     = reqW;
	r.reqH     = reqH;
	r.hr       = hr;
	r.windowed = windowed;
	r.fse      = fse;
	_snprintf_s(r.reason, sizeof(r.reason), _TRUNCATE, "%s", reason ? reason : "?");
	++g_resetTotal;
	ReleaseSRWLockExclusive(&g_resetLock);
}

void DebugSessionRecordPresentDetail(uint32_t syncInterval, uint32_t flags, float presMs,
                                     uint32_t paceDepth, bool gammaActive, uint8_t gammaMid,
                                     bool exclusive, uint32_t refreshHz)
{
	if (!IsDebugSessionActive()) return;
	if (syncInterval > 0u) g_presSync1.fetch_add(1u, std::memory_order_relaxed);
	else                   g_presSync0.fetch_add(1u, std::memory_order_relaxed);
	if (flags & 0x200u)    g_presTearOn.fetch_add(1u, std::memory_order_relaxed);
	else                   g_presTearOff.fetch_add(1u, std::memory_order_relaxed);
	// The tearing flag is windowed-only. Alt+Tab and cap changes can occur mid-capture.
	const uint32_t cap = GetMaxFps();
	if (!exclusive && g_cfg.allowTearing && (cap == 0u || cap > refreshHz))
		g_presTearEligible.fetch_add(1u, std::memory_order_relaxed);
	const uint32_t bi = (presMs < 0.5f) ? 0u : (presMs < 2.0f) ? 1u : (presMs < 6.0f) ? 2u
	                  : (presMs < 12.0f) ? 3u : (presMs < 20.0f) ? 4u : 5u;
	g_presHist[bi].fetch_add(1u, std::memory_order_relaxed);
	if (gammaActive) {
		g_presGammaOn.fetch_add(1u, std::memory_order_relaxed);
		g_gammaMidLast.store(gammaMid, std::memory_order_relaxed);
	} else {
		g_presGammaOff.fetch_add(1u, std::memory_order_relaxed);
	}
	if (paceDepth > 0u) {
		g_paceDepthLast.store(paceDepth, std::memory_order_relaxed);
		uint32_t curMin = g_paceDepthMin.load(std::memory_order_relaxed);
		while (paceDepth < curMin && !g_paceDepthMin.compare_exchange_weak(curMin, paceDepth, std::memory_order_relaxed)) {}
		uint32_t curMax = g_paceDepthMax.load(std::memory_order_relaxed);
		while (paceDepth > curMax && !g_paceDepthMax.compare_exchange_weak(curMax, paceDepth, std::memory_order_relaxed)) {}
	}
}

void DebugSessionRecordReplaySkip(uint8_t reason)
{
	if (!IsDebugSessionActive() || reason >= 7u) return;
	g_replayGate[reason].fetch_add(1u, std::memory_order_relaxed);
}

void DebugSessionRecordVisualDraw(bool fogEn, uint32_t fogTm, uint32_t fogVm, float fogStart,
                                  float fogEnd, uint32_t fogCol, uint8_t psKind,
                                  bool msaaAt, bool stencilEn, bool blitGamma)
{
	if (!IsDebugSessionActive()) return;
	if (fogEn) {
		g_visFogEn.fetch_add(1u, std::memory_order_relaxed);
		g_visFogTmMask.fetch_or(1u << (fogTm & 7u), std::memory_order_relaxed);
		g_visFogVmMask.fetch_or(1u << (fogVm & 7u), std::memory_order_relaxed);
		uint32_t sb = 0u, eb = 0u;
		memcpy(&sb, &fogStart, 4u); memcpy(&eb, &fogEnd, 4u);
		g_visFogStartBits.store(sb, std::memory_order_relaxed);
		g_visFogEndBits.store(eb, std::memory_order_relaxed);
		g_visFogCol.store(fogCol, std::memory_order_relaxed);
	} else {
		g_visFogOff.fetch_add(1u, std::memory_order_relaxed);
	}
	if (psKind < 3u) g_visPsKind[psKind].fetch_add(1u, std::memory_order_relaxed);
	if (msaaAt)      g_visMsaaAt.fetch_add(1u, std::memory_order_relaxed);
	if (stencilEn)   g_visStencilEn.fetch_add(1u, std::memory_order_relaxed);
	if (blitGamma)   g_visBlitGamma.fetch_add(1u, std::memory_order_relaxed);
}

void DebugSessionRecordMsaaFrame(uint32_t msaaCount, bool msaa2dActive, uint32_t rtW, uint32_t rtH)
{
	if (!IsDebugSessionActive()) return;
	g_visMsaaCount.store(msaaCount, std::memory_order_relaxed);
	g_visRtW.store(rtW, std::memory_order_relaxed);
	g_visRtH.store(rtH, std::memory_order_relaxed);
	if (msaa2dActive) g_visMsaa2dOn.fetch_add(1u, std::memory_order_relaxed);
	else              g_visMsaa2dOff.fetch_add(1u, std::memory_order_relaxed);
}

void DebugSessionSetDnExtMod(bool extMod)
{
	g_visDnExtMod.store(extMod ? 1u : 0u, std::memory_order_relaxed);
}

void DebugSessionRecordBlitGamma()
{
	if (!IsDebugSessionActive()) return;
	g_visBlitGamma.fetch_add(1u, std::memory_order_relaxed);
}

void DebugSessionRecordFontFallback(const char *reason, uint32_t fmtFlags)
{
	if (!IsDebugSessionActive())
		return;
	char key[44]{};
	if (fmtFlags != 0u)
		_snprintf_s(key, sizeof(key), _TRUNCATE, "%s(0x%X)", reason ? reason : "?", fmtFlags);
	else
		_snprintf_s(key, sizeof(key), _TRUNCATE, "%s", reason ? reason : "?");
	AcquireSRWLockExclusive(&g_extraLock);
	AddBucketLocked(g_fontBuckets, g_fontBucketCnt, key, 0.0f);
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordTexCreate(uint32_t w, uint32_t h, uint32_t fmt, uint32_t mips, float ms)
{
	if (!IsDebugSessionActive())
		return;
	char key[44]{};
	_snprintf_s(key, sizeof(key), _TRUNCATE, "%ux%u_0x%X_m%u", w, h, fmt, mips);
	AcquireSRWLockExclusive(&g_extraLock);
	++g_texTotalCnt;
	g_texTotalMs += ms;
	if (ms > g_texMaxMs) g_texMaxMs = ms;
	AddBucketLocked(g_texBuckets, g_texBucketCnt, key, ms);
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordPassthrough(bool isRhw, bool hasCustShader, bool hasTex1, bool isStrip, bool isOffRt)
{
	if (!IsDebugSessionActive())
		return;
	g_passTot.fetch_add(1u, std::memory_order_relaxed);
	if (isOffRt)            g_passOff.fetch_add(1u, std::memory_order_relaxed);
	else if (isRhw)         g_passRhw.fetch_add(1u, std::memory_order_relaxed);
	else if (hasCustShader) g_passCust.fetch_add(1u, std::memory_order_relaxed);
	else if (hasTex1)       g_passTex1.fetch_add(1u, std::memory_order_relaxed);
	else if (isStrip)       g_passStrip.fetch_add(1u, std::memory_order_relaxed);
	else                    g_passOther.fetch_add(1u, std::memory_order_relaxed);
}

void DebugSessionRecordExecSlow(uint32_t frameSeq, bool isReplay, float totMs, float upBufMs, uint32_t cUpBuf,
                                float upTexMs, uint32_t cUpTex, float retUpMs, uint32_t cRetUp,
                                float retRMs, float retSMs, float retIMs, float retWMs,
                                uint32_t passDraws, uint32_t arenaKB)
{
	if (!IsDebugSessionActive())
		return;
	AcquireSRWLockExclusive(&g_extraLock);
	++g_execSpikeTot;
	if (g_execSpikeCnt < kMaxExecSpikes) {
		g_execSpikes[g_execSpikeCnt++] = {
			frameSeq, isReplay, totMs, upBufMs, cUpBuf, upTexMs, cUpTex,
			retUpMs, cRetUp, retRMs, retSMs, retIMs, retWMs, passDraws, arenaKB
		};
	}
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionTraceExec(const DebugExecSnapshot &s)
{
	if (!g_manualTrace.load(std::memory_order_relaxed)) return;
	AcquireSRWLockExclusive(&g_extraLock);
	if (IsDebugSessionActive()) g_trace.Exec(s);
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordSimCpu(const DebugSimCpuSample &s)
{
	if (!IsDebugSessionActive()) return;
	AcquireSRWLockExclusive(&g_extraLock);
	if (!IsDebugSessionActive()) {
		ReleaseSRWLockExclusive(&g_extraLock);
		return;
	}
	g_breakdown.Record(s, g_trace.Enabled());
	auto &a = g_simCpu;
	if (g_trace.Enabled()) {
		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);
		g_trace.Sim(s, static_cast<uint32_t>((now.QuadPart - g_extraOrigin.QuadPart) * g_usPerCounter));
	}
	// Focused freezes belong in the worst-tick list but not in the normal tick statistics.
	if (!s.longGap) {
		++a.n;
		a.workSum   += s.workMs;     a.paceSum  += s.paceMs;
		a.gameSum   += s.gameMs;     a.sceneSum += s.sceneMs;
		a.endPreSum += s.endToPreMs; a.presSum  += s.presentMs;
		a.waitSum   += s.waitSlotMs; a.texCrSum += s.texCrMs; a.texUpSum += s.texUpMs;
		if (s.workMs     > a.workMax)   a.workMax   = s.workMs;
		if (s.gameMs     > a.gameMax)   a.gameMax   = s.gameMs;
		if (s.sceneMs    > a.sceneMax)  a.sceneMax  = s.sceneMs;
		if (s.endToPreMs > a.endPreMax) a.endPreMax = s.endToPreMs;
		if (s.presentMs  > a.presMax)   a.presMax   = s.presentMs;
		if (s.waitSlotMs > a.waitMax)   a.waitMax   = s.waitSlotMs;
		if (s.workMs     >= 4.0f) ++a.over4ms;
		if (s.workMs     >= 8.0f) ++a.over8ms;
		if (s.waitSlotMs >= 1.0f) ++a.waitOver1ms;
	}
	auto tick = s;
	if (a.lastFrame + 1u == s.frameId && s.vehicleStepCm >= 0.0f && a.lastStepCm >= 0.0f) {
		tick.prevStepCm = a.lastStepCm;
		tick.prevTickMs = a.lastTickMs;
	}
	a.lastFrame = s.frameId;
	a.lastStepCm = s.vehicleStepCm;
	a.lastTickMs = s.workMs + s.paceMs;
	if (a.topCnt < kMaxSimCpuTop) {
		a.top[a.topCnt++] = tick;
	} else {
		uint32_t minIdx = 0u;
		for (uint32_t i = 1u; i < kMaxSimCpuTop; ++i)
			if (a.top[i].workMs < a.top[minIdx].workMs) minIdx = i;
		if (s.workMs > a.top[minIdx].workMs) a.top[minIdx] = tick;
	}
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordMotionFrame(uint32_t movingCnt, uint32_t wheelFb, uint32_t snaps,
                                   float uPrev, float maxCarryCm, float maxCarryDeg)
{
	if (!IsDebugSessionActive()) return;
	AcquireSRWLockExclusive(&g_extraLock);
	auto &m = g_motionAgg;
	++m.frames;
	m.movingSum  += movingCnt;
	if (movingCnt > m.movingMax) m.movingMax = movingCnt;
	m.wheelFbTot += wheelFb;
	m.snapsTot   += snaps;
	if (uPrev < m.uPrevMin) m.uPrevMin = uPrev;
	if (uPrev > m.uPrevMax) m.uPrevMax = uPrev;
	const float au = (uPrev < 0.0f) ? -uPrev : uPrev;
	m.uPrevAbsSum += au;
	if (au > 1e-4f && movingCnt > 0u) ++m.carryFrames;
	if (maxCarryCm  > m.maxCarryCm)  m.maxCarryCm  = maxCarryCm;
	if (maxCarryDeg > m.maxCarryDeg) m.maxCarryDeg = maxCarryDeg;
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordHiZCullSample(uint32_t submitted, uint32_t drawn, float cullPct, bool twoPhase)
{
	if (!IsDebugSessionActive()) return;
	AcquireSRWLockExclusive(&g_extraLock);
	++g_wtiAgg.cullN;
	g_wtiAgg.cullPctSum += cullPct;
	if (cullPct > g_wtiAgg.cullPctMax) g_wtiAgg.cullPctMax = cullPct;
	if (cullPct >= 80.0f) {
		++g_wtiAgg.cullGe80;
		if (submitted >= 64u) ++g_wtiAgg.cullGe80Big;
	}
	const HiZCullSample s{ submitted, drawn, cullPct, twoPhase };
	if (g_wtiAgg.worstCullCnt < 6u) {
		g_wtiAgg.worstCull[g_wtiAgg.worstCullCnt++] = s;
	} else {
		uint32_t minIdx = 0;
		for (uint32_t i = 1; i < 6u; ++i)
			if (g_wtiAgg.worstCull[i].cullPct < g_wtiAgg.worstCull[minIdx].cullPct) minIdx = i;
		if (cullPct > g_wtiAgg.worstCull[minIdx].cullPct) g_wtiAgg.worstCull[minIdx] = s;
	}
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordCpuHiZDepth(float minZ, float avgZ, float maxZ, float nonZeroPct, float ge099Pct, uint32_t nanCnt)
{
	if (!IsDebugSessionActive()) return;
	AcquireSRWLockExclusive(&g_extraLock);
	++g_wtiAgg.cpuHiZN;
	g_wtiAgg.cpuHiZNan += nanCnt;
	if (minZ < g_wtiAgg.cpuMinZ) g_wtiAgg.cpuMinZ = minZ;
	if (maxZ > g_wtiAgg.cpuMaxZ) g_wtiAgg.cpuMaxZ = maxZ;
	g_wtiAgg.cpuAvgZSum += avgZ;
	g_wtiAgg.cpuNzSum   += nonZeroPct;
	g_wtiAgg.cpuGe99Sum += ge099Pct;
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordSbExec(uint8_t hiZPath, bool isReplay, bool fastCam, bool visPrevCleared, uint32_t cpuHiZCutCulled)
{
	if (!IsDebugSessionActive()) return;
	if (hiZPath < 5u) g_sbPath[hiZPath].fetch_add(1u, std::memory_order_relaxed);
	if (isReplay) g_sbReplay.fetch_add(1u, std::memory_order_relaxed);
	if (fastCam) g_sbFastCam.fetch_add(1u, std::memory_order_relaxed);
	if (visPrevCleared) g_sbVisPrevClr.fetch_add(1u, std::memory_order_relaxed);
	if (cpuHiZCutCulled) g_sbCpuCutCulled.fetch_add(cpuHiZCutCulled, std::memory_order_relaxed);
}

void DebugSessionRecordWeaponScroll(uint8_t evKind, int8_t prevSlot, int8_t newSlot, bool inSubtick,
                                    bool padDisabled, bool wheelUp, bool wheelDn, bool cycL, bool cycR)
{
	if (!IsDebugSessionActive()) return;
	AcquireSRWLockExclusive(&g_extraLock);
	auto &s = g_scrollAgg;
	if (evKind == 0u) ++s.deferCnt;
	else if (evKind == 1u) ++s.injectCnt;
	else if (evKind == 2u) { if (inSubtick) ++s.slotSub; else ++s.slotOrig; }
	if (padDisabled) ++s.padDisCnt;
	if (wheelUp) ++s.wUpCnt;
	if (wheelDn) ++s.wDnCnt;
	if (cycL) ++s.cLCnt;
	if (cycR) ++s.cRCnt;
	if (s.sampleCnt < 16u)
		s.samples[s.sampleCnt++] = { evKind, prevSlot, newSlot, inSubtick, padDisabled, wheelUp, wheelDn, cycL, cycR };
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordTexPoolEvent(uint8_t kind)
{
	if (!IsDebugSessionActive() || kind >= 8u) return;
	g_texPoolEvt[kind].fetch_add(1, std::memory_order_relaxed);
}

void DebugSessionRecordVertexAlphaDraw(uint8_t kind)
{
	if (!IsDebugSessionActive() || kind >= 3u) return;
	g_vertAlphaEvt[kind].fetch_add(1, std::memory_order_relaxed);
}

void DebugSessionRecordTexUploadPath(uint8_t kind)
{
	if (!IsDebugSessionActive() || kind >= 3u) return;
	g_texUpPath[kind].fetch_add(1, std::memory_order_relaxed);
}

void DebugSessionRecordPoseGlitch(uint8_t kind, float dtMs, float alpha, float ageMs, float dPosCm, float dDeg,
                                  uint8_t boneIdx, bool isRev, bool isFlip, float extraCm, uint32_t frameSeq, int64_t evalQpc)
{
	if (!IsDebugSessionActive() || kind >= 4u) return;
	const float score = dPosCm * 3.0f + dDeg * 1.5f + extraCm * 5.0f + (isRev ? 40.0f : 0.0f) + (isFlip ? 50.0f : 0.0f);
	const PoseGlitchSample s{ kind, boneIdx, isRev, isFlip, dtMs, alpha, ageMs, dPosCm, dDeg, extraCm, score, frameSeq, evalQpc };
	AcquireSRWLockExclusive(&g_extraLock);
	++g_pwAgg.glitchTot[kind];
	if (g_pwAgg.worstGlitchCnt < 8u) {
		g_pwAgg.worstGlitch[g_pwAgg.worstGlitchCnt++] = s;
	} else {
		uint32_t minIdx = 0u;
		for (uint32_t i = 1u; i < 8u; ++i)
			if (g_pwAgg.worstGlitch[i].score < g_pwAgg.worstGlitch[minIdx].score) minIdx = i;
		if (score > g_pwAgg.worstGlitch[minIdx].score) g_pwAgg.worstGlitch[minIdx] = s;
	}
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionRecordW2dEvent(uint8_t evKind, bool isRhw, bool isVertsOnly, float minX, float minY,
                                float maxX, float maxY, uint32_t prims, uint32_t ancKind, uint32_t ancId)
{
	if (!IsDebugSessionActive()) return;
	AcquireSRWLockExclusive(&g_extraLock);
	if (evKind == 0u) ++g_pwAgg.w2dSupHud;
	else if (evKind == 1u) ++g_pwAgg.w2dXhairGuard;
	else if (evKind == 2u) ++g_pwAgg.w2dClOverflow;
	else if (evKind == 3u) {
		if (isRhw) ++g_pwAgg.w2dTagRhw;
		else if (isVertsOnly) ++g_pwAgg.w2dTagVOnly;
		else ++g_pwAgg.w2dTagOrtho;
		if (ancKind < 5u) ++g_pwAgg.w2dTagByKind[ancKind];
		if (isRhw || isVertsOnly) {
			bool merged = false;
			for (uint32_t i = 0u; i < g_pwAgg.w2dSampleCnt; ++i) {
				auto &sm = g_pwAgg.w2dSamples[i];
				if (sm.isRhw == isRhw && sm.isVertsOnly == isVertsOnly && sm.ancKind == ancKind &&
				    sm.minX - 24.0f <= minX && sm.maxX + 24.0f >= maxX &&
				    sm.minY - 24.0f <= minY && sm.maxY + 24.0f >= maxY) {
					++sm.hits; merged = true; break;
				}
			}
			if (!merged && g_pwAgg.w2dSampleCnt < 8u)
				g_pwAgg.w2dSamples[g_pwAgg.w2dSampleCnt++] = { isRhw, isVertsOnly, minX, minY, maxX, maxY, prims, ancKind, ancId, 1u };
		}
	}
	ReleaseSRWLockExclusive(&g_extraLock);
}

void DebugSessionExtraAppendFlags(std::string &out, int &flags)
{
	const auto lp = mc::retained::ReadLocalLivePoseStats();
	PoseW2dAgg pw{};
	AcquireSRWLockShared(&g_extraLock);
	pw = g_pwAgg;
	ReleaseSRWLockShared(&g_extraLock);
	char line[256]{};
	if (lp.pedPosRev > 0u || lp.pedBoneRev > 3u || lp.pedFlipSnaps > 0u || lp.pedMaxBoneDeg >= 25.0f) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [PED-SKIN-JITTER] posRev=%u boneRev=%u flipSnaps=%u maxJump=%.1fcm maxBone=%.1fdeg bone>=8=%u stale=%.1fms\n",
		            lp.pedPosRev, lp.pedBoneRev, lp.pedFlipSnaps, lp.pedMaxJumpCm, lp.pedMaxBoneDeg, lp.pedBoneJumpGe8, lp.pedMaxStaleMs);
		out += line; ++flags;
	}
	if (lp.weapHandMaxDriftCm >= 2.0f || lp.weapSeqMisses > 0u || lp.weapPosRev > 0u) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [WEAP-DETACH] handDrift=%.1fcm posRev=%u seqMiss=%u maxJump=%.1fcm maxAng=%.1fdeg\n",
		            lp.weapHandMaxDriftCm, lp.weapPosRev, lp.weapSeqMisses, lp.weapMaxJumpCm, lp.weapMaxAngDeg);
		out += line; ++flags;
	}
	if (lp.vehPosRev > 0u || lp.vehAngRev > 0u || lp.vehSeqMisses > 0u) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [VEH-JITTER] posRev=%u angRev=%u seqMiss=%u maxJump=%.1fcm maxAng=%.1fdeg\n",
		            lp.vehPosRev, lp.vehAngRev, lp.vehSeqMisses, lp.vehMaxJumpCm, lp.vehMaxAngDeg);
		out += line; ++flags;
	}
	if (pw.w2dClOverflow > 0u || pw.w2dTagRhw > 50u) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [W2D-HUD-TAG] rhwTagged=%llu vOnlyTagged=%llu clOverflow=%llu xhairGuarded=%llu supHud=%llu\n",
		            static_cast<unsigned long long>(pw.w2dTagRhw), static_cast<unsigned long long>(pw.w2dTagVOnly),
		            static_cast<unsigned long long>(pw.w2dClOverflow), static_cast<unsigned long long>(pw.w2dXhairGuard),
		            static_cast<unsigned long long>(pw.w2dSupHud));
		out += line; ++flags;
	}
	const uint64_t s0 = g_presSync0.load(std::memory_order_relaxed);
	const uint64_t s1 = g_presSync1.load(std::memory_order_relaxed);
	const uint64_t tOn = g_presTearOn.load(std::memory_order_relaxed);
	const uint64_t tOff = g_presTearOff.load(std::memory_order_relaxed);
	const uint64_t h12 = g_presHist[4].load(std::memory_order_relaxed);
	const uint64_t totP = s0 + s1;
	const uint64_t eligible = g_presTearEligible.load(std::memory_order_relaxed);
	if (s1 > 0u || (totP > 40u && h12 * 100u / totP >= 35u && GetMaxFps() == 0u)) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [VSYNC-LOCK] sync0=%llu sync1=%llu tearOn=%llu tearOff=%llu pres12_20ms=%llu/%llu\n",
		            static_cast<unsigned long long>(s0), static_cast<unsigned long long>(s1),
		            static_cast<unsigned long long>(tOn), static_cast<unsigned long long>(tOff),
		            static_cast<unsigned long long>(h12), static_cast<unsigned long long>(totP));
		out += line; ++flags;
	} else if (eligible > 40u && tOn == 0u) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [TEARING-INACTIVE] AllowTearing=1 but 0/%llu eligible presents used DXGI_PRESENT_ALLOW_TEARING\n",
		            static_cast<unsigned long long>(eligible));
		out += line; ++flags;
	}
	const uint64_t repOk = g_replayGate[6].load(std::memory_order_relaxed);
	uint64_t repSkips = 0u; uint32_t topSkip = 0u; uint64_t topSkipVal = 0u;
	for (uint32_t i = 0u; i < 6u; ++i) {
		const uint64_t v = g_replayGate[i].load(std::memory_order_relaxed);
		repSkips += v;
		if (v > topSkipVal) { topSkipVal = v; topSkip = i; }
	}
	if (IsSubTickInterpActive() && repOk == 0u && repSkips > 20u) {
		static constexpr const char *kSkipNames[6] = { "noSlot", "capWait", "presSleep", "gpuPace", "noLiveView", "focusLost" };
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  [REPLAY-BLOCKED] 0 replays executed while Interp=1 (topSkip=%s=%llu, totalSkips=%llu)\n",
		            kSkipNames[topSkip], static_cast<unsigned long long>(topSkipVal), static_cast<unsigned long long>(repSkips));
		out += line; ++flags;
	}
}

void DebugSessionExtraAppendReport(std::string &out)
{
	BucketEntry   fnt[kMaxBuckets]{}, tex[kMaxBuckets]{};
	uint32_t      fntCnt = 0, texCnt = 0, texTot = 0;
	float         texTotMs = 0.0f, texMaxMs = 0.0f;
	ExecSlowEntry spk[kMaxExecSpikes]{};
	uint32_t      spkCnt = 0, spkTot = 0;

	SimCpuAgg simCpu{};
	MotionAgg motAgg{};
	WorldTexIntegrityAgg wti{};
	PoseW2dAgg pw{};
	WeaponScrollAgg sc{};
	DebugFrameTrace trace;
	AcquireSRWLockExclusive(&g_extraLock);
	trace = std::move(g_trace);
	g_manualTrace.store(false, std::memory_order_relaxed);
	fntCnt = g_fontBucketCnt; memcpy(fnt, g_fontBuckets, sizeof(BucketEntry) * fntCnt);
	texCnt = g_texBucketCnt;  memcpy(tex, g_texBuckets,  sizeof(BucketEntry) * texCnt);
	texTot = g_texTotalCnt; texTotMs = g_texTotalMs; texMaxMs = g_texMaxMs;
	spkCnt = g_execSpikeCnt; spkTot = g_execSpikeTot; memcpy(spk, g_execSpikes, sizeof(ExecSlowEntry) * spkCnt);
	simCpu = g_simCpu;
	const int64_t origin = g_extraOrigin.QuadPart;
	motAgg = g_motionAgg;
	wti    = g_wtiAgg;
	pw     = g_pwAgg;
	sc     = g_scrollAgg;
	ReleaseSRWLockExclusive(&g_extraLock);
	g_breakdown.Append(out, trace.Enabled());
	trace.Append(out);

	LARGE_INTEGER freq{};
	QueryPerformanceFrequency(&freq);
	const auto elapsedMs = [origin, freq](int64_t qpc) {
		return qpc > 0 ? static_cast<double>(qpc - origin) * 1000.0 / static_cast<double>(freq.QuadPart) : -1.0;
	};
	const uint64_t pTot   = g_passTot.load(std::memory_order_relaxed);
	const uint64_t pOff   = g_passOff.load(std::memory_order_relaxed);
	const uint64_t pRhw   = g_passRhw.load(std::memory_order_relaxed);
	const uint64_t pCust  = g_passCust.load(std::memory_order_relaxed);
	const uint64_t pTex1  = g_passTex1.load(std::memory_order_relaxed);
	const uint64_t pStrip = g_passStrip.load(std::memory_order_relaxed);
	const uint64_t pOther = g_passOther.load(std::memory_order_relaxed);

	char line[320]{};
	out += "[7b. DEEP BOTTLENECK BREAKDOWN]\n";
	if (pTot > 0) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Passthrough (Sim): total=%llu | 2D_RHW=%llu | 3D_Tex1/Env=%llu | 3D_Strip=%llu | 3D_CustShd=%llu | 3D_Other=%llu | OffRT=%llu\n",
		            static_cast<unsigned long long>(pTot), static_cast<unsigned long long>(pRhw),
		            static_cast<unsigned long long>(pTex1), static_cast<unsigned long long>(pStrip),
		            static_cast<unsigned long long>(pCust), static_cast<unsigned long long>(pOther),
		            static_cast<unsigned long long>(pOff));
		out += line;
	}
	if (fntCnt > 0) {
		out += "  FontAtlas GDI fallbacks:";
		for (uint32_t i = 0; i < fntCnt; ++i) {
			_snprintf_s(line, sizeof(line), _TRUNCATE, " %s=%u", fnt[i].key, fnt[i].count);
			out += line;
		}
		out += "\n";
	}
	if (texTot > 0) {
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  CreateTexture2D (Sim): total=%u sum=%.1fms max=%.2fms |",
		            texTot, texTotMs, texMaxMs);
		out += line;
		for (uint32_t i = 0; i < texCnt; ++i) {
			_snprintf_s(line, sizeof(line), _TRUNCATE, " %s=%u(%.1fms)", tex[i].key, tex[i].count, tex[i].sumMs);
			out += line;
		}
		out += "\n";
	}
	if (spkTot > 0) {
		_snprintf_s(line, sizeof(line), _TRUNCATE, "  ExecSlow (>5ms, %u logged / %u total):\n", spkCnt, spkTot);
		out += line;
		for (uint32_t i = 0; i < spkCnt; ++i) {
			const auto &e = spk[i];
			const float retDr = e.retRMs + e.retSMs + e.retIMs + e.retWMs;
			const float other = e.totMs - (e.upBufMs + e.upTexMs + e.retUpMs + retDr);
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "    seq=%u rep=%d tot=%.1fms | upBuf=%.1f(%u) upTex=%.1f(%u) retUp=%.1f(%u) retDr=%.1f(r=%.1f s=%.1f i=%.1f w=%.1f) other=%.1f | pass=%u arena=%uKB\n",
			            e.frameSeq, e.isReplay ? 1 : 0, e.totMs, e.upBufMs, e.cUpBuf, e.upTexMs, e.cUpTex,
			            e.retUpMs, e.cRetUp, retDr, e.retRMs, e.retSMs, e.retIMs, e.retWMs, other, e.passDraws, e.arenaKB);
			out += line;
		}
	}
	if (simCpu.topCnt > 0u) out += "\n[7d. SIM CPU PHASE BREAKDOWN]\n";
	if (simCpu.n > 0u) {
		const double invN = 1.0 / static_cast<double>(simCpu.n);
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Ticks=%u | Work=%.2fms (max=%.2f >=4ms:%u >=8ms:%u) | PaceSleep=%.2fms | WaitSlot=%.2fms (max=%.2f >=1ms:%u)\n",
		            simCpu.n, simCpu.workSum * invN, simCpu.workMax, simCpu.over4ms, simCpu.over8ms,
		            simCpu.paceSum * invN, simCpu.waitSum * invN, simCpu.waitMax, simCpu.waitOver1ms);
		out += line;
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Phases(avg/max ms): Game+List=%.2f/%.2f | Scene3D+HUD=%.2f/%.2f | End->Pres=%.2f/%.2f | Present=%.2f/%.2f | TexCr=%.2f TexUp=%.2f\n",
		            simCpu.gameSum * invN, simCpu.gameMax, simCpu.sceneSum * invN, simCpu.sceneMax,
		            simCpu.endPreSum * invN, simCpu.endPreMax, simCpu.presSum * invN, simCpu.presMax,
		            simCpu.texCrSum * invN, simCpu.texUpSum * invN);
		out += line;
	}
	if (simCpu.topCnt > 0u) {
		for (uint32_t i = 0; i < simCpu.topCnt; ++i) {
			for (uint32_t j = i + 1u; j < simCpu.topCnt; ++j)
				if (simCpu.top[j].workMs > simCpu.top[i].workMs) { const auto t = simCpu.top[i]; simCpu.top[i] = simCpu.top[j]; simCpu.top[j] = t; }
		}
		out += "  Worst Sim Wall Ticks (gap=1 excluded from averages, sceneStartMs relative to capture):\n";
		for (uint32_t i = 0; i < simCpu.topCnt; ++i) {
			const auto &t = simCpu.top[i];
			if (trace.Enabled()) DebugBreakdown::AppendIncident(out, t);
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "    #%02u f=%llu work=%.2fms (pace=%.1f) | game=%.2f scene=%.2f end2pre=%.2f pres=%.2f wait=%.2f texCr=%.2f texUp=%.2f | r=%u p=%u gap=%d sceneStartMs=%.2f\n",
			            i + 1u, static_cast<unsigned long long>(t.frameId), t.workMs, t.paceMs,
			            t.gameMs, t.sceneMs, t.endToPreMs, t.presentMs, t.waitSlotMs, t.texCrMs, t.texUpMs, t.rigid, t.pass,
			            t.longGap, elapsedMs(t.sceneBeginQpc));
			out += line;
		}
	}
	if (motAgg.frames > 0u) {
		const double invM = 1.0 / static_cast<double>(motAgg.frames);
		out += "\n[7e. MOTION / VEHICLE INTERP FORENSICS]\n";
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Frames=%u | Moving(avg=%.1f max=%u) | WheelParentFB=%u Snaps=%u | C0CarryFrames=%u | uPrev(min=%.3f avgAbs=%.3f max=%.3f) | MaxCarry=%.2fcm / %.2fdeg\n",
		            motAgg.frames, static_cast<double>(motAgg.movingSum) * invM, motAgg.movingMax,
		            motAgg.wheelFbTot, motAgg.snapsTot, motAgg.carryFrames,
		            motAgg.uPrevMin, motAgg.uPrevAbsSum * invM, motAgg.uPrevMax,
		            motAgg.maxCarryCm, motAgg.maxCarryDeg);
		out += line;
	}
	const double avgWorkMs = (simCpu.n > 0u) ? (simCpu.workSum / static_cast<double>(simCpu.n)) : 0.0;
	AppendCpuProfilerReport(out, avgWorkMs, simCpu.top, simCpu.topCnt);

	const uint64_t tpHit = g_texPoolEvt[0].load(std::memory_order_relaxed);
	const uint64_t tpPro = g_texPoolEvt[1].load(std::memory_order_relaxed);
	const uint64_t tpRev = g_texPoolEvt[2].load(std::memory_order_relaxed);
	const uint64_t tpMip = g_texPoolEvt[3].load(std::memory_order_relaxed);
	const uint64_t tpEvi = g_texPoolEvt[4].load(std::memory_order_relaxed);
	const uint64_t tpBud = g_texPoolEvt[5].load(std::memory_order_relaxed);
	const uint64_t tpUnb = g_texPoolEvt[6].load(std::memory_order_relaxed);
	const uint64_t tpFai = g_texPoolEvt[7].load(std::memory_order_relaxed);
	const uint64_t tuStZ = g_texUpPath[0].load(std::memory_order_relaxed);
	const uint64_t tuDtZ = g_texUpPath[1].load(std::memory_order_relaxed);
	const uint64_t tuArn = g_texUpPath[2].load(std::memory_order_relaxed);
	if (wti.cullN > 0u || wti.cpuHiZN > 0u || tpHit > 0u || tuStZ + tuDtZ + tuArn > 0u) {
		out += "\n[7j. WORLD / TEXTURE / HIZ INTEGRITY FORENSICS]\n";
		if (wti.cullN > 0u) {
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "  HiZCull: n=%u avg=%.1f%% max=%.1f%% >=80%%=%u (big>=64:%u) | worst:",
			            wti.cullN, wti.cullPctSum / static_cast<double>(wti.cullN), wti.cullPctMax,
			            wti.cullGe80, wti.cullGe80Big);
			out += line;
			for (uint32_t i = 0; i < wti.worstCullCnt; ++i) {
				const auto &s = wti.worstCull[i];
				_snprintf_s(line, sizeof(line), _TRUNCATE, " [%u/%u=%.0f%% %s]",
				            s.drawn, s.submitted, s.cullPct, s.twoPhase ? "2P" : "1P");
				out += line;
			}
			out += "\n";
		}
		if (wti.cpuHiZN > 0u) {
			const double invH = 1.0 / static_cast<double>(wti.cpuHiZN);
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "  CpuHiZDepth: n=%u min=%.4f avg=%.4f max=%.4f nonZero=%.1f%% >=0.99=%.1f%% NaN=%u | cutCulled=%llu\n",
			            wti.cpuHiZN, wti.cpuMinZ, wti.cpuAvgZSum * invH, wti.cpuMaxZ,
			            wti.cpuNzSum * invH, wti.cpuGe99Sum * invH, wti.cpuHiZNan,
			            static_cast<unsigned long long>(g_sbCpuCutCulled.load(std::memory_order_relaxed)));
			out += line;
		}
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  SbPaths(Dir/Reuse/Flick/2P/1P)=%llu/%llu/%llu/%llu/%llu rep=%llu fastCam=%llu visPrevClr=%llu\n",
		            static_cast<unsigned long long>(g_sbPath[0].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbPath[1].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbPath[2].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbPath[3].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbPath[4].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbReplay.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbFastCam.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_sbVisPrevClr.load(std::memory_order_relaxed)));
		out += line;
		if (g_vertAlphaEvt[0].load(std::memory_order_relaxed) > 0u) {
			// Shows whether the prelit vertex-alpha fix engages on this client and how often
			// RenderWare itself asked for the blend; the rest keep the alpha byte ignored.
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "  VertexAlpha: present=%llu blended=%llu ignoredNoBlend=%llu\n",
			            static_cast<unsigned long long>(g_vertAlphaEvt[0].load(std::memory_order_relaxed)),
			            static_cast<unsigned long long>(g_vertAlphaEvt[1].load(std::memory_order_relaxed)),
			            static_cast<unsigned long long>(g_vertAlphaEvt[2].load(std::memory_order_relaxed)));
			out += line;
		}
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  TexArrayPool: hit=%llu promote=%llu revUpd=%llu mipMig=%llu evict=%llu budgetSkip=%llu unbucket=%llu fail=%llu | TexUp(stZC/detZC/arena)=%llu/%llu/%llu\n",
		            static_cast<unsigned long long>(tpHit), static_cast<unsigned long long>(tpPro),
		            static_cast<unsigned long long>(tpRev), static_cast<unsigned long long>(tpMip),
		            static_cast<unsigned long long>(tpEvi), static_cast<unsigned long long>(tpBud),
		            static_cast<unsigned long long>(tpUnb), static_cast<unsigned long long>(tpFai),
		            static_cast<unsigned long long>(tuStZ), static_cast<unsigned long long>(tuDtZ),
		            static_cast<unsigned long long>(tuArn));
		out += line;
	}
	{
		const auto lp = mc::retained::ReadLocalLivePoseStats();
		if (lp.origSyncs > 0u || lp.subPublishes > 0u || lp.pedHits > 0u || lp.vehHits > 0u) {
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "\n[7k. LOCAL LIVE POSE (100Hz SUBTICK) FORENSICS]\n"
			            "  Syncs: orig=%u subPub=%u | Ped(hit=%u miss=%u maxJump=%.1fcm >=3cm:%u posRev=%u extrap=%u maxStale=%.1fms)\n",
			            lp.origSyncs, lp.subPublishes, lp.pedHits, lp.pedMisses, lp.pedMaxJumpCm,
			            lp.pedJumpGe3cm, lp.pedPosRev, lp.pedExtrapCnt, lp.pedMaxStaleMs);
			out += line;
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "  SkinBones: maxDeg=%.1fdeg >=8deg:%u boneRev=%u flipSnaps=%u | "
			            "Weap(hit=%u seqMiss=%u slots=%u maxJump=%.1fcm maxAng=%.1fdeg posRev=%u handDrift=%.1fcm)\n",
			            lp.pedMaxBoneDeg, lp.pedBoneJumpGe8, lp.pedBoneRev, lp.pedFlipSnaps,
			            lp.weapHits, lp.weapSeqMisses, lp.weapSlotsMax, lp.weapMaxJumpCm,
			            lp.weapMaxAngDeg, lp.weapPosRev, lp.weapHandMaxDriftCm);
			out += line;
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "  Veh(hit=%u seqMiss=%u slots=%u maxJump=%.1fcm maxAng=%.1fdeg posRev=%u angRev=%u) | GlitchTot(PED/SKIN/WEAP/VEH)=%u/%u/%u/%u\n",
			            lp.vehHits, lp.vehSeqMisses, lp.vehSlotsMax, lp.vehMaxJumpCm, lp.vehMaxAngDeg, lp.vehPosRev, lp.vehAngRev,
			            pw.glitchTot[0], pw.glitchTot[1], pw.glitchTot[2], pw.glitchTot[3]);
			out += line;
			for (uint32_t i = 0u; i < pw.worstGlitchCnt; ++i)
				for (uint32_t j = i + 1u; j < pw.worstGlitchCnt; ++j)
					if (pw.worstGlitch[j].score > pw.worstGlitch[i].score) { const auto t = pw.worstGlitch[i]; pw.worstGlitch[i] = pw.worstGlitch[j]; pw.worstGlitch[j] = t; }
			if (pw.worstGlitchCnt > 0u) {
				static constexpr const char *kKindNames[4] = { "PED", "SKIN", "WEAP", "VEH" };
				out += "  Worst Pose/Skin/Veh Glitches:\n";
				for (uint32_t i = 0u; i < pw.worstGlitchCnt; ++i) {
					const auto &g = pw.worstGlitch[i];
					_snprintf_s(line, sizeof(line), _TRUNCATE,
					            "    #%02u %-4s dt=%.2fms a=%.2f age=%.1fms dPos=%.1fcm dDeg=%.1fdeg b=%u rev=%d flip=%d handDrift=%.1fcm seq=%u evalMs=%.2f\n",
					            i + 1u, kKindNames[g.kind & 3u], g.dtMs, g.alpha, g.ageMs, g.dPosCm, g.dDeg,
					            static_cast<unsigned>(g.boneIdx), g.isRev ? 1 : 0, g.isFlip ? 1 : 0, g.extraCm, g.frameSeq, elapsedMs(g.evalQpc));
					out += line;
				}
			}
		}
	}
	if (pw.w2dSupHud > 0u || pw.w2dXhairGuard > 0u || pw.w2dClOverflow > 0u ||
	    pw.w2dTagRhw > 0u || pw.w2dTagVOnly > 0u || pw.w2dTagOrtho > 0u) {
		out += "\n[7l. WORLD2D / HUD REPROJ FORENSICS]\n";
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Guards: supHud=%llu xhairGuarded=%llu clOverflow=%llu | Tagged: RHW=%llu vOnly=%llu Ortho=%llu | AncKind(0/Calc/Ped/Veh/Epi)=%llu/%llu/%llu/%llu/%llu\n",
		            static_cast<unsigned long long>(pw.w2dSupHud), static_cast<unsigned long long>(pw.w2dXhairGuard),
		            static_cast<unsigned long long>(pw.w2dClOverflow), static_cast<unsigned long long>(pw.w2dTagRhw),
		            static_cast<unsigned long long>(pw.w2dTagVOnly), static_cast<unsigned long long>(pw.w2dTagOrtho),
		            static_cast<unsigned long long>(pw.w2dTagByKind[0]), static_cast<unsigned long long>(pw.w2dTagByKind[1]),
		            static_cast<unsigned long long>(pw.w2dTagByKind[2]), static_cast<unsigned long long>(pw.w2dTagByKind[3]),
		            static_cast<unsigned long long>(pw.w2dTagByKind[4]));
		out += line;
		if (pw.w2dSampleCnt > 0u) {
			out += "  Sample Tagged RHW/vOnly Clusters:\n";
			for (uint32_t i = 0u; i < pw.w2dSampleCnt; ++i) {
				const auto &sm = pw.w2dSamples[i];
				_snprintf_s(line, sizeof(line), _TRUNCATE,
				            "    [%u] %s box=(%.0f..%.0f,%.0f..%.0f) p=%u ancK=%u ancId=%u hits=%u\n",
				            i, sm.isRhw ? "RHW" : "vOnly", sm.minX, sm.maxX, sm.minY, sm.maxY,
				            sm.prims, sm.ancKind, sm.ancId, sm.hits);
				out += line;
			}
		}
	}
	if (sc.deferCnt > 0u || sc.injectCnt > 0u || sc.slotOrig > 0u || sc.slotSub > 0u || sc.padDisCnt > 0u) {
		out += "\n[7m. WEAPON SCROLL / SUBTICK INPUT FORENSICS]\n";
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Scroll: defer=%u inject=%u slotChg(orig=%u sub=%u) padDis=%u | Inputs(wUp/wDn/cycL/cycR)=%u/%u/%u/%u\n",
		            sc.deferCnt, sc.injectCnt, sc.slotOrig, sc.slotSub, sc.padDisCnt,
		            sc.wUpCnt, sc.wDnCnt, sc.cLCnt, sc.cRCnt);
		out += line;
		static constexpr const char *kEvNames[3] = { "DEFER", "INJECT", "SLOT" };
		for (uint32_t i = 0u; i < sc.sampleCnt; ++i) {
			const auto &e = sc.samples[i];
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "    [%02u] %-6s slot=%d->%d sub=%d padDis=%d w=%d/%d cyc=%d/%d\n",
			            i + 1u, kEvNames[(e.evKind < 3u) ? e.evKind : 0u],
			            static_cast<int>(e.prevSlot), static_cast<int>(e.newSlot),
			            e.inSub ? 1 : 0, e.padDis ? 1 : 0, e.wUp ? 1 : 0, e.wDn ? 1 : 0,
			            e.cL ? 1 : 0, e.cR ? 1 : 0);
			out += line;
		}
	}
	// [7n] Present / FPS-Cap / Replay-Gate Forensics (zero gameplay cost)
	{
		const uint64_t s0 = g_presSync0.load(std::memory_order_relaxed), s1 = g_presSync1.load(std::memory_order_relaxed);
		const uint64_t tOn = g_presTearOn.load(std::memory_order_relaxed), tOff = g_presTearOff.load(std::memory_order_relaxed);
		uint32_t effSim = 0u, presStride = 0u;
		ComputeSimPacing(g_cfg.simHz, GetMaxFps(), effSim, presStride);
		const uint32_t pdMin = g_paceDepthMin.load(std::memory_order_relaxed);
		const uint32_t pdMax = g_paceDepthMax.load(std::memory_order_relaxed);
		const uint32_t pdLast = g_paceDepthLast.load(std::memory_order_relaxed);
		out += "\n[7n. PRESENT / FPS-CAP / REPLAY-GATE FORENSICS]\n";
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Present: sync0=%llu sync1=%llu tearOn=%llu tearOff=%llu | Hist(<0.5/0.5-2/2-6/6-12/12-20/>20ms)=%llu/%llu/%llu/%llu/%llu/%llu\n",
		            static_cast<unsigned long long>(s0), static_cast<unsigned long long>(s1),
		            static_cast<unsigned long long>(tOn), static_cast<unsigned long long>(tOff),
		            static_cast<unsigned long long>(g_presHist[0].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_presHist[1].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_presHist[2].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_presHist[3].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_presHist[4].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_presHist[5].load(std::memory_order_relaxed)));
		out += line;
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Pacing: cfgSim=%u cap=%u effSim=%u stride=%u interp=%d | GpuPaceDepth(min/max/last)=%u/%u/%u\n",
		            g_cfg.simHz, GetMaxFps(), effSim, presStride, IsSubTickInterpActive() ? 1 : 0,
		            (pdMin <= 16u) ? pdMin : 0u, pdMax, pdLast);
		out += line;
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  ReplayGate: execOk=%llu | skip(noSlot=%llu capWait=%llu presSleep=%llu gpuPace=%llu noLive=%llu focus=%llu)\n",
		            static_cast<unsigned long long>(g_replayGate[6].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_replayGate[0].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_replayGate[1].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_replayGate[2].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_replayGate[3].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_replayGate[4].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_replayGate[5].load(std::memory_order_relaxed)));
		out += line;
	}
	// [7o] Visual State: Fog / Gamma / MSAA / Stencil / Prelight
	{
		float fs = 0.0f, fe = 0.0f;
		const uint32_t fsb = g_visFogStartBits.load(std::memory_order_relaxed);
		const uint32_t feb = g_visFogEndBits.load(std::memory_order_relaxed);
		memcpy(&fs, &fsb, 4u); memcpy(&fe, &feb, 4u);
		out += "\n[7o. VISUAL STATE: FOG / GAMMA / MSAA / STENCIL / PRELIGHT]\n";
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Fog: en=%llu off=%llu tmMask=0x%X vmMask=0x%X lastRange=%.1f..%.1f col=0x%08X shaderFogCfg=%d\n",
		            static_cast<unsigned long long>(g_visFogEn.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visFogOff.load(std::memory_order_relaxed)),
		            g_visFogTmMask.load(std::memory_order_relaxed), g_visFogVmMask.load(std::memory_order_relaxed),
		            fs, fe, g_visFogCol.load(std::memory_order_relaxed), g_cfg.shaderFog ? 1 : 0);
		out += line;
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Shaders: FFP=%llu SM1/2=%llu SM3=%llu | MsaaAT=%llu StencilEn(radar)=%llu BlitGamma=%llu\n",
		            static_cast<unsigned long long>(g_visPsKind[0].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visPsKind[1].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visPsKind[2].load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visMsaaAt.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visStencilEn.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visBlitGamma.load(std::memory_order_relaxed)));
		out += line;
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Gamma: active=%llu off=%llu mid=%u/255 | MSAA=%ux rt=%ux%u msaa2d(on/off)=%llu/%llu | DnExtMod=%u\n",
		            static_cast<unsigned long long>(g_presGammaOn.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_presGammaOff.load(std::memory_order_relaxed)),
		            g_gammaMidLast.load(std::memory_order_relaxed),
		            g_visMsaaCount.load(std::memory_order_relaxed),
		            g_visRtW.load(std::memory_order_relaxed), g_visRtH.load(std::memory_order_relaxed),
		            static_cast<unsigned long long>(g_visMsaa2dOn.load(std::memory_order_relaxed)),
		            static_cast<unsigned long long>(g_visMsaa2dOff.load(std::memory_order_relaxed)),
		            g_visDnExtMod.load(std::memory_order_relaxed));
		out += line;
	}
	// [7p] Display / Window / DPI / Reset History (one-shot at report finalize)
	{
		out += "\n[7p. DISPLAY / WINDOW / DPI / RESET HISTORY]\n";
		DEVMODEW dm{}; dm.dmSize = sizeof(dm);
		const bool hasDm = EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) != FALSE;
		HDC hdc = GetDC(nullptr);
		const int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
		if (hdc) ReleaseDC(nullptr, hdc);
		int dwmEn = -1;
		if (HMODULE hDwm = LoadLibraryA("dwmapi.dll")) {
			using DwmIsCompFn = HRESULT(WINAPI *)(BOOL *);
			if (auto fn = reinterpret_cast<DwmIsCompFn>(GetProcAddress(hDwm, "DwmIsCompositionEnabled"))) {
				BOOL b = FALSE;
				if (SUCCEEDED(fn(&b))) dwmEn = b ? 1 : 0;
			}
			FreeLibrary(hDwm);
		}
		HWND hwnd = static_cast<HWND>(g_debugHwnd.load(std::memory_order_relaxed));
		const bool hasWindow = hwnd && IsWindow(hwnd);
		RECT cr{}, wr{};
		LONG style = 0, exStyle = 0;
		if (hasWindow) {
			GetClientRect(hwnd, &cr);
			GetWindowRect(hwnd, &wr);
			style = GetWindowLongA(hwnd, GWL_STYLE);
			exStyle = GetWindowLongA(hwnd, GWL_EXSTYLE);
		}
		_snprintf_s(line, sizeof(line), _TRUNCATE,
		            "  Desktop=%ux%u@%uHz DPI=%d(%.0f%%) DWM=%d | Client=%ldx%ld WinRect=(%ld,%ld..%ld,%ld) Style=0x%08lX Ex=0x%08lX\n",
		            hasDm ? dm.dmPelsWidth : 0u, hasDm ? dm.dmPelsHeight : 0u, hasDm ? dm.dmDisplayFrequency : 0u,
		            dpi, static_cast<double>(dpi) * 100.0 / 96.0, dwmEn,
		            cr.right - cr.left, cr.bottom - cr.top, wr.left, wr.top, wr.right, wr.bottom,
		            static_cast<unsigned long>(style), static_cast<unsigned long>(exStyle));
		out += line;
		// Desktop above is the primary output; the game can use an output with another cadence.
		struct DisplayReport {
			std::string &out;
			HMONITOR game;

			static BOOL CALLBACK Append(HMONITOR monitor, HDC, LPRECT rect, LPARAM context)
			{
				auto &report = *reinterpret_cast<DisplayReport *>(context);
				MONITORINFOEXW info{};
				info.cbSize = sizeof(info);
				if (!GetMonitorInfoW(monitor, &info)) return TRUE;
				DEVMODEW mode{};
				mode.dmSize = sizeof(mode);
				const bool hasMode = EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) != FALSE;
				char entry[256]{};
				_snprintf_s(entry, sizeof(entry), _TRUNCATE,
				            "  Monitor=%ux%u@%uHz rect=(%ld,%ld..%ld,%ld) primary=%d game=%d\n",
				            hasMode ? mode.dmPelsWidth : 0u, hasMode ? mode.dmPelsHeight : 0u, hasMode ? mode.dmDisplayFrequency : 0u,
				            rect->left, rect->top, rect->right, rect->bottom,
				            (info.dwFlags & MONITORINFOF_PRIMARY) != 0u, report.game == monitor);
				report.out += entry;
				return TRUE;
			}
		} displays{out, hasWindow ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) : nullptr};
		EnumDisplayMonitors(nullptr, nullptr, DisplayReport::Append, reinterpret_cast<LPARAM>(&displays));
		ResetEventRec recs[kMaxResetRecs]{};
		uint32_t totRes = 0u;
		AcquireSRWLockShared(&g_resetLock);
		totRes = g_resetTotal;
		const uint32_t cntRes = (totRes < kMaxResetRecs) ? totRes : kMaxResetRecs;
		const uint32_t startRes = (totRes >= kMaxResetRecs) ? (totRes - kMaxResetRecs) : 0u;
		for (uint32_t i = 0u; i < cntRes; ++i)
			recs[i] = g_resetRing[(startRes + i) % kMaxResetRecs];
		ReleaseSRWLockShared(&g_resetLock);
		_snprintf_s(line, sizeof(line), _TRUNCATE, "  ResetHistory (total=%u, showing last %u):\n", totRes, cntRes);
		out += line;
		for (uint32_t i = 0u; i < cntRes; ++i) {
			const auto &r = recs[i];
			_snprintf_s(line, sizeof(line), _TRUNCATE,
			            "    [%02u] t=%llums %ux%u win=%d fse=%d hr=0x%08X reason=%s\n",
			            i + 1u, static_cast<unsigned long long>(r.tickMs), r.reqW, r.reqH,
			            r.windowed ? 1 : 0, r.fse ? 1 : 0, r.hr, r.reason);
			out += line;
		}
	}
	// [7q] Loaded non-Windows mods (.asi / game-folder .dll) - one-shot snapshot at report finalize
	{
		out += "\n[7q. LOADED MODS / ASI / GAME DLL INVENTORY]\n";
		char winDir[MAX_PATH]{};
		const UINT length = GetWindowsDirectoryA(winDir, MAX_PATH);
		const UINT winLen = length < MAX_PATH ? length : 0u;
		HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
		if (snap != INVALID_HANDLE_VALUE) {
			MODULEENTRY32 me{}; me.dwSize = sizeof(me);
			uint32_t listed = 0u, skippedWin = 0u;
			if (Module32First(snap, &me)) {
				do {
					if (winLen > 0u && _strnicmp(me.szExePath, winDir, winLen) == 0) { ++skippedWin; continue; }
					if (listed < 64u) {
						_snprintf_s(line, sizeof(line), _TRUNCATE, "  %-34s %6u KB  base=0x%08X\n",
						            me.szModule, static_cast<unsigned>(me.modBaseSize / 1024u),
						            static_cast<unsigned>(reinterpret_cast<uintptr_t>(me.modBaseAddr)));
						out += line;
					}
					++listed;
				} while (Module32Next(snap, &me));
			}
			CloseHandle(snap);
			_snprintf_s(line, sizeof(line), _TRUNCATE, "  (non-Windows modules=%u, Windows system DLLs skipped=%u)\n", listed, skippedWin);
			out += line;
		}
	}
	out += "\n";
}

} // namespace mc
