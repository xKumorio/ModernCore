// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/config.h"
#include "gfx/presenter_pace_policy.h"

#include <cstdio>

using namespace mc::gfx;

static int failures;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; std::printf("FAIL %s\n", message); }
}

// Present is the only place that decides between drawing, flushing and idling; misclassifying a
// readback submission as a frame would stall the caller.
static void TestPresentWork()
{
	Check(ClassifyPresentWork(false, false) == PresentWork::Flush, "no colour means flush, not a frame");
	Check(ClassifyPresentWork(true, false) == PresentWork::Flush, "minimised readback still flushes");
	Check(ClassifyPresentWork(false, true) == PresentWork::Visible, "visible frame");
	Check(ClassifyPresentWork(true, true) == PresentWork::Minimized, "minimised frame");
	Check(!CanUseMsaa2dForWork(PresentWork::Flush), "mid-frame flush must stay on MSAA mainColor for the tail chunk");
	Check(CanUseMsaa2dForWork(PresentWork::Visible), "visible frame may resolve to msaa2d for 2D tail");
	Check(CanUseMsaa2dForWork(PresentWork::Minimized), "complete minimized frame may use msaa2d");

	const TrimSnapshotKeep keepBoth = ComputeTrimSnapshotKeep(true, true, false);
	Check(keepBoth.keepSimSnaps && keepBoth.keepMsaaTargets, "VA Guard trim preserves live sim start snapshot and MSAA targets (#522)");
	const TrimSnapshotKeep keepSnapsOnly = ComputeTrimSnapshotKeep(true, false, false);
	Check(keepSnapsOnly.keepSimSnaps && !keepSnapsOnly.keepMsaaTargets, "non-MSAA !overwritesMainFirst keeps sim snapshots and frees idle MSAA targets");
	const TrimSnapshotKeep keepMsaaOnly = ComputeTrimSnapshotKeep(false, true, false);
	Check(!keepMsaaOnly.keepSimSnaps && keepMsaaOnly.keepMsaaTargets, "MSAA overwritesMainFirst frees idle sim snapshots and keeps active MSAA targets");
	const TrimSnapshotKeep dropAll = ComputeTrimSnapshotKeep(false, false, false);
	Check(!dropAll.keepSimSnaps && !dropAll.keepMsaaTargets, "idle non-MSAA overwritesMainFirst frees all snapshot pools under VA pressure");
	Check(!CanRestoreSimStartSnapshot(true, false, false), "Replay must never copy a freshly allocated (black) sim start snapshot over mainColor (#522)");
	Check(CanRestoreSimStartSnapshot(true, true, false), "Replay restores mainColor when Sim actually captured m_simStartColor");
	Check(!CanRestoreSimStartSnapshot(true, true, true), "overwritesMainFirst skips sim start snapshot restore");
}

// A frame cap must not rewind: one frame is admitted per period, and a stall resynchronises instead
// of allowing a burst of catch-up frames.
static void TestPresentSchedule()
{
	PresentSchedule s;
	const int64_t period = 16667; // 60 Hz in QPC ticks
	Check(s.TryAdvance(100000, period), "the first frame is admitted");
	Check(s.nextQpc == 100000 + period, "the next slot is one period later");
	Check(!s.TryAdvance(100000 + period - 1, period), "a frame inside the period is refused");
	Check(s.TryAdvance(100000 + period, period), "and admitted at the boundary");

	// A long stall (the process was suspended) must not pay back the missed frames.
	s.nextQpc = 0;
	Check(s.TryAdvance(200000, period), "after a reset the first frame is admitted");
	const int64_t behind = 200000 + 100 * period;
	Check(s.TryAdvance(behind, period), "a frame far in the future is admitted");
	Check(s.nextQpc == behind + period, "and resynchronises to now, not to the backlog");

	// cap 0 means "no cap": every call is admitted.
	PresentSchedule uncapped;
	Check(uncapped.TryAdvance(500, 0) && uncapped.TryAdvance(500, 0), "period 0 admits every frame");

	Check(s.SetCap(60), "a new cap re-arms the schedule");
	Check(!s.SetCap(60), "the same cap changes nothing");
	Check(s.nextQpc == 0, "and the first frame after a cap change is admitted immediately");

	// Camera-lead changes must not rewind the evaluation clock by more than 50 ms.
	PresentSchedule lead;
	lead.lastEvalQpc = 1000000;
	Check(lead.ClampEvalQpc(1000000 - 10, 1000) == 1000000, "a small rewind is held back");
	Check(lead.ClampEvalQpc(1000000 - 60, 1000) == 1000000 - 60, "a large rewind is allowed");
	Check(lead.ClampEvalQpc(1000000 + 10, 1000) == 1000000 + 10, "moving forward is untouched");
}

