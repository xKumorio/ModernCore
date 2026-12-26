// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #26: Audio stuttering, visual stutter, and FPS drops at PedTick=500.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>

#include "sim/subtick_policy.h"
#include "sim/cpu_opt_gta.h"
#include "sim/world_priority_budget.h"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "[FAIL] ");
		vfprintf(stderr, fmt, ap);
		fprintf(stderr, "\n");
		va_end(ap);
	}
}

struct SimRunResult {
	int      fullFrames      = 0;
	int      subTicks        = 0;
	int      audioCalls      = 0;
	int      earlySubtickAudioCalls = 0;
	double   avgSimHz        = 0.0;
	double   avgPedHz        = 0.0;
	double   maxSimDtMs      = 0.0;
	double   kernelSleepMs   = 0.0;
	double   busySpinMs      = 0.0;
};

// Deterministic 1-second simulation of HookedIdle() pacing with real QPC=10MHz units
// and the exact PacerWaitUntil() fineWake (minSleep=1000us, spinGuard=600us) invariant.
SimRunResult SimulateSubtickLoop(uint32_t simHz, uint32_t pedTickHz, int64_t origIdleUs, int64_t subTickBaseUs,
                                 int64_t audioCostUs, bool fineWake = true, int64_t durationUs = 1000000LL,
                                 int64_t nativeAudioOffsetUs = 0)
{
	constexpr int64_t kQpcFreq         = 10000000LL; // 10 ticks per us
	constexpr int64_t kMinSafeUs       = 1015LL;
	constexpr int64_t kRenderHeadroomUs = 350LL;
	const int64_t minSafeTicks   = (kQpcFreq * kMinSafeUs) / 1000000LL;
	const int64_t renderHeadroom = (kQpcFreq * kRenderHeadroomUs) / 1000000LL;
	const int64_t renderInterval = kQpcFreq / static_cast<int64_t>(simHz);
	const int64_t simInterval    = (std::max)(minSafeTicks, kQpcFreq / static_cast<int64_t>(pedTickHz));
	const int64_t gridInterval   = (std::min)(simInterval, renderInterval);
	const int     maxSubticks    = (std::min)(64, (std::max)(2, static_cast<int>(pedTickHz / simHz) + 2));
	const int64_t endQpc         = (kQpcFreq * durationUs) / 1000000LL;

	int64_t nowQpc          = 0;
	int64_t nextSimQpc      = 0;
	int64_t nextRenderQpc   = 0;
	int64_t lastTimerQpc    = 0;
	int64_t lastFullStart   = -1;
	int64_t lastFullDurQpc  = 0;
	int64_t emaSubDurQpc    = 0;
	int64_t lastAudioQpc    = 0;
	int64_t lastNativeAudioQpc = 0;
	int64_t kernelSleepQpc  = 0;
	int64_t busySpinQpc     = 0;
	int     simTicksSinceR  = 0;
	uint8_t heavySubProbe   = 0u;
	bool overduePlayerWindow = false;
	SimRunResult res{};

	while (nowQpc < endQpc) {
		if (nextSimQpc == 0 && nextRenderQpc == 0 && res.fullFrames == 0) {
			nextSimQpc = nowQpc;
			nextRenderQpc = nowQpc;
		}
		const auto step = mc::sim::DecideSubtickStep(
			nowQpc, nextSimQpc, nextRenderQpc, lastTimerQpc, minSafeTicks,
			gridInterval, renderInterval, emaSubDurQpc, renderHeadroom, simTicksSinceR, maxSubticks, overduePlayerWindow);

		if (step.waitTargetQpc > nowQpc) {
			const int64_t rem = step.waitTargetQpc - nowQpc;
			const auto plan = mc::sim::ComputePacerWaitPlan(rem, kQpcFreq, fineWake);
			if (plan.shouldSleep) {
				kernelSleepQpc += (rem - plan.spinGuardQpc);
				busySpinQpc    += plan.spinGuardQpc;
			} else {
				busySpinQpc += rem;
			}
			nowQpc = step.waitTargetQpc;
		}

		if (step.dueForRender) {
			const int64_t tStart = nowQpc;
			if (lastFullStart >= 0) {
				const double dtMs = static_cast<double>(tStart - lastFullStart) * 1000.0 / static_cast<double>(kQpcFreq);
				if (dtMs > res.maxSimDtMs) res.maxSimDtMs = dtMs;
			}
			lastFullStart = tStart;
			lastTimerQpc  = tStart;
			lastNativeAudioQpc = tStart + nativeAudioOffsetUs * (kQpcFreq / 1000000LL);
			lastAudioQpc = lastNativeAudioQpc;
			++res.audioCalls;
			simTicksSinceR = 0;

			nowQpc += (kQpcFreq * origIdleUs) / 1000000LL;
			const int64_t tEnd = nowQpc;
			lastFullDurQpc = tEnd - tStart;
			++res.fullFrames;

			overduePlayerWindow = mc::sim::AdvanceSubtickAfterFullIdle(
				true, pedTickHz, simHz, simHz, kQpcFreq,
				tStart, tEnd, lastFullDurQpc, simInterval, renderInterval, gridInterval,
				minSafeTicks, renderHeadroom, emaSubDurQpc, heavySubProbe,
				nextRenderQpc, nextSimQpc);
		} else {
			const int64_t simStart = nowQpc;
			lastTimerQpc = simStart;
			int64_t durUs = subTickBaseUs;
			const int64_t audioQpc = simStart + durUs * (kQpcFreq / 1000000LL);
			if (mc::sim::ShouldRunSubtickAudioService(audioQpc, lastAudioQpc, kQpcFreq)) {
				if (!mc::sim::ShouldRunSubtickAudioService(audioQpc, lastNativeAudioQpc, kQpcFreq))
					++res.earlySubtickAudioCalls;
				lastAudioQpc = audioQpc;
				++res.audioCalls;
				durUs += audioCostUs;
			}
			nowQpc += (kQpcFreq * durUs) / 1000000LL;
			const int64_t subDur = nowQpc - simStart;
			emaSubDurQpc = mc::sim::UpdateSubtickEmaDur(emaSubDurQpc, subDur, renderInterval, kQpcFreq);
			++simTicksSinceR;
			++res.subTicks;
			nextSimQpc = (simStart - nextSimQpc > gridInterval / 2LL) ? (simStart + gridInterval) : (nextSimQpc + gridInterval);
		}
	}

	const double sec = static_cast<double>(durationUs) / 1000000.0;
	res.avgSimHz      = static_cast<double>(res.fullFrames) / sec;
	res.avgPedHz      = static_cast<double>(res.fullFrames + res.subTicks) / sec;
	res.kernelSleepMs = static_cast<double>(kernelSleepQpc) * 1000.0 / static_cast<double>(kQpcFreq);
	res.busySpinMs    = static_cast<double>(busySpinQpc) * 1000.0 / static_cast<double>(kQpcFreq);
	return res;
}

