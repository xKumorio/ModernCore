// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>
#include <stdint.h>

namespace mc::sim {

// GTA:SA CAudioEngine::Service() (0x507750) updates all DirectSound/WASAPI buffers & mixer locks.
// Rate-limit renderless subtick audio servicing to ~100 Hz (9.0 ms floor so 100 Hz ticks with tiny
// QPC jitter still service every tick, while 500-1000 Hz PedTick never hammers DirectSound at 5-10x).
constexpr int64_t kSubtickAudioMinIntervalUs = 9000LL;

// Pacer sleep/spin split (single source of truth shared between PacerWaitUntil() and regression tests):
// Keeps spinGuard=600/1400 us and minSleep=1000/2000 us so kernel timer overshoots never drop SimHz.
struct PacerWaitPlan {
	int64_t spinGuardQpc = 0;
	int64_t minSleepQpc  = 0;
	int64_t sleep100ns   = 0;
	bool    shouldSleep  = false;
};

inline PacerWaitPlan ComputePacerWaitPlan(int64_t remQpc, int64_t qpcFreq, bool fineWake)
{
	PacerWaitPlan p{};
	if (qpcFreq <= 0 || remQpc <= 0) return p;
	p.spinGuardQpc = (qpcFreq * (fineWake ? 600LL : 1400LL)) / 1000000LL;
	p.minSleepQpc  = (qpcFreq * (fineWake ? 1000LL : 2000LL)) / 1000000LL;
	if (remQpc > p.minSleepQpc) {
		const int64_t sleepTicks = remQpc - p.spinGuardQpc;
		const int64_t s100 = (qpcFreq == 10000000LL)
			? sleepTicks
			: ((sleepTicks / qpcFreq) * 10000000LL + ((sleepTicks % qpcFreq) * 10000000LL) / qpcFreq);
		if (s100 >= 1000LL) {
			p.sleep100ns  = s100;
			p.shouldSleep = true;
		}
	}
	return p;
}

inline bool ShouldRunSubtickAudioService(int64_t nowQpc, int64_t lastAudioQpc, int64_t qpcFreq)
{
	if (qpcFreq <= 0 || lastAudioQpc <= 0)
		return true;
	const int64_t minInterval = (qpcFreq * kSubtickAudioMinIntervalUs) / 1000000LL;
	return (nowQpc - lastAudioQpc) >= minInterval;
}

// Clamp single-tick OS/AV spikes before feeding the subtick duration EMA so one hitch
// never poisons subtick scheduling for dozens of frames.
inline int64_t UpdateSubtickEmaDur(int64_t prevEmaQpc, int64_t rawSubDurQpc, int64_t renderIntervalQpc, int64_t qpcFreq)
{
	if (rawSubDurQpc < 0)
		rawSubDurQpc = 0;
	const int64_t minCap    = (qpcFreq > 0) ? ((qpcFreq * 20LL) / 1000LL) : renderIntervalQpc;
	const int64_t maxSample = (std::max)(renderIntervalQpc, minCap);
	const int64_t clamped   = (std::min)(rawSubDurQpc, maxSample);
	return (prevEmaQpc > 0) ? ((prevEmaQpc * 3LL + clamped) / 4LL) : clamped;
}

inline int64_t SubtickReserve(int64_t gridInterval, int64_t renderInterval,
                               int64_t emaSubDurQpc, int64_t renderHeadroom)
{
	if (emaSubDurQpc > 0)
		return (std::min)(emaSubDurQpc + renderHeadroom, renderInterval);
	return (std::min)(gridInterval / 2LL, renderInterval / 4LL);
}

struct SubtickStepDecision {
	bool    dueForRender  = false;
	int64_t waitTargetQpc = 0;
};

// Decides whether the next tick should be a full origIdle() render frame or a renderless subtick,
// reserving emaSubDurQpc + renderHeadroom so high-PedTick (e.g. 500 Hz) subticks never overrun
// nextRenderQpc and waiting cleanly until nextRenderQpc (enabling OS kernel sleep instead of busy-spin).
inline SubtickStepDecision DecideSubtickStep(int64_t nowQpc, int64_t nextSimQpc, int64_t nextRenderQpc,
                                             int64_t lastTimerQpc, int64_t minSafeTicks,
                                             int64_t gridInterval, int64_t renderInterval,
                                             int64_t emaSubDurQpc, int64_t renderHeadroom,
                                             int simTicksSinceRender, int maxSubticks, bool overduePlayerWindow = false)
{
	int64_t nextSimAt = nextSimQpc;
	if (lastTimerQpc > 0 && nextSimAt < lastTimerQpc + minSafeTicks)
		nextSimAt = lastTimerQpc + minSafeTicks;
	if (nextSimAt < nowQpc)
		nextSimAt = nowQpc;

	const int64_t subReserve = SubtickReserve(gridInterval, renderInterval, emaSubDurQpc, renderHeadroom);

	SubtickStepDecision d{};
	// With no faster player grid, a renderless step can only be the single overdue recovery step.
	// Its reservation is consumed as soon as it finishes, even if it beat the estimated duration.
	const bool recovered = gridInterval == renderInterval && simTicksSinceRender > 0;
	d.dueForRender = recovered || (nextSimAt + subReserve >= nextRenderQpc) || (simTicksSinceRender >= maxSubticks);
	if (d.dueForRender) {
		int64_t minRenderAt = nowQpc;
		if (lastTimerQpc > 0 && minRenderAt < lastTimerQpc + minSafeTicks)
			minRenderAt = lastTimerQpc + minSafeTicks;
		// If another player step cannot fit, unused time in an already-late world tick is not a deadline.
		d.waitTargetQpc = (!recovered && !overduePlayerWindow && nextRenderQpc > minRenderAt) ? nextRenderQpc : minRenderAt;
	} else {
		d.waitTargetQpc = nextSimAt;
	}
	return d;
}

// True when the subtick executing at simStart is the final subtick before the next HookedIdle
// call runs a full origIdle() frame (Game+List+Scene3D+HUD). Lets Camera1000Hz extend its
// playback period across Game+List so running motion never freezes at alpha=1.0 (#429).
inline bool IsLastSubtickBeforeRender(int64_t simStart, int64_t nextSimQpc, int64_t nextRenderQpc,
                                      int64_t minSafeTicks, int64_t gridInterval, int64_t renderInterval,
                                      int64_t emaSubDurQpc, int64_t renderHeadroom,
                                      int simTicksSinceRender, int maxSubticks)
{
	if (gridInterval == renderInterval || (simTicksSinceRender + 1) >= maxSubticks)
		return true;
	int64_t nextAt = (simStart - nextSimQpc > gridInterval / 2LL) ? (simStart + gridInterval) : (nextSimQpc + gridInterval);
	if (nextAt < simStart + minSafeTicks)
		nextAt = simStart + minSafeTicks;
	const int64_t reserve = SubtickReserve(gridInterval, renderInterval, emaSubDurQpc, renderHeadroom);
	return (nextAt + reserve) >= nextRenderQpc;
}

// True when renderless subticks are too expensive relative to the frame budget to stack on top
// of an already CPU-bound full origIdle() frame (prevents SimHz/FPS collapse at both PedTick=100
// [#31220] and PedTick=500 [#75248] while keeping 1-in-32 probing for automatic recovery).
inline bool IsSubtickTooHeavyForCpuBound(uint32_t targetSimHz, uint32_t effBaseHz,
                                         int64_t simInterval, int64_t renderInterval,
                                         int64_t lastFullIdleDurQpc, int64_t emaSubDurQpc,
                                         uint8_t &heavySubProbe)
{
	if (emaSubDurQpc <= 0)
		return false;
	bool heavy = false;
	if (targetSimHz <= effBaseHz) {
		heavy = (emaSubDurQpc >= (simInterval * 7LL) / 10LL) ||
		        (lastFullIdleDurQpc > renderInterval && emaSubDurQpc * 5LL >= lastFullIdleDurQpc * 2LL);
	} else if (lastFullIdleDurQpc > renderInterval) {
		const int64_t renderCap = (renderInterval * 4LL) / 10LL;
		const int64_t idleCap   = (lastFullIdleDurQpc * 55LL) / 100LL;
		heavy = (emaSubDurQpc >= renderCap) || (emaSubDurQpc >= idleCap);
	}
	return heavy && ((++heavySubProbe & 31u) != 0u);
}

// Caps local PedTick rate for GTA:SA physics subsystems sensitive to high tick rates:
// - Sniper rifle (#314): vanilla bullet step loses hit range above 60 Hz.
// - Vehicle / swimming: suspension & swim physics buzz/stumble above 100 Hz.
inline constexpr uint32_t ResolveEffectivePedHz(uint32_t pedTickHz, bool vehicle,
                                                bool swimming, bool sniper) noexcept
{
	if (sniper) return (pedTickHz > 60u) ? 60u : pedTickHz;
	if (vehicle || swimming) return (pedTickHz > 100u) ? 100u : pedTickHz;
	return pedTickHz;
}

// Advances the clock after a full frame and returns whether the next deadline is just a late player window.
inline bool AdvanceSubtickAfterFullIdle(bool modePedTick, uint32_t targetSimHz, uint32_t effBaseHz,
                                        uint32_t renderSubmitHz, int64_t qpcFreq,
                                        int64_t tStart, int64_t tEnd, int64_t lastFullIdleDurQpc,
                                        int64_t simInterval, int64_t renderInterval, int64_t gridInterval,
                                        int64_t minSafeTicks, int64_t renderHeadroom, int64_t emaSubDurQpc,
                                        uint8_t &heavySubProbe, int64_t &nextRenderQpc, int64_t &nextSimQpc)
{
	const bool heavySubTick = IsSubtickTooHeavyForCpuBound(
		targetSimHz, effBaseHz, simInterval, renderInterval, lastFullIdleDurQpc, emaSubDurQpc, heavySubProbe);
	// Engage overdue recovery at 1.25x (12.5ms at 100 Hz) so CPU-bound crowds (#259) recover before dropping into slow-mo.
	if (!heavySubTick && modePedTick && lastFullIdleDurQpc > renderInterval &&
	    (targetSimHz > renderSubmitHz || lastFullIdleDurQpc >= (renderInterval * 5LL) / 4LL)) {
		const int64_t cpuCapWin = (qpcFreq * ((targetSimHz > 100u) ? 12LL : 22LL)) / 1000LL;
		const int64_t oneSubWin = minSafeTicks + ((emaSubDurQpc > 0) ? emaSubDurQpc : (simInterval / 4LL)) + renderHeadroom * 2LL;
		// Keep a 2.0 ms floor on the overdue-frame subtick window so PedTick=1000 does not shrink wantWin below PedTick=500 (#206).
		const int64_t winSimInt = (std::max)(simInterval, qpcFreq / 500LL);
		const int64_t wantWin = (targetSimHz <= renderSubmitHz)
			? (std::min)(renderInterval, oneSubWin)
			: ((lastFullIdleDurQpc < renderInterval * 2LL)
				? (std::min)(renderInterval / 2LL, (std::max)(winSimInt + minSafeTicks + renderHeadroom, emaSubDurQpc + renderHeadroom))
				: ((renderInterval >= cpuCapWin) ? renderInterval
					: (std::min)(cpuCapWin, (std::max)(renderInterval, winSimInt * 3LL + minSafeTicks + renderHeadroom))));
		// An overdue frame only needs a window if DecideSubtickStep can actually fit a tick.
		// The independent minimum interval from the last timer update still applies.
		const int64_t reserve = SubtickReserve(gridInterval, renderInterval, emaSubDurQpc, renderHeadroom);
		const bool usePlayerWindow = minSafeTicks + reserve < wantWin;
		nextRenderQpc = usePlayerWindow ? tEnd + wantWin : tEnd;
		// The full step already consumed time since CTimer ran. DecideSubtickStep guards the actual timestamp.
		nextSimQpc = (targetSimHz <= renderSubmitHz) ? tEnd : tEnd + minSafeTicks;
		return usePlayerWindow;
	} else if (heavySubTick) {
		nextRenderQpc = tEnd;
		nextSimQpc    = tEnd + minSafeTicks;
	} else {
		// A recovered frame can start before the former reservation expires.
		if (tStart < nextRenderQpc || tStart - nextRenderQpc > renderInterval) nextRenderQpc = tStart;
		nextRenderQpc += renderInterval;
		nextSimQpc    = (tStart - nextSimQpc > gridInterval / 2LL) ? (tStart + gridInterval) : (nextSimQpc + gridInterval);
	}
	return false;
}

// Single hysteretic state machine deciding when CPU-bound scenes engage PedTick subticking
// (targetSimHz <= effBaseHz). Prevents every-second HUD/mode flapping and mid-stall aborts
// from lagged 500 ms MeasuredSimHz windows by combining per-frame full-idle duration with a
// minimum dwell hold after each slow observation.
// The CPU-bound rescue runs CGame::Process a second time after a slow full tick. That smooths the local player
// when the tick is slow because of rendering, but on a machine that is already short of CPU it makes every tick
// slower still. setting: -1 = auto (off under Wine), 0 = off, 1 = on.
inline bool PedTickRescueEnabled(int32_t setting, bool underWine)
{
	return setting > 0 || (setting < 0 && !underWine);
}

struct CpuBoundPedLatch {
	bool    active       = false;
	uint8_t slowStreak   = 0u;
	uint8_t fastStreak   = 0u;
	int64_t holdUntilQpc = 0;
	int64_t hzSlowSinceQpc = 0;