// Replay starvation (#71973): a CPU-bound Sim with spare GPU headroom must NOT be classified as
// GPU-bound, or Replay stays starved forever.
static void TestGpuBoundEntry()
{
	const uint32_t simHz = 78u, cap = 0u;
	bool entered = false;

	// #71973 in numbers: Sim 78 Hz, 6.1 ms GPU, 6.0 ms on the render thread. Both sit under the
	// 0.88 x 12.8 ms budget, so the frame is CPU-bound and must stay out of the no-replay state.
	GpuBoundNoReplayState cpuBound;
	for (int i = 0; i < 40; ++i)
		cpuBound.Update(simHz, cap, 60.0f, 0u, 2.0f, 4.0f, 6.1f, entered);
	Check(!entered && !cpuBound.active, "a CPU-bound Sim with GPU headroom never enters no-replay");

	GpuBoundNoReplayState gpuBound;
	int framesToEnter = 0;
	for (int i = 1; i <= 40 && !entered; ++i) {
		gpuBound.Update(simHz, cap, 60.0f, 0u, 3.0f, 9.0f, 11.0f, entered);
		if (entered) framesToEnter = i;
	}
	Check(entered && gpuBound.active, "a GPU-bound Sim without Replay does enter");
	Check(framesToEnter >= 12, "and only after the twelve-frame streak");

	// The streak breaks on a single frame that carries Replay.
	GpuBoundNoReplayState flicker;
	entered = false;
	for (int i = 0; i < 11; ++i) flicker.Update(simHz, cap, 60.0f, 0u, 3.0f, 9.0f, 11.0f, entered);
	flicker.Update(simHz, cap, 60.0f, 1u, 3.0f, 9.0f, 11.0f, entered);
	flicker.Update(simHz, cap, 60.0f, 0u, 3.0f, 9.0f, 11.0f, entered);
	Check(!entered, "one frame with Replay restarts the streak");

	// Exit needs its own twelve-frame streak of recovery, and a cap at or below Sim Hz disables it.
	GpuBoundNoReplayState recovering;
	entered = false;
	for (int i = 0; i < 20; ++i) recovering.Update(simHz, cap, 60.0f, 0u, 3.0f, 9.0f, 11.0f, entered);
	Check(recovering.active, "entered before recovery");
	for (int i = 0; i < 11; ++i) recovering.Update(simHz, cap, 80.0f, 0u, 2.0f, 3.0f, 3.0f, entered);
	Check(recovering.active, "eleven good frames are not enough to leave");
	recovering.Update(simHz, cap, 80.0f, 0u, 2.0f, 3.0f, 3.0f, entered);
	Check(!recovering.active, "the twelfth leaves");
	// #257: MaxFps <= SimHz (e.g. SimHz=100, MaxFps=60 on a 15W iGPU/DXVK running at 32 FPS / 26.4 ms GPU)
	// MUST engage GPU-bound pacing after 12 frames, drop non-Replay pace depth to 1, and recover cleanly
	// once GPU returns below the 60 Hz budget, without falsely firing on a CPU-bound Sim with GPU headroom.
	GpuBoundNoReplayState capped;
	entered = false;
	for (int i = 0; i < 20; ++i) capped.Update(100u, 60u, 40.0f, 0u, 2.5f, 0.2f, 4.0f, entered);
	Check(!capped.active && !entered, "CPU-bound Sim under MaxFps=60 with fast GPU stays off");
	for (int i = 0; i < 11; ++i) capped.Update(100u, 60u, 32.3f, 0u, 30.2f, 0.03f, 26.36f, entered);
	Check(!capped.active, "capped GPU saturation waits for the 12-frame streak");
	capped.Update(100u, 60u, 32.3f, 0u, 30.2f, 0.03f, 26.36f, entered);
	Check(entered && capped.active, "MaxFps <= SimHz engages GPU-bound state under GPU saturation (#257)");
	Check(GpuBoundNoReplayState::NonReplayPaceDepth(capped.active, 26.36f, 3.0f, 32.3f) == 1u,
	      "heavy GPU saturation uses 1-in-flight GPU pace depth");
	Check(GpuBoundNoReplayState::NonReplayPaceDepth(capped.active, 11.0f, 8.0f, 58.0f) == 2u,
	      "moderate GPU-bound state uses 2-in-flight GPU pace depth");
	// #429/#460120/#460156: NonReplayQueuePaceDepth keeps fast GPUs (<2 ms) unpaced (0), while engaging
	// 2-in-flight pacing on >=2 ms GPUs under CEF (Evolve/Arizona/Amazing) or blocking DXGI Present (>=0.8 ms).
	Check(GpuBoundNoReplayState::NonReplayQueuePaceDepth(false, false, 0.81f, 1.0f, 0.30f, 400.0f) == 0u,
	      "fast GPU (<2 ms) stays unpaced in non-replay mode");
	Check(GpuBoundNoReplayState::NonReplayQueuePaceDepth(false, true,  0.81f, 1.0f, 1.50f, 400.0f) == 0u,
	      "fast GPU (<2 ms) even with CEF stays unpaced in non-replay mode");
	Check(GpuBoundNoReplayState::NonReplayQueuePaceDepth(false, true,  2.87f, 1.16f, 0.20f, 210.0f) == 2u,
	      "Evolve/CEF >=2 ms GPU uses 2-in-flight non-replay pacing to prevent Present/WaitSlot stalls");
	Check(GpuBoundNoReplayState::NonReplayQueuePaceDepth(false, false, 2.90f, 1.12f, 1.22f, 215.0f) == 2u,
	      "non-CEF >=2 ms GPU with blocking Present uses 2-in-flight non-replay pacing");
	Check(GpuBoundNoReplayState::NonReplayQueuePaceDepth(false, false, 2.90f, 1.12f, 0.25f, 215.0f) == 0u,
	      "non-CEF >=2 ms GPU with fast non-blocking Present stays unpaced");
	Check(GpuBoundNoReplayState::NonReplayQueuePaceDepth(true,  false, 26.36f, 3.0f, 0.10f, 32.3f) == 1u,
	      "gpuBoundActive delegates to 1-in-flight pace depth");
	// Broken GPU timer (lastGpuMs=0) while WaitForGpuPaceSlot absorbs the GPU stall must stay locked without oscillation.
	int oscFlips = 0;
	bool oscPrev = capped.active;
	for (int i = 0; i < 60; ++i) {
		const bool cur = capped.Update(100u, 60u, 32.3f, 0u, 3.0f, 0.03f, 0.0f, entered, 25.0f);
		if (cur != oscPrev) { ++oscFlips; oscPrev = cur; }
	}
	Check(capped.active && oscFlips == 0, "paceWait keeps broken-timer GPU saturation stable without oscillation");
	for (int i = 0; i < 12; ++i) capped.Update(100u, 60u, 60.0f, 0u, 3.0f, 0.2f, 11.5f, entered);
	Check(!capped.active, "capped GPU-bound state recovers cleanly when GPU drops below budget");

	// Uncapped lockstep (SimHz=0, MaxFps=0): idle at 200 FPS, active when crushed to 32 FPS.
	GpuBoundNoReplayState lockstep;
	for (int i = 0; i < 20; ++i) lockstep.Update(0u, 0u, 200.0f, 0u, 2.0f, 0.2f, 3.0f, entered);
	Check(!lockstep.active, "fast uncapped lockstep stays off");
	for (int i = 0; i < 12; ++i) lockstep.Update(0u, 0u, 32.0f, 0u, 30.0f, 0.1f, 26.0f, entered);
	Check(lockstep.active, "saturated uncapped lockstep activates GPU-bound pacing");

	// Sim queue backpressure: tightens to 1 when GPU-bound, 2 normally, full cushion only during Async VS wait.
	Check(MaxQueuedVisibleFrames(true,  false, 8) == 1, "GPU-bound caps queued visible frames to 1");
	Check(MaxQueuedVisibleFrames(false, false, 8) == 2, "normal mode caps queued visible frames to 2");
	Check(MaxQueuedVisibleFrames(false, true,  8) == 6, "Async VS wait opens full 6-frame cushion");
	Check(MaxQueuedVisibleFrames(true,  true,  8) == 6, "Async VS wait still opens cushion if GPU-bound");
}