void TestPedTick500AudioStorm()
{
	// Fast PC at SimHz=100, PedTick=500: CAudioEngine::Service() must stay <= 120 Hz (NOT 500 Hz DirectSound storm!),
	// while still achieving full ~500 Hz local ped physics and exact 100 Hz world Sim.
	const SimRunResult r = SimulateSubtickLoop(100u, 500u, 2000LL, 800LL, 450LL, true);
	Check(r.audioCalls <= 120,
	      "PedTick=500 audio storm: CAudioEngine::Service called %d times/s (expected <= 120 Hz)", r.audioCalls);
	Check(r.avgSimHz >= 98.0 && r.avgSimHz <= 102.0,
	      "PedTick=500 fast PC SimHz drift: got %.1f Hz (expected ~100 Hz)", r.avgSimHz);
	Check(r.avgPedHz >= 450.0,
	      "PedTick=500 fast PC must still deliver high ped tickrate: got %.1f Hz", r.avgPedHz);
}

void TestIssue259AudioAfterLateGameProcessing()
{
	// Idle services audio after game processing. Render and the next short player step can end inside its 9 ms floor.
	const auto late = SimulateSubtickLoop(100u, 100u, 18000LL, 3200LL, 600LL, true, 1000000LL, 14100LL);
	std::printf("#259 late audio fixture: world=%d player=%d audio=%d extra-before-9ms=%d\n",
	            late.fullFrames, late.subTicks, late.audioCalls, late.earlySubtickAudioCalls);
	Check(late.earlySubtickAudioCalls == 0 && late.subTicks >= 40 && late.audioCalls == late.fullFrames,
	      "#259 late native audio was repeated early, or player physics was dropped");
	const auto longScene = SimulateSubtickLoop(100u, 100u, 18000LL, 3200LL, 600LL, true, 1000000LL, 4000LL);
	Check(!longScene.earlySubtickAudioCalls && longScene.audioCalls > longScene.fullFrames,
	      "#259 a long render still needs audio service after the minimum interval");
}