	void Reset()
	{
		active       = false;
		slowStreak   = 0u;
		fastStreak   = 0u;
		holdUntilQpc = 0;
		hzSlowSinceQpc = 0;
	}

	bool Update(int64_t nowQpc, int64_t qpcFreq, int64_t lastFullIdleDurQpc,
	            uint32_t effBaseHz, uint32_t effPedHz, float measHz, bool budgetClamped)
	{
		if (effPedHz == 0u || effBaseHz == 0u || qpcFreq <= 0) {
			Reset();
			return false;
		}
		const int64_t basePer = qpcFreq / static_cast<int64_t>(effBaseHz);
		const int64_t slowThr = (basePer * 6LL) / 5LL;   // 1.20 * basePeriod (12.0 ms @ 100 Hz)
		const int64_t fastThr = (basePer * 11LL) / 10LL; // 1.10 * basePeriod (11.0 ms @ 100 Hz -> >= 91 Hz natural world)
		const float   refHz   = static_cast<float>((std::min)(effPedHz, effBaseHz));
		const bool    durSlow = (lastFullIdleDurQpc > slowThr);
		const bool    durFast = (lastFullIdleDurQpc > 0 && lastFullIdleDurQpc <= fastThr);
		const bool    hzSlow  = (measHz > 1.0f && measHz < refHz * 0.85f);

		if (durSlow) {
			fastStreak = 0u;
			if (slowStreak < 255u) ++slowStreak;
		} else if (durFast) {
			slowStreak = 0u;
			if (fastStreak < 255u) ++fastStreak;
		}

		// One freeze (Alt+Enter, a cold shader) drags measHz down for a whole 500 ms window. Enter on measHz
		// only when the next window is slow too, or every freeze turns PedTick on for 3 s.
		// Never re-latch or block exit on measHz while active: DecoupledLoop::MeasuredSimHz() excludes subticks,
		// so our own subticks depress measHz below 85% and would trap the latch ON forever (#308).
		if (active || !hzSlow) hzSlowSinceQpc = 0;
		else if (hzSlowSinceQpc == 0) hzSlowSinceQpc = nowQpc;
		const bool hzStaysSlow = !active && hzSlow && (nowQpc - hzSlowSinceQpc >= (qpcFreq * 650LL) / 1000LL);

		const bool slowSignal = (slowStreak >= 3u) || hzStaysSlow || budgetClamped;
		if (slowSignal || (active && durSlow)) {
			active       = true;
			fastStreak   = 0u;
			holdUntilQpc = nowQpc + (qpcFreq * 2500LL) / 1000LL; // 2.5 s hold prevents periodic lap flapping
		} else if (active && nowQpc >= holdUntilQpc && fastStreak >= 30u) {
			active     = false;
			slowStreak = 0u;
		}
		return active;
	}
};

struct SubtickModeInput {
	uint32_t simHz         = 0u;
	uint32_t capFps        = 0u;
	uint32_t effPedHz      = 0u;
	bool     decoupledTick = false;
	bool     cameraInterp  = false;
	bool     hasParam      = false;
	bool     canSubDown    = false;
	bool     canSubPed     = false;
	bool     cpuBoundPed   = false;
};

struct SubtickModePlan {
	uint32_t effBaseHz      = 0u;
	bool     forcedLowTick  = false;
	bool     worldSlow      = false;
	bool     modeDown       = false;
	bool     modePedTick    = false;
	uint32_t activeMode     = 0u;
	uint32_t targetSimHz    = 0u;
	uint32_t renderSubmitHz = 0u;
	bool     clampDuck      = false;
};

inline uint32_t ResolveSubtickBaseHz(uint32_t simHz, uint32_t capFps)
{
	// SimHz == 0 && capFps == 0 is uncapped 1:1 True FPS: never invent a 100 Hz cap (#225).
	return (simHz > 0u) ? simHz : capFps;
}

inline SubtickModePlan ResolveSubtickMode(const SubtickModeInput &in)
{
	SubtickModePlan p{};
	p.effBaseHz            = ResolveSubtickBaseHz(in.simHz, in.capFps);
	const bool wantDown    = in.decoupledTick && in.hasParam && (in.simHz > 0u) && (in.capFps > 0u) && (in.simHz > in.capFps);
	p.forcedLowTick        = (in.effPedHz > 0u) && (in.simHz > 0u) && (in.simHz < in.effPedHz);
	const bool capBelowPed = (in.simHz == 0u) && (p.effBaseHz > 0u) && (in.effPedHz > p.effBaseHz);
	// In 1:1 mode (simHz == 0), GPU replay is inactive (IsSubTickInterpActive() == false), so only engage
	// PedTick subticking when the user explicitly capped FPS below PedTick — never throttle uncapped 1:1 (#225).
	const bool allowCpuBound = (in.simHz > 0u) && in.cpuBoundPed;
	p.worldSlow              = p.forcedLowTick || capBelowPed || allowCpuBound;
	p.modeDown               = wantDown && in.canSubDown;
	p.modePedTick            = !p.modeDown && in.cameraInterp && in.hasParam && (in.effPedHz > 0u) && p.worldSlow && in.canSubPed;
	if (!p.modeDown && !p.modePedTick)
		return p;
	p.activeMode  = p.modeDown ? 1u : 2u;
	p.targetSimHz = p.modeDown ? in.simHz : in.effPedHz;
	const uint32_t pedRenderHz = p.forcedLowTick
		? ((in.capFps > 0u) ? (std::min)(in.capFps, in.simHz) : in.simHz)
		: ((in.capFps > 0u) ? (std::min)(in.capFps, (std::max)(p.effBaseHz, 60u)) : (std::max)(p.effBaseHz, 60u));
	p.renderSubmitHz = p.modeDown ? in.capFps : pedRenderHz;
	// Only clamp GTA:SA's 2-frame crouch countdown above 100 Hz; at <= 100 Hz (e.g. SimHz=100, MaxFps=99),
	// 32 ms crouch dwell & standup throttling break rapid +C timing (#222).
	p.clampDuck = p.targetSimHz > 100u;
	return p;
}

// When exiting SubtickEngine mid-period (e.g. opening chat/UI while driving), finish the remaining
// renderInterval (capped at 25 ms so low-SimHz UI opens stay snappy) before running origIdle() so
// RenderThread smoothly finishes interpolating the previous frame to alpha=1.0 without a subExit jump (#429).
inline int64_t ComputeSubtickExitWaitTargetQpc(int64_t nowQpc, int64_t nextRenderQpc,
                                               int64_t renderInterval, int64_t qpcFreq,
                                               bool wasActive, bool streamGrace)
{
	if (!wasActive || streamGrace || nextRenderQpc <= nowQpc || renderInterval <= 0 || qpcFreq <= 0)
		return 0;
	const int64_t maxWait = (std::min)(renderInterval, (qpcFreq * 25LL) / 1000LL);
	const int64_t capTarget = nowQpc + maxWait;
	return (nextRenderQpc < capTarget) ? nextRenderQpc : capTarget;
}

// Seeds SubtickEngine entry clocks from DecoupledLoop's last tick timestamp so re-entering subticking
// (e.g. closing chat while driving) never fires an immediate 2 ms zero-sleep origIdle() burst (#429).
inline void ComputeSubtickEntryClocks(int64_t nowQpc, int64_t lastDecoupledTickQpc,
                                      int64_t simInterval, int64_t renderInterval,
                                      int64_t &outNextSimQpc, int64_t &outNextRenderQpc)
{
	if (lastDecoupledTickQpc > 0 && nowQpc >= lastDecoupledTickQpc &&
	    renderInterval > 0 && (nowQpc - lastDecoupledTickQpc) < renderInterval) {
		outNextRenderQpc = lastDecoupledTickQpc + renderInterval;
		const int64_t targetSim = (simInterval > 0) ? (lastDecoupledTickQpc + simInterval) : nowQpc;
		outNextSimQpc = (targetSim > nowQpc) ? targetSim : nowQpc;
		return;
	}
	outNextSimQpc    = nowQpc;
	outNextRenderQpc = nowQpc;
}

// Exact vanilla GTA:SA CPed::PreRenderAfterTest (0x5E661E..0x5E6653) predicate for CPedIK::PitchForSlope().
// Matching this in both renderless subticks and GuardPreRenderWater prevents -10..-31 cm root/model
// reversals when running on sloped car roofs/hoods or hills (#429/#455491).
inline bool ShouldApplyPedSlopePitch(uint32_t ikFlags, uint32_t pedType598, float slopePitch, bool skipSlope) noexcept
{
	if (skipSlope) return false;
	if ((ikFlags & 0x08u) != 0u) return true;
	return (pedType598 > 1u) && (slopePitch != 0.0f);
}

// When direct SampSyncLocalPlayer() is unavailable (e.g. custom SA-MP clients like Evolve RP),
// only break the scheduled origIdle() cadence for urgent combat/weapon events at low render rates (< 50 Hz);
// never slam g_nextRenderQpc = simStart on routine WASD strafing at >= 50 Hz (#429/#455045).
inline bool ShouldForceRenderOnSyncFailure(bool urgentCombatChange, int64_t lastFullIdleDurQpc,
                                           int64_t renderIntervalQpc, int64_t qpcFreq) noexcept
{
	if (!urgentCombatChange || qpcFreq <= 0 || renderIntervalQpc <= 0) return false;
	if (lastFullIdleDurQpc > renderIntervalQpc) return false;
	return renderIntervalQpc > (qpcFreq / 50LL);
}

} // namespace mc::sim