// Pace depth decides how many frames may be in flight. The CEF ladder (#57229) is the delicate part:
// 2-in-flight up to 7.5 ms, straight back to 1-in-flight on a Chromium stall.
static void TestPaceDepth()
{
	uint32_t state = 0, cool = 0;
	int32_t hold = 0;
	Check(GpuPaceDepthPolicy::Step(0u, 2000.0f, 0.4f, false, false, false, state, hold, cool) == 4u,
	      "a very fast GPU above 1800 fps starts 4-in-flight");
	state = hold = cool = 0;
	Check(GpuPaceDepthPolicy::Step(0u, 240.0f, 0.4f, false, false, false, state, hold, cool) == 2u,
	      "the same GPU at 240 fps starts 2-in-flight, not 4");
	state = hold = cool = 0;
	Check(GpuPaceDepthPolicy::Step(0u, 240.0f, 5.0f, true, false, false, state, hold, cool) == 2u,
	      "CEF at 5 ms starts 2-in-flight");
	state = hold = cool = 0;
	Check(GpuPaceDepthPolicy::Step(0u, 240.0f, 9.0f, true, false, false, state, hold, cool) == 1u,
	      "CEF at 9 ms starts 1-in-flight");
	state = hold = cool = 0;
	Check(GpuPaceDepthPolicy::Step(0u, 240.0f, 5.0f, false, false, true, state, hold, cool) <= 3u,
	      "a virtual GPU never exceeds 3-in-flight");

	// Cap 60 lowers the ceiling to 1-in-flight regardless of how fast the GPU is.
	state = hold = cool = 0;
	Check(GpuPaceDepthPolicy::Step(60u, 60.0f, 0.3f, false, false, false, state, hold, cool) == 1u,
	      "a 60 Hz cap keeps one frame in flight");

	// A Chromium preemption stall is handled by the caller, which sets depth 1 and arms a 128-frame
	// cooldown (d3d11_presenter_pace.cpp). What this policy owes is the other half: while that
	// cooldown runs, the ladder must not climb back even though the GPU looks idle again.
	state = 1u; hold = 0u; cool = 2u;
	for (uint32_t i = 0; i < 2u; ++i)
		Check(GpuPaceDepthPolicy::Step(0u, 240.0f, 0.3f, true, false, false, state, hold, cool) == 1u,
		      "the cooldown keeps CEF at 1-in-flight even though the GPU looks idle");
	Check(cool == 0u, "and expires on its own");
	for (int i = 0; i < 16; ++i)
		GpuPaceDepthPolicy::Step(0u, 240.0f, 0.3f, true, false, false, state, hold, cool);
	Check(state == 2u, "after the cooldown and the hold, the ladder may climb again");

	// Raising the depth is held for 16 frames so a single fast frame cannot oscillate the ladder.
	state = 1u; hold = 0u; cool = 0u;
	for (int i = 0; i < 15; ++i)
		Check(GpuPaceDepthPolicy::Step(0u, 240.0f, 5.0f, true, false, false, state, hold, cool) == 1u,
		      "the climb is held");
	GpuPaceDepthPolicy::Step(0u, 240.0f, 5.0f, true, false, false, state, hold, cool);
	Check(state == 2u, "and lands on the sixteenth frame");
	// A burst in one direction must not be credit for a move in the opposite direction.
	state = 2u; hold = cool = 0u;
	for (int i = 0; i < 15; ++i)
		GpuPaceDepthPolicy::Step(0, 130.0f, 11.0f, true, true, false, state, hold, cool);
	GpuPaceDepthPolicy::Step(0, 130.0f, 0.5f, true, true, false, state, hold, cool);
	Check(state == 2u, "15 slow CEF frames followed by a fast frame raised queue depth");
	for (int i = 0; i < 15; ++i)
		GpuPaceDepthPolicy::Step(0, 130.0f, 0.5f, true, true, false, state, hold, cool);
	Check(state == 3u, "16 consecutive fast frames should still raise depth");
	state = 2u; hold = 0;
	for (int i = 0; i < 32; ++i)
		GpuPaceDepthPolicy::Step(0, 130.0f, i % 2 ? 11.0f : 0.5f, true, true, false, state, hold, cool);
	Check(state == 2u, "mixed frame times must not lower depth");
}