void TestPedTick500MidRangeRenderBudgetAndSleep()
{
	// Mid-range SA-MP server (origIdle=4.0ms, subtick=2.0ms without audio):
	// Must NOT overrun 10ms render deadline (SimHz stays ~100 Hz, maxSimDt <= 11.5ms) and must yield OS sleep!
	const SimRunResult r = SimulateSubtickLoop(100u, 500u, 4000LL, 2000LL, 450LL, true);
	Check(r.audioCalls <= 120,
	      "PedTick=500 mid-range audio storm: %d calls/s (expected <= 120)", r.audioCalls);
	Check(r.avgSimHz >= 98.0,
	      "PedTick=500 mid-range SimHz dropped to %.1f Hz (expected >= 98 Hz)", r.avgSimHz);
	Check(r.maxSimDtMs <= 11.5,
	      "PedTick=500 mid-range render deadline overrun: maxSimDt=%.2f ms (expected <= 11.5 ms)", r.maxSimDtMs);
	Check(r.kernelSleepMs >= 100.0,
	      "PedTick=500 mid-range SimThread core starvation: kernelSleep=%.1f ms/s (expected >= 100 ms/s)", r.kernelSleepMs);
	// Mid-range SA-MP server (origIdle=4.0ms, subtick=2.4ms without audio):
	// Without subReserve guard, 4.0 + 2.4 + 2.4 = 8.8ms leaves 1.2ms > 1.0ms so a 3rd subtick launches and
	// overruns 10.0ms to 11.2ms every frame (visual stutter & 0ms kernel sleep)!
	const SimRunResult r2 = SimulateSubtickLoop(100u, 500u, 4000LL, 2400LL, 450LL, true);
	Check(r2.avgSimHz >= 98.0,
	      "PedTick=500 overrun case SimHz dropped to %.1f Hz (expected >= 98 Hz)", r2.avgSimHz);
	Check(r2.maxSimDtMs <= 11.5,
	      "PedTick=500 overrun case maxSimDt=%.2f ms (expected <= 11.5 ms)", r2.maxSimDtMs);
	Check(r2.kernelSleepMs >= 50.0,
	      "PedTick=500 overrun case kernelSleep=%.1f ms/s (expected >= 50 ms/s)", r2.kernelSleepMs);
}

void TestPedTick500CpuBoundNoCollapse()
{
	// #75248 laptop/weak CPU reproduction (origIdle=10.5ms, subtick=5.5ms, SimHz=100, PedTick=500):
	// Must NOT stack heavy 5.5ms subticks on top of 10.5ms frames and collapse SimHz from 95 -> 56 Hz!
	const SimRunResult r = SimulateSubtickLoop(100u, 500u, 10500LL, 5500LL, 500LL, true);
	Check(r.avgSimHz >= 85.0,
	      "#75248 PedTick=500 CPU-bound collapse: SimHz=%.1f Hz (expected >= 85 Hz, unpatched ~56-62 Hz)", r.avgSimHz);
	Check(r.audioCalls <= 120,
	      "#75248 PedTick=500 CPU-bound audio calls=%d (expected <= 120)", r.audioCalls);
}