// Vsync lock recovery: two staged attempts, then give up, with a cooldown between episodes.
static void TestVsyncRecovery()
{
	VsyncLockSample good;
	good.monHz = 60u;
	good.renderFps = 60.0f;
	good.emaPresMs = 8.0f;
	good.emaPaceWaitMs = 1.0f;
	good.lastGpuMs = 4.0f;
	good.focused = true;
	good.allowTearing = true;
	good.swapHasTearing = true;

	VsyncLockRecoveryState st;
	uint64_t now = 1000u;
	int stage1 = 0, stage2 = 0, exhausted = 0;
	for (int i = 0; i < 40; ++i) {
		good.nowMs = now += 500u;
		const VsyncRecoverAction a = st.Evaluate(good);
		if (a == VsyncRecoverAction::kRefreshSwapChain) ++stage1;
		if (a == VsyncRecoverAction::kRecreateSwapChain) ++stage2;
		if (a == VsyncRecoverAction::kExhausted) ++exhausted;
	}
	Check(stage1 == 1, "refresh happens exactly once");
	Check(stage2 == 1, "recreate happens exactly once");
	Check(exhausted == 1, "exhaustion is reported once");
	Check(st.exhausted, "and the state stays exhausted");

	// Fast frames mean no recovery at all.
	VsyncLockSample fast = good;
	fast.renderFps = 200.0f;
	VsyncLockRecoveryState fastState;
	bool any = false;
	for (int i = 0; i < 40; ++i) {
		fast.nowMs = 2000u + static_cast<uint64_t>(i) * 500u;
		any = any || fastState.Evaluate(fast) != VsyncRecoverAction::kNone;
	}
	Check(!any, "a machine running above the refresh rate never triggers recovery");

	// Every opt-out must disable the whole thing.
	for (int i = 0; i < 6; ++i) {
		VsyncLockSample s = good;
		switch (i) {
		case 0: s.focused = false; break;
		case 1: s.isUserWindowed = true; break;
		case 2: s.isVirtualGpu = true; break;
		case 3: s.externalOverlayActive = true; break;
		case 4: s.allowTearing = false; break;
		default: s.monHz = 300u; break; // outside 30..240
		}
		VsyncLockRecoveryState off;
		bool fired = false;
		for (int f = 0; f < 40; ++f) {
			s.nowMs = 3000u + static_cast<uint64_t>(f) * 500u;
			fired = fired || off.Evaluate(s) != VsyncRecoverAction::kNone;
		}
		Check(!fired, "an opt-out disables recovery");
	}

	// A frame budget that is already blocked elsewhere is not a lock: it is a slow machine.
	VsyncLockSample busy = good;
	busy.lastGpuMs = 15.0f; // over 0.85 x 16.7 ms: the frame is GPU-bound, not vsync-locked
	VsyncLockRecoveryState busyState;
	bool fired = false;
	for (int i = 0; i < 40; ++i) {
		busy.nowMs = 4000u + static_cast<uint64_t>(i) * 500u;
		fired = fired || busyState.Evaluate(busy) != VsyncRecoverAction::kNone;
	}
	Check(!fired, "a GPU-bound frame is not treated as a vsync lock");

	// High-refresh monitors (144 Hz / 240 Hz) must also recover when Present blocks for >=30% of periodMs.
	struct HiCase { uint32_t hz; float presMs; float gpuMs; };
	for (const HiCase tc : { HiCase{144u, 2.8f, 1.5f}, HiCase{240u, 1.6f, 0.8f} }) {
		VsyncLockSample hi = good;
		hi.monHz = tc.hz;
		hi.renderFps = static_cast<float>(tc.hz);
		hi.emaPresMs = tc.presMs;
		hi.lastGpuMs = tc.gpuMs;
		VsyncLockRecoveryState hiSt;
		int hiStage1 = 0;
		for (int i = 0; i < 16; ++i) {
			hi.nowMs = 5000u + static_cast<uint64_t>(i) * 500u;
			if (hiSt.Evaluate(hi) == VsyncRecoverAction::kRefreshSwapChain) ++hiStage1;
		}
		Check(hiStage1 == 1, "high-refresh monitor (144/240 Hz) triggers stage-1 VSync lock recovery");
	}
}

// External FSE ejections back off: 6s, 12s, 24s, then the 30s cap.
static void TestFseBackoff()
{
	FseExternalDropState st;
	Check(st.ComputeBackoffMs() == 6000u, "the first drop backs off six seconds");
	Check(st.OnExternalDrop(1000u) == 6000u && st.cooldownUntilMs == 7000u, "cooldown is now plus backoff");
	Check(st.IsCoolingDown(6000u), "inside the window we cool down");
	Check(!st.IsCoolingDown(7000u), "at the boundary the cooldown is over");
	Check(st.OnExternalDrop(8000u) == 12000u, "the second drop doubles");
	Check(st.OnExternalDrop(9000u) == 24000u, "the third doubles again");
	Check(st.OnExternalDrop(10000u) == 30000u, "the fourth hits the cap");
	Check(st.OnExternalDrop(11000u) == 30000u, "and stays capped");
	Check(!st.IsSessionYielded(), "5 drops still retries transiently");

	// Fifteen seconds of stable exclusive fullscreen forgets the ladder.
	st.OnFseEntered(20000u);
	Check(!st.overlayActive, "entering FSE clears the overlay flag");
	for (uint64_t t = 20000u; t < 36000u; t += 1000u) st.OnStableTick(t, true);
	Check(st.consecutiveDrops == 0u, "a stable run resets the ladder");
	Check(st.ComputeBackoffMs() == 6000u, "so the next drop starts from the base again");

	// Persistent overlay blocking FSE 8 consecutive times yields until Reset (Alt-Tab or /mc fse).
	for (uint32_t i = 0; i < FseExternalDropState::kSessionYieldDrops; ++i)
		st.OnExternalDrop(40000u + static_cast<uint64_t>(i) * 1000u);
	Check(st.IsSessionYielded(), "8 consecutive drops stops 30s FSE thrashing");
	Check(st.IsCoolingDown(999999999ull), "session yield keeps cooling down indefinitely");
	st.Reset();
	Check(!st.IsSessionYielded() && !st.IsCoolingDown(1000u), "Reset clears session yield");

	// Without FSE the stable tick does nothing.
	FseExternalDropState outside;
	outside.OnExternalDrop(1u);
	outside.OnStableTick(100000u, false);
	Check(outside.consecutiveDrops == 1u, "a stable tick outside FSE changes nothing");
}

// Cursor overlay debounce (#15): transient handle swaps must not flip to the software cursor.
static void TestCursorOverlay()
{
	OsCursorOverlayState st;
	Check(st.PollIntervalMs() == OsCursorOverlayState::kFallbackPollMs, "uninitialised polls fast");
	Check(!st.Update(true, true, 0x1234u), "the native cursor is used when Windows shows one");
	Check(st.PollIntervalMs() == OsCursorOverlayState::kSteadyPollMs, "and the poll slows down");

	for (uint32_t i = 1; i < OsCursorOverlayState::kHiddenThreshold; ++i)
		Check(!st.Update(true, false, 0x1234u), "a short hidden streak keeps the native cursor");
	Check(st.Update(true, false, 0x1234u), "the fourth hidden frame falls back to software");

	// Coming back is immediate: no streak on the way in.
	Check(!st.Update(true, true, 0x1234u), "the native cursor returns at once");

	// A shown cursor with a null handle has its own, longer threshold.
	for (uint32_t i = 1; i < OsCursorOverlayState::kNullHandleThresh; ++i)
		Check(!st.Update(true, true, 0u), "a null handle is tolerated for longer");
	Check(st.Update(true, true, 0u), "past the null-handle threshold, software takes over");

	st.OnCursorHidden();
	Check(!st.initialized, "hiding the OS cursor resets the debounce");
	Check(st.Update(false, true, 0u), "and the first frame after a reset goes to software");
}

// Cross-adapter displays (Optimus/MSHybrid) cannot do hardware fullscreen; the policy must keep
// Borderless Flip with tearing instead (#71159/#77337).
static void TestDisplayPolicy()
{
	DisplayLuid render{1u, 2};
	DisplayLuid other{3u, 4};
	Check(IsCrossAdapterDisplayTopology(false, 2048u, true, render, nullptr, 0u) == false,
	      "an adapter with outputs is not cross-adapter");
	Check(IsCrossAdapterDisplayTopology(false, 2048u, false, render, nullptr, 0u) == true,
	      "no outputs plus real VRAM is the cross-adapter shape");
	Check(IsCrossAdapterDisplayTopology(false, 256u, false, render, nullptr, 0u) == false,
	      "a small VRAM window without outputs is not");
	Check(IsCrossAdapterDisplayTopology(true, 8192u, false, render, nullptr, 0u) == false,
	      "a virtual GPU is never cross-adapter");

	DisplayPathLuid paths[2]{};
	paths[0].sourceLuid = render;
	paths[0].targetLuid = other;
	DisplayLuid out{};
	Check(IsCrossAdapterDisplayTopology(false, 8192u, true, render, paths, 2u, &out), "a path to another LUID is cross-adapter");
	Check(out == other, "and the display LUID is reported");
	paths[0].targetLuid = render;
	out = DisplayLuid{};
	Check(!IsCrossAdapterDisplayTopology(false, 8192u, true, render, paths, 2u, &out), "a path on the same LUID is not");

	ExclusiveFullscreenPolicyInput in;
	in.wantConfigFse = true;
	in.focused = true;
	in.swapChainHasTearing = true;
	in.allowTearing = true;
	in.crossAdapterDisplay = true;
	Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kKeepBorderlessFlipTearing,
	      "cross-adapter keeps borderless flip with tearing");
	Check(!ExclusiveFullscreenOwnsDisplayMode(true, true, true, true), "and does not switch the display mode");
	in.crossAdapterDisplay = false;
	Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kEnterExclusiveFullscreen, "otherwise FSE is entered");
	Check(ExclusiveFullscreenOwnsDisplayMode(true, false, true, true), "and owns the display mode");
	in.userWindowed = true;
	Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kBorderlessWindowed, "a user-windowed game never goes FSE");
	in.userWindowed = false;
	in.focused = false;
	Check(EvaluateExclusiveFullscreenPolicy(in) == FseModeAction::kBorderlessWindowed, "an unfocused game never goes FSE");
}

// Hybrid present pacing: rises on real stalls, decays on fast Win11 CASO laptops, never negative.
static void TestHybridPace()
{
	Check(UpdateHybridPresentPaceDelayMs(0.0f, 1.4f) > 0.0f, "a stall starts raising the delay");
	Check(UpdateHybridPresentPaceDelayMs(0.0f, 0.6f) == 0.0f, "a comfortable Present leaves it at zero");
	float d = 0.0f;
	for (int i = 0; i < 40; ++i) d = UpdateHybridPresentPaceDelayMs(d, 3.0f);
	Check(d <= 4.0f, "the delay is capped at 4 ms");
	Check(d > 0.5f, "and a sustained stall does raise it");
	for (int i = 0; i < 200; ++i) d = UpdateHybridPresentPaceDelayMs(d, 0.34f);
	Check(d == 0.0f, "fast CASO presentations decay it back to zero");
	Check(UpdateHybridPresentPaceDelayMs(0.0f, 0.34f) == 0.0f, "and it never goes negative");
}