void TestNoEmptyCpuBoundWindow()
{
	// A 13 ms full frame is already late. At 500 Hz the first 2.85 ms sample exceeds
	// the remaining subtick window after the timer guard, even though it is below 4 ms.
	const auto r = SimulateSubtickLoop(100u, 500u, 13000LL, 2400LL, 450LL, true);
	Check(r.avgSimHz >= 75.0 && r.avgPedHz >= 75.0,
	      "Empty window throttled full frames: sim=%.1f ped=%.1f", r.avgSimHz, r.avgPedHz);
	Check(r.kernelSleepMs <= 10.0, "Empty window slept %.1f ms/s", r.kernelSleepMs);
	Check(r.audioCalls <= 120, "Audio service storm: %d", r.audioCalls);

	const auto fit = SimulateSubtickLoop(100u, 350u, 13000LL, 2400LL, 450LL, true);
	Check(fit.avgPedHz >= 115.0 && fit.audioCalls <= 120, "Fitting subticks lost: ped=%.1f", fit.avgPedHz);

	// At 10 MHz the 500 Hz window holds 33,650 ticks. Equality means render is due.
	uint8_t probe = 0;
	int64_t nextFull = 0, nextSim = 0;
	for (int64_t ema = 19999; ema <= 20001; ++ema) {
		const bool late = mc::sim::AdvanceSubtickAfterFullIdle(true, 500, 100, 100, 10000000,
			100000, 230000, 130000, 20000, 100000, 20000, 10150, 3500, ema, probe, nextFull, nextSim);
		const auto d = mc::sim::DecideSubtickStep(230000, nextSim, nextFull, 229000,
			10150, 20000, 100000, ema, 3500, 0, 7, late);
		Check(d.dueForRender == (ema >= 20000), "wrong deadline decision for EMA %lld", ema);
		Check(d.waitTargetQpc == (ema < 20000 ? 240150 : 239150), "timer guard or empty wait for EMA %lld", ema);
	}
}

void TestIssue259OverdueCrowdWindow()
{
	// Match the report's 100/300 Hz settings and a CPU-bound crowd with one fitting player step.
	const auto r = SimulateSubtickLoop(100u, 300u, 13200LL, 1880LL, 0LL, true);
	std::printf("#259 crowd pacing fixture: world=%.1f Hz ped=%.1f Hz kernelSleep=%.1f ms/s\n",
	            r.avgSimHz, r.avgPedHz, r.kernelSleepMs);
	// The measurement can end after the last world tick and before its player step.
	Check(r.avgSimHz >= 61.0 && r.subTicks >= r.fullFrames - 1 && r.subTicks <= r.fullFrames,
	      "#259 unused player-window time slowed world ticks or dropped a fitting player step");
	Check(r.kernelSleepMs < 55.0, "#259 overdue world spent %.1f ms/s in kernel sleep", r.kernelSleepMs);
}