// Replay sampling: a stale sample must not be used as if it were current.
static void TestReplaySampling()
{
	Check(GpuPaceDepthPolicy::RecentReplayMs(100u, 100u, 1.5f) == 1.5f, "a fresh sample is used");
	Check(GpuPaceDepthPolicy::RecentReplayMs(100u, 99u, 1.5f) == 1.5f, "one frame old is still fresh");
	Check(GpuPaceDepthPolicy::RecentReplayMs(228u, 100u, 1.5f) == 0.0f, "a full sampling interval old is not");
	Check(GpuPaceDepthPolicy::RecentReplayMs(100u, 200u, 1.5f) == 0.0f, "a sample from the future is not");

	const bool none[2] = {false, false};
	const bool both[2] = {true, true};
	const bool first[2] = {false, true};
	Check(GpuPaceDepthPolicy::ReplayReadSlot(0u, none) == 1u, "with no pending slot, read the other one");
	Check(GpuPaceDepthPolicy::ReplayReadSlot(0u, both) == 0u, "with both pending, read the writer's slot");
	Check(GpuPaceDepthPolicy::ReplayReadSlot(0u, first) == 1u, "with one pending, read it");

	Check(GpuPaceDepthPolicy::AverageWaitMs(0, 0.001, 0u) == 0.0f, "no frames means no average");
	Check(GpuPaceDepthPolicy::AverageWaitMs(1000, 0.001, 4u) > 0.24f &&
	      GpuPaceDepthPolicy::AverageWaitMs(1000, 0.001, 4u) < 0.26f, "one tick per frame over four frames");

	// The wait budget is zero when the GPU already ate it, and generous when pacing is not in play.
	const int64_t freq = 10000000;
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(true, 1.0f, 4u, freq, 0) == freq * 35 / 1000,
	      "yield-on-work always uses the fixed 35 ms budget");
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(false, 9.0f, 4u, freq, 0) == freq * 35 / 1000,
	      "a GPU-bound frame is not paced");
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(false, 2.0f, 4u, freq, 0) == freq * 12 / 1000,
	      "2 ms of GPU time allows 12 ms of wait");
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(false, 2.0f, 4u, freq, freq * 20 / 1000) == 0,
	      "waiting already spent leaves no budget");
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(false, 2.0f, 3u, freq, 0) == freq * 35 / 1000,
	      "fewer than four buffers falls back to the fixed budget");
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(false, 28.0f, 4u, freq, 0) == freq * 42 / 1000,
	      "heavy GPU frames (>25ms) extend pace wait budget to 1.5x so the fence finishes");
	Check(GpuPaceDepthPolicy::WaitBudgetQpc(false, 90.0f, 4u, freq, 0) == freq * 80 / 1000,
	      "extended pace wait budget is capped at 80ms");
}

// The block trace explains why the previous frame could not be shown again.
static void TestReplayBlockTrace()
{
	ReplayBlockTrace trace;
	trace.current = ReplayBlockTrace::Surface | ReplayBlockTrace::Texture;
	trace.Submitted(10u, false, true, true, false);
	Check(trace.Previous(11u) == (ReplayBlockTrace::Surface | ReplayBlockTrace::Texture),
	      "the previous frame's reasons are readable on the next frame");
	Check(trace.Previous(12u) == UINT32_MAX, "two frames later the trace is stale");

	trace.current = ReplayBlockTrace::Buffer;
	trace.Submitted(12u, true, false, false, true);
	Check(trace.Previous(13u) == (ReplayBlockTrace::Buffer | ReplayBlockTrace::Menu |
	                              ReplayBlockTrace::NoView | ReplayBlockTrace::Incomplete |
	                              ReplayBlockTrace::Minimized),
	      "menu, view, completeness and minimisation all land in the trace");
	Check(trace.current == 0u, "submission clears the pending reasons");
	Check(trace.Previous(0u) == UINT32_MAX, "frame zero has no previous");
}

static void TestSimAndReplayLeadAlignment()
{
	// #242: Fast DXGI Present (~0.2 ms) must NEVER clamp a 2.89 ms SimExec lead down to 0.8 ms!
	Check(ComputeSimLeadMs(2.89f, 180u, true) > 2.88f && ComputeSimLeadMs(2.89f, 180u, true) < 2.90f,
	      "180 FPS cap preserves 2.89 ms SimExec lead");
	Check(ComputeSimLeadMs(2.89f, 0u, false) > 2.88f && ComputeSimLeadMs(2.89f, 0u, false) < 2.90f,
	      "uncapped mode preserves 2.89 ms SimExec lead");
	Check(ComputeSimLeadMs(6.0f, 180u, true) < 4.75f && ComputeSimLeadMs(6.0f, 180u, true) > 4.70f,
	      "180 FPS cap bounds SimExec lead to 85% of frame period");
	Check(ComputeSimLeadMs(0.05f, 180u, true) == 0.25f, "minimum SimExec lead floor is 0.25 ms");

	// Simulate alternating NEW_SIM (2.89 ms exec) and REP#1 (1.31 ms exec) at 180 FPS (period = 5556 us):
	// both must land Present and evalQpc on the exact 5556 us grid (zero 3.9/7.2 ms 2:1 beat).
	constexpr int64_t kPeriod = 5556LL;
	constexpr int64_t kSimExec = 2890LL;
	constexpr int64_t kRepExec = 1310LL;
	PresentSchedule s{};
	s.SetCap(180u);
	int64_t now = 100000LL;
	s.TryAdvance(now, kPeriod); // initial NEW_SIM presented at t = 100000 -> nextQpc = 105556
	int64_t prevPres = now;
	int64_t prevEval = now;
	for (int i = 0; i < 6; ++i) {
		const bool isRep = (i & 1) == 0;
		const int64_t exec = isRep ? kRepExec : kSimExec;
		const int64_t lead = ClampPresentLeadQpc(exec, kPeriod);
		const int64_t wakeAt = s.nextQpc - lead;
		if (now < wakeAt) now = wakeAt;
		const int64_t evalQpc = (s.nextQpc > now + lead) ? s.nextQpc : (now + lead);
		if (isRep) Check(s.TryAdvance(now + lead, kPeriod), "replay slot advances on lead-shifted wake");
		now += exec; // execute Sim or Replay
		if (!isRep) Check(s.TryAdvance(now, kPeriod), "sim slot advances right at target present");
		const int64_t dPres = now - prevPres;
		const int64_t dEval = evalQpc - prevEval;
		Check(dPres == kPeriod && dEval == kPeriod && evalQpc == now,
		      "alternating NEW_SIM and REP#1 keep exact 5.56 ms present and eval cadence");
		prevPres = now;
		prevEval = evalQpc;
	}
}