void TestPedTick100AndCbugInvariantsPreserved()
{
	// Invariant 1: SimHz=20 + PedTick=100 (classic C-bug / low-SimHz mode) MUST keep 100 Hz ped physics + 100 Hz audio.
	const SimRunResult rLow = SimulateSubtickLoop(20u, 100u, 4000LL, 1500LL, 300LL, true);
	Check(rLow.avgSimHz >= 19.0 && rLow.avgSimHz <= 21.0,
	      "SimHz=20 PedTick=100 world SimHz=%.1f (expected ~20 Hz)", rLow.avgSimHz);
	Check(rLow.avgPedHz >= 95.0,
	      "SimHz=20 PedTick=100 ped Hz=%.1f (expected >= 95 Hz)", rLow.avgPedHz);
	Check(rLow.audioCalls >= 90 && rLow.audioCalls <= 115,
	      "SimHz=20 PedTick=100 audio=%d calls/s (expected 90-115 Hz)", rLow.audioCalls);

	// Invariant 2 (#31220): SimHz=100, PedTick=100 CPU-bound heavy subtick (8ms) still suppressed; lightweight (2ms) still runs!
	uint8_t probe = 0u;
	constexpr int64_t kQpcFreq = 10000000LL;
	const int64_t simInt = kQpcFreq / 100LL;
	const int64_t renInt = kQpcFreq / 100LL;
	Check(mc::sim::IsSubtickTooHeavyForCpuBound(100u, 100u, simInt, renInt, 180000LL, 80000LL, probe),
	      "#31220 PedTick=100 heavy 8ms subtick must stay suppressed");
	probe = 0u;
	Check(mc::sim::IsSubtickTooHeavyForCpuBound(100u, 100u, simInt, renInt, 125000LL, 54000LL, probe),
	      "#308 PedTick=100 heavy 5.4ms subtick on 12.5ms frame (>=40% full frame) must stay suppressed");
	probe = 0u;
	Check(!mc::sim::IsSubtickTooHeavyForCpuBound(100u, 100u, simInt, renInt, 190000LL, 46000LL, probe),
	      "#259 PedTick=100 4.6ms subtick on 19ms crowd frame (<40% full frame) must still run");
	probe = 0u;
	Check(!mc::sim::IsSubtickTooHeavyForCpuBound(100u, 100u, simInt, renInt, 180000LL, 20000LL, probe),
	      "PedTick=100 lightweight 2ms subtick on 18ms GPU/Scene frame must still run");

	// Invariant 3: Single 400ms OS hitch spike must NOT poison EMA above 25ms.
	const int64_t emaAfterSpike = mc::sim::UpdateSubtickEmaDur(15000LL, 4000000LL, renInt, kQpcFreq);
	Check(emaAfterSpike <= 100000LL,
	      "Single 400ms hitch poisoned subtick EMA to %.2f ms (expected <= 10.0 ms)",
	      static_cast<double>(emaAfterSpike) / 10000.0);

	// Invariant 4: Production ComputePacerWaitPlan must enforce spinGuard=600/1400 us and minSleep=1000/2000 us.
	const auto fineNoSleep = mc::sim::ComputePacerWaitPlan(10000LL, kQpcFreq, true);
	Check(!fineNoSleep.shouldSleep && fineNoSleep.spinGuardQpc == 6000LL && fineNoSleep.minSleepQpc == 10000LL,
	      "ComputePacerWaitPlan(fineWake=true, 1000us) must not sleep (guard=%lld min=%lld)",
	      fineNoSleep.spinGuardQpc, fineNoSleep.minSleepQpc);
	const auto fineSleep = mc::sim::ComputePacerWaitPlan(25000LL, kQpcFreq, true);
	Check(fineSleep.shouldSleep && fineSleep.sleep100ns == 19000LL,
	      "ComputePacerWaitPlan(fineWake=true, 2500us) must sleep 1900us (got=%lld)", fineSleep.sleep100ns);
	const auto coarseNoSleep = mc::sim::ComputePacerWaitPlan(20000LL, kQpcFreq, false);
	Check(!coarseNoSleep.shouldSleep && coarseNoSleep.spinGuardQpc == 14000LL && coarseNoSleep.minSleepQpc == 20000LL,
	      "ComputePacerWaitPlan(fineWake=false, 2000us) must not sleep (guard=%lld min=%lld)",
	      coarseNoSleep.spinGuardQpc, coarseNoSleep.minSleepQpc);
	const auto coarseSleep = mc::sim::ComputePacerWaitPlan(35000LL, kQpcFreq, false);
	Check(coarseSleep.shouldSleep && coarseSleep.sleep100ns == 21000LL,
	      "ComputePacerWaitPlan(fineWake=false, 3500us) must sleep 2100us (got=%lld)", coarseSleep.sleep100ns);
}

void TestAmazingCrowdLightweightSubtickAndRwxCache()
{
	// #206 Amazing crowd scenario: origIdle=18ms (SimHz=70, PedTick=1000), lightweight local-ped-only subtick=0.8ms.
	// IsSubtickTooHeavyForCpuBound must NOT suppress it, delivering smooth >=90 Hz local ped physics with no slow-mo.
	const SimRunResult r = SimulateSubtickLoop(70u, 1000u, 18000LL, 800LL, 300LL, true);
	Check(r.avgPedHz >= 90.0,
	      "#206 Amazing crowd lightweight subtick (0.8ms on 18ms origIdle) must sustain >= 90 Hz ped ticks (got %.1f)",
	      r.avgPedHz);

	// #206 VirtualProtect RWX page cache unit checks: single-page hit, eviction on protect change, cross-page safety.
	mc::sim::RwxPageCache cache{};
	uintptr_t page = 0u;
	Check(mc::sim::RwxPageCache::IsSinglePage(0x005E92F4u, 5u, page) && page == 0x005E9000u,
	      "RwxPageCache must classify 0x5E92F4+5 as single page 0x5E9000");
	Check(!cache.Contains(page), "Empty cache must miss");
	cache.Insert(page);
	Check(cache.Contains(page), "Inserted RWX page must hit");
	uintptr_t crossPage = 0u;
	Check(!mc::sim::RwxPageCache::IsSinglePage(0x005E9FFEu, 5u, crossPage),
	      "Cross-page range must NOT be treated as single page");
	cache.EvictRange(0x005E9FFEu, 5u);
	Check(!cache.Contains(page), "EvictRange overlapping cached page must evict it");
}

void TestIssues222_224_225Regressions()
{
	// Issue #225: SimHz=0, MaxFps=0 (uncapped 1:1) with PedTick=1000 must NEVER invent a 100 Hz effBaseHz
	// or engage modePedTick (which dropped uncapped 780 FPS down to 100 FPS).
	const auto m225 = mc::sim::ResolveSubtickMode({
		/*simHz=*/0u, /*capFps=*/0u, /*effPedHz=*/1000u,
		/*decoupledTick=*/true, /*cameraInterp=*/true, /*hasParam=*/true,
		/*canSubDown=*/false, /*canSubPed=*/true, /*cpuBoundPed=*/false
	});
	Check(m225.effBaseHz == 0u && !m225.modePedTick && !m225.modeDown,
	      "#225 SimHz=0 MaxFps=0 PedTick=1000 must stay uncapped 1:1 (effBase=%u ped=%d down=%d)",
	      m225.effBaseHz, m225.modePedTick ? 1 : 0, m225.modeDown ? 1 : 0);

	// SimHz=0 with explicit capFps=60 < PedTick=100 still supports 100 Hz ped physics at 60 FPS cap.
	const auto mCap60 = mc::sim::ResolveSubtickMode({
		0u, 60u, 100u, true, true, true, false, true, false
	});
	Check(mCap60.modePedTick && mCap60.targetSimHz == 100u && mCap60.renderSubmitHz == 60u && !mCap60.clampDuck,
	      "SimHz=0 MaxFps=60 PedTick=100 must run 100 Hz ped at 60 FPS without duck clamp");

	// SimHz=0 with capFps=1000 and PedTick=1000 must NOT engage cpuBoundPed (no GPU replay in 1:1 mode).
	const auto mCap1000 = mc::sim::ResolveSubtickMode({
		0u, 1000u, 1000u, true, true, true, false, true, true
	});
	Check(!mCap1000.modePedTick && !mCap1000.modeDown,
	      "SimHz=0 MaxFps=1000 PedTick=1000 must not engage cpuBoundPed in 1:1 mode");

	// Issue #222: SimHz=100, MaxFps=99 (modeDown at 100 Hz) must NOT enable g_subtickClampDuck
	// (32 ms crouch dwell + standup throttle broke +C at 100 Hz).
	const auto m222 = mc::sim::ResolveSubtickMode({
		100u, 99u, 100u, true, false, true, true, true, false
	});
	Check(m222.modeDown && m222.targetSimHz == 100u && m222.renderSubmitHz == 99u && !m222.clampDuck,
	      "#222 SimHz=100 MaxFps=99 modeDown must NOT clamp duck at 100 Hz (clampDuck=%d)",
	      m222.clampDuck ? 1 : 0);

	// Above 100 Hz (e.g. SimHz=500 MaxFps=100 or SimHz=100 PedTick=500), clampDuck MUST stay enabled.
	const auto mDown500 = mc::sim::ResolveSubtickMode({
		500u, 100u, 100u, true, false, true, true, true, false
	});
	Check(mDown500.modeDown && mDown500.clampDuck, "SimHz=500 MaxFps=100 must keep clampDuck enabled");
	const auto mPed500 = mc::sim::ResolveSubtickMode({
		100u, 0u, 500u, true, true, true, false, true, false
	});
	Check(mPed500.modePedTick && mPed500.targetSimHz == 500u && mPed500.renderSubmitHz == 100u && mPed500.clampDuck,
	      "SimHz=100 PedTick=500 must keep clampDuck enabled");

	// Issue #224: Remote players MUST NOT be skipped unconditionally during PedTick=1000 subticks.
	Check(!mc::sim::ShouldSkipRemotePedControlPolicy(true, false, 10.0f * 10.0f),
	      "#224 nearby remote ped under budget must NOT be skipped");
	Check(!mc::sim::ShouldSkipRemotePedControlPolicy(true, false, 80.0f * 80.0f),
	      "#224 distant remote ped under budget must NOT be skipped");
	Check(!mc::sim::ShouldSkipRemotePedControlPolicy(true, true, 20.0f * 20.0f),
	      "#224 combat-range (20 m) remote ped must NOT be skipped even when over budget");
	Check(mc::sim::ShouldSkipRemotePedControlPolicy(true, true, 30.0f * 30.0f),
	      "#206 distant crowd (> 25 m) remote ped SHOULD yield once over CPU budget");
	Check(!mc::sim::ShouldSkipRemotePedControlPolicy(false, true, 80.0f * 80.0f),
	      "Full world tick must never skip remote ped ProcessControl via subtick guard");
	Check(mc::sim::SubtickPriority0DistSq(true) == 25.0f * 25.0f &&
	      mc::sim::SubtickPriority0DistSq(false) == 10.0f * 10.0f,
	      "Subtick priority radii must preserve 25 m peds and 10 m vehicles/objects");
}