// Without the HUD the GPU timer is read every 8th frame at first and every 32nd frame later.
static void TestHiddenTimerSampling()
{
	uint32_t counter = 0;
	for (uint32_t frame = 1; frame <= 512u; ++frame) {
		const bool expected = frame % (frame < 256u ? 8u : 32u) == 0u;
		if (GpuBoundNoReplayState::ShouldSampleSimGpuTimer(false, false, 1.0f, 100u, counter) != expected) {
			Check(false, "hidden HUD timer cadence");
			return;
		}
	}
	uint32_t capCtr = 500u;
	Check(GpuBoundNoReplayState::ShouldSampleSimGpuTimer(false, false, 14.0f, 0u, capCtr, 60u),
	      "hidden HUD keeps sampling GPU timer when near/over MaxFps=60 budget");
}

// Coupled mode (DecoupledTick=0 or Sentinel < L4): SimThread is NOT paced by DecoupledLoop, so
// Presenter must enforce MaxFps even when SimHz == MaxFps (e.g. SimHz=60, MaxFps=60, #447356).
static void TestCoupledMaxFpsCapEnforcement()
{
	const uint32_t effCoupled60 = EffectivePacedSimHz(false, 60u);
	Check(effCoupled60 == 0u, "coupled mode treats SimThread as unpaced (effCfgSimHz=0)");
	Check(ShouldPresenterWaitForCap(60u, effCoupled60),
	      "coupled MaxFps=60 with SimHz=60 must still wait on PresentSchedule (#447356)");
	Check(!ShouldPresenterWaitForCap(0u, effCoupled60), "uncapped coupled mode never waits on cap");

	uint32_t coupledEff = 0u, coupledStride = 0u;
	mc::ComputeSimPacing(effCoupled60, 60u, coupledEff, coupledStride);
	Check(coupledStride == 1u, "coupled 1:1 pacing produces a unit stride");
	Check(!ShouldSkipPresentCapWait(false, false, coupledStride),
	      "coupled unit stride must not bypass MaxFps (#447356)");
	Check(ShouldSkipPresentCapWait(true, false, 1u),
	      "active DecoupledLoop retains its unit-stride pace");
	Check(ShouldSkipPresentCapWait(false, true, 1u),
	      "active subtick downsample retains its handoff");

	const uint32_t effDecoupled60 = EffectivePacedSimHz(true, 60u);
	Check(effDecoupled60 == 60u, "decoupled mode preserves resolved SimHz");
	Check(!ShouldPresenterWaitForCap(60u, effDecoupled60),
	      "decoupled lockstep MaxFps==SimHz lets DecoupledLoop own the 60 Hz pace");
	Check(ShouldPresenterWaitForCap(144u, effDecoupled60),
	      "decoupled Replay cap above SimHz still paces PresentSchedule");
}

// Uncapped phase alignment (#429/#447620): NEW_SIM, REP#1, and REP#2+ must share the exact same
// eval->Present offset on both Present-bound GPUs (RX 580 MSAA 8x) and fast CPU-bound tearing GPUs.
static void TestUncappedEvalLeadPhaseAlignment()
{
	auto near = [](float a, float b) { return std::fabs(a - b) < 1e-3f; };

	// #447620 (RX 580 Present-bound): NEW_SIM 1.92+1.55=3.47 ms, REP#1 0.86+2.62=3.48 ms, REP#2+ 0.86+2.64=3.50 ms.
	const float basePres = (std::min)(3.47f, 3.50f);
	const float simLeadP  = ComputeUncappedEvalLeadMs(3.47f, basePres, 1.92f);
	const float rep1LeadP = ComputeUncappedEvalLeadMs(3.48f, basePres, 0.86f);
	const float rep2LeadP = ComputeUncappedEvalLeadMs(3.50f, basePres, 0.86f);
	Check(near(3.47f - simLeadP, 3.47f) && near(3.48f - rep1LeadP, 3.47f) && near(3.50f - rep2LeadP, 3.47f),
	      "Present-bound RX 580 keeps identical eval->Present offset across NEW_SIM, REP#1, and REP#2+");

	// Fast CPU-bound tearing GPU: NEW_SIM 2.0+0.1=2.1 ms, REP#1 1.4 ms (extra flush), REP#2+ 0.5+0.1=0.6 ms.
	const float baseCpu = (std::min)(2.10f, 0.60f);
	const float simLeadC  = ComputeUncappedEvalLeadMs(2.10f, baseCpu, 2.00f);
	const float rep1LeadC = ComputeUncappedEvalLeadMs(1.40f, baseCpu, 0.50f);
	const float rep2LeadC = ComputeUncappedEvalLeadMs(0.60f, baseCpu, 0.50f);
	Check(near(simLeadC, 1.50f) && near(rep1LeadC, 0.80f) && near(rep2LeadC, 0.00f),
	      "CPU-bound tearing leads only the slower paths so all three land at 0.60 ms eval->Present");
	Check(near(2.10f - simLeadC, 0.60f) && near(1.40f - rep1LeadC, 0.60f) && near(0.60f - rep2LeadC, 0.60f),
	      "CPU-bound tearing eval->Present offsets match bit-for-bit across all phases");

	// Warmup before both totals are sampled falls back to clamped exec lead.
	Check(near(ComputeUncappedEvalLeadMs(0.0f, 0.0f, 1.80f), 1.80f), "warmup falls back to exec lead");
}

// #511/#597835: MaxFps == SimHz (e.g. 165/165 on i5-3570 + GTX 1060 in Arizona) must engage True-3D Replay
// when SimThread is CPU-bound below MaxFps while GPU/RenderThread have headroom, yet keep fast CPUs hitting
// SimHz == MaxFps in zero-latency 1:1 lockstep and stay off when GPU-bound.
static void TestEqualCapReplayPolicy()
{
	Check(ShouldPresenterWaitForCap(165u, 165u, true),
	      "equal-cap CPU-bound Replay engages PresentSchedule cap pacing");
	Check(!ShouldPresenterWaitForCap(165u, 165u, false),
	      "equal-cap lockstep without CPU-bound Replay lets DecoupledLoop own pace");

	EqualCapReplayState st{};
	// Fast CPU hitting 165 Hz (6.06 ms) never engages Replay.
	for (int i = 0; i < 40; ++i)
		Check(!st.Update(true, 165u, 6.08f, 2.5f, 1.8f, 2.1f), "fast 165 Hz CPU stays in 1:1 lockstep");
	Check(!st.active, "fast CPU keeps EqualCapReplay inactive");

	// GPU-bound PC (8.5 ms GPU > 6.06*0.88) never engages Replay.
	for (int i = 0; i < 20; ++i)
		Check(!st.Update(true, 165u, 10.5f, 8.5f, 3.0f, 2.0f), "GPU-bound 165/165 stays off");
	Check(!st.active, "GPU-bound PC never activates EqualCapReplay");

	// #597835: CPU-bound Sim (84 Hz = 11.9 ms), GTX 1060 GPU (3.9 ms), RT (4.1 ms) -> engages in 4 frames,
	// warms SimThread motion/anchor capture for 2 frames, then signals ready.
	for (int i = 0; i < 3; ++i) {
		Check(!st.Update(true, 165u, 11.9f, 3.9f, 4.1f, 11.8f), "not yet active before 4th slow Sim frame");
		Check(!st.active, "active still false before enter streak");
	}
	Check(!st.Update(true, 165u, 11.9f, 3.9f, 4.1f, 11.8f), "4th slow frame activates interp but waits for warm-up");
	Check(st.active && !st.IsReady(), "active=true on 4th frame, warming SimThread capture");
	Check(!st.Update(true, 165u, 11.9f, 3.9f, 4.1f, 11.8f), "warm frame 1/2 still warming");
	Check(st.Update(true, 165u, 11.9f, 3.9f, 4.1f, 11.8f), "warm frame 2/2 enables Replay at 165 FPS");
	Check(st.IsReady(), "ready=true once warmed");

	// Focus-loss / Alt-Tab gap (> 250 ms) preserves state without false exit.
	Check(st.Update(true, 165u, 600.0f, 3.9f, 4.1f, 11.8f), "Alt-Tab gap does not drop active state");

	// Leaving heavy area: Sim catches back up to 165 Hz (6.06 ms, 2.2 ms work) -> exits cleanly after 30 frames.
	for (int i = 0; i < 29; ++i)
		Check(st.Update(true, 165u, 6.06f, 2.5f, 1.8f, 2.2f), "hysteresis holds until 30 fast frames");
	Check(!st.Update(true, 165u, 6.06f, 2.5f, 1.8f, 2.2f), "30th fast frame releases EqualCapReplay back to 1:1");
	Check(!st.active && !st.IsReady(), "clean reset after recovery");

	// Ineligible (cap != simHz or CameraInterp=0) resets immediately.
	for (int i = 0; i < 6; ++i) st.Update(true, 100u, 15.0f, 4.0f, 3.5f, 15.0f);
	Check(st.IsReady(), "100/100 CPU-bound at 66 Hz engages Replay");
	Check(!st.Update(false, 100u, 15.0f, 4.0f, 3.5f, 15.0f), "ineligible resets immediately");
	Check(!st.active, "reset clears active flag");
}

int main()
{
	TestHiddenTimerSampling();
	TestCoupledMaxFpsCapEnforcement();
	TestUncappedEvalLeadPhaseAlignment();
	TestEqualCapReplayPolicy();
	TestPresentWork();
	TestPresentSchedule();
	TestGpuBoundEntry();
	TestPaceDepth();
	TestVsyncRecovery();
	TestFseBackoff();
	TestCursorOverlay();
	TestDisplayPolicy();
	TestHybridPace();
	TestReplaySampling();
	TestReplayBlockTrace();
	TestSimAndReplayLeadAlignment();
	if (!failures) std::puts("Presenter pace policy: PASS");
	return failures ? 1 : 0;
}