void TestIssue429SubtickChatTransitionPacing()
{
	// #429/#444762: Opening chat while driving (SimHz=60, PedTick=200) must finish the remaining
	// renderInterval before running origIdle() so RenderThread completes alpha->1.0 without a subExit jump.
	const int64_t kFreq = 10000000LL;
	const int64_t kRender60 = kFreq / 60LL; // 16.667 ms
	const int64_t kSim100   = kFreq / 100LL; // 10.0 ms
	const int64_t now0      = 100000000LL;
	const int64_t nextRen   = now0 + (kFreq * 6LL) / 1000LL; // 6 ms left in 60 Hz frame
	Check(mc::sim::ComputeSubtickExitWaitTargetQpc(now0, nextRen, kRender60, kFreq, true, false) == nextRen,
	      "#429 exit mid-frame at 60 Hz must wait until nextRenderQpc");
	Check(mc::sim::ComputeSubtickExitWaitTargetQpc(now0, now0 + (kFreq * 45LL) / 1000LL, kFreq / 20LL, kFreq, true, false) ==
	      now0 + (kFreq * 25LL) / 1000LL,
	      "#429 exit wait at 20 Hz must cap at 25 ms so ESC/chat stays snappy");
	Check(mc::sim::ComputeSubtickExitWaitTargetQpc(now0, nextRen, kRender60, kFreq, false, false) == 0,
	      "#429 inactive subtick must not wait on exit");
	Check(mc::sim::ComputeSubtickExitWaitTargetQpc(now0, nextRen, kRender60, kFreq, true, true) == 0,
	      "#429 teleport/streamGrace must not wait on exit");

	// Closing chat 2 ms after DecoupledLoop's last tick must seed entry clocks from lastDecoupledTickQpc
	// so SubtickEngine never fires an immediate 2 ms zero-sleep origIdle() burst.
	int64_t nextSim = 0, nextRender = 0;
	const int64_t lastTick = now0 - (kFreq * 2LL) / 1000LL;
	mc::sim::ComputeSubtickEntryClocks(now0, lastTick, kSim100, kRender60, nextSim, nextRender);
	Check(nextRender == lastTick + kRender60 && nextSim == lastTick + kSim100,
	      "#429 re-entry 2 ms after DecoupledLoop tick must pace next subtick (+8 ms) and next render (+14.7 ms)");

	// Stale DecoupledLoop tick (>= renderInterval ago) must start immediately at now0.
	mc::sim::ComputeSubtickEntryClocks(now0, now0 - kRender60 - 1000LL, kSim100, kRender60, nextSim, nextRender);
	Check(nextRender == now0 && nextSim == now0,
	      "#429 stale DecoupledLoop tick must start immediately without extra wait");
}

} // namespace

int main()
{
	TestPedTick500AudioStorm();
	TestIssue259AudioAfterLateGameProcessing();
	TestPedTick500MidRangeRenderBudgetAndSleep();
	TestPedTick500CpuBoundNoCollapse();
	TestNoEmptyCpuBoundWindow();
	TestIssue259OverdueCrowdWindow();
	TestPedTick100AndCbugInvariantsPreserved();
	TestAmazingCrowdLightweightSubtickAndRwxCache();
	TestIssues222_224_225Regressions();
	TestIssue429SubtickChatTransitionPacing();
	if (g_fails != 0) {
		fprintf(stderr, "pedtick500_regression: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("pedtick500_regression: PASS (Issue #26/#222/#224/#225 subtick policy, remote-ped sync & C-bug invariants)\n");
	return 0;
}
