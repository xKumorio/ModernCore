// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #6:
//   (A) Spontaneous / post-Alt-Tab 60/75 Hz DWM/FSO VSync lock detection & bounded self-healing
//       (#57220, #50074, #54104, #63810, #57127, #33364, #71973).
//   (B) UpdateGpuBoundNoReplay false-positive on CPU-bound Sim (#71973) while preserving #33980 & #51426 invariants.
//   (C) Arizona/Amazing CEF 2-in-flight GPU pace ceiling trapping 4.5-7.5ms GPUs in 1-in-flight (#57229, #71973).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdarg>
#include <cstdint>
#include <cstdio>

#include "gfx/presenter_pace_policy.h"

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

void TestReadbackDoesNotThrottle()
{
	using namespace mc::gfx;
	// A synchronous readback after a main draw and an arena flush both suppress Present.
	// The Sim thread is waiting on their completion, even when the window is visible.
	Check(ClassifyPresentWork(true, false) == PresentWork::Flush, "Readback incurred the minimized-window sleep");
	Check(ClassifyPresentWork(false, false) == PresentWork::Flush, "Colorless work cannot present");
	Check(ClassifyPresentWork(true, true) == PresentWork::Minimized, "Minimized game lost its throttle");
	Check(ClassifyPresentWork(false, true) == PresentWork::Visible, "Visible game must present");
}

void TestCappedReplayHandoff()
{
	using mc::gfx::PresentSchedule;
	constexpr int64_t freq = 10000000;
	constexpr int64_t start = 1000000;
	for (uint32_t fps : { 120u, 144u, 240u, 500u }) {
		const int64_t period = freq / fps;
		PresentSchedule sim{};
		sim.SetCap(fps);
		Check(sim.TryAdvance(start, period) && sim.nextQpc == start + period, "First slot at %u FPS", fps);
		const int64_t due = sim.nextQpc;
		sim.lastEvalQpc = start;
		for (int attempt = 0; attempt < 2; ++attempt) {
			auto replay = sim;
			Check(!replay.TryAdvance(due - 1, period), "Early Replay must wait at %u FPS", fps);
			Check(replay.TryAdvance(due, period), "Cancelled Replay must leave the same slot available at %u FPS", fps);
			replay.lastEvalQpc = replay.ClampEvalQpc(due + 20000, freq);
			Check(replay.lastEvalQpc > due, "Replay with a 2 ms camera lead must evaluate ahead");
		}
		Check(sim.ClampEvalQpc(due + 2500, freq) == due + 2500,
		      "Cancelled Replay shifted the Sim camera evaluation at %u FPS", fps);
		Check(sim.TryAdvance(due + period / 10, period) && sim.nextQpc == due + period,
		      "Sim must take the cancelled slot without waiting another interval at %u FPS", fps);

		auto replay = sim;
		Check(replay.TryAdvance(due + period, period), "Replay due at %u FPS", fps);
		replay.lastEvalQpc = replay.ClampEvalQpc(due + period + 20000, freq);
		sim = replay;
		Check(sim.ClampEvalQpc(due + period, freq) == replay.lastEvalQpc,
		      "A completed Replay must preserve the monotonic camera timestamp");
		Check(sim.ClampEvalQpc(sim.lastEvalQpc - freq / 20, freq) == sim.lastEvalQpc - freq / 20,
		      "Retain the 50 ms clock discontinuity boundary");
		Check(!sim.TryAdvance(due + period + 1, period) && sim.nextQpc == due + 2 * period,
		      "Completed Replay must consume exactly one slot at %u FPS", fps);
		Check(sim.TryAdvance(due + 5 * period, period) && sim.nextQpc == due + 6 * period,
		      "Retain long-stall resync at %u FPS", fps);
		Check(!sim.SetCap(fps) && sim.nextQpc == due + 6 * period, "Stable cap must preserve phase");
		auto changed = sim;
		Check(changed.SetCap(60u) && changed.nextQpc == 0 && changed.TryAdvance(start, freq / 60),
		      "New cap must start immediately");
		Check(sim.capFps == fps && sim.nextQpc == due + 6 * period,
		      "Aborted Replay must leave both the old cap and deadline intact");
		Check(sim.SetCap(0) && sim.nextQpc == 0, "Disabling the cap must clear the deadline");
	}
}

void TestGpuWaitAcrossReplayAndSim()
{
	using mc::gfx::GpuPaceDepthPolicy;
	constexpr int64_t freq = 10000000;
	auto remaining = [](bool replay, float gpu, uint32_t buffers, int64_t spent) {
		return GpuPaceDepthPolicy::WaitBudgetQpc(replay, gpu, buffers, freq, spent);
	};
	// Radmir #66228. A pending Sim interrupts Replay while its GPU event is still outstanding.
	Check(remaining(false, 0.75f, 8, 0) == 80000, "Fresh fast GPU interval must retain the 8 ms minimum");
	Check(remaining(false, 0.75f, 8, 67500) == 12500, "NEW_SIM must count the 6.75 ms already waited by Replay");
	Check(remaining(false, 0.75f, 8, 95000) == 0, "An expired interval cannot get a second wait");
	Check(remaining(false, 1.5f, 4, 96500) == 3500, "Keep sub-millisecond precision on the adaptive deadline");
	Check(remaining(true, 0.75f, 8, 80000) == 350000, "Replay must still yield on new work without bypassing GPU pacing");
	Check(remaining(false, 0.0f, 8, 80000) == 350000, "Unknown GPU keeps conservative pacing");
	Check(remaining(false, 4.0f, 8, 80000) == 350000, "GPU-bound pacing unchanged");
	Check(remaining(false, 0.75f, 3, 80000) == 350000, "Three-buffer pacing unchanged");
}

void TestPaceWaitAverage()
{
	using Policy = mc::gfx::GpuPaceDepthPolicy;
	constexpr double qpcToMs = 1000.0 / 10000000.0;
	// #83306: 1294 Sim + 68 Replay frames. The wait accumulator includes both kinds.
	Check(Policy::AverageWaitMs(1362LL * 150000, qpcToMs, 1362u) == 15.0f,
	      "Sparse Replay inflated the reported wait per frame");
	Check(Policy::AverageWaitMs(30LL * 125000, qpcToMs, 30u) == 12.5f,
	      "A Sim-only window must publish its own wait");
	Check(Policy::AverageWaitMs(62500, qpcToMs, 2u) == 3.125f,
	      "A frame without a fence stall must count in the average");
	Check(Policy::AverageWaitMs(0, qpcToMs, 64u) == 0.0f, "A clean window must clear the previous value");
}

void TestSparseReplayGpuPace()
{
	using Policy = mc::gfx::GpuPaceDepthPolicy;
	// Arizona #83021: 1,336 Sim frames but only 24 Replays. The old 26.29 ms sample
	// never refreshed, although every Sim GPU measurement was between 4 and 8 ms.
	constexpr uint64_t start = 232000u;
	auto run = [&](float simMs, float replayMs, bool fresh) {
		uint32_t depth = 1, cool = 0;
		int32_t hold = 0;
		for (uint64_t i = 1; i <= 1336; ++i) {
			const uint64_t measured = fresh ? start + i - 1 : start;
			const float r = Policy::RecentReplayMs(start + i, measured, replayMs);
			Policy::Step(0u, 68.2f, r > 0.0f ? r : simMs, true, false, false, depth, hold, cool);
		}
		return depth;
	};
	Check(run(5.16f, 26.29f, false) == 2, "#83021 stale Replay sample locked CEF at one frame in flight");
	Check(run(5.16f, 26.29f, true) == 1, "Fresh costly Replay still limits queue depth");
	Check(run(11.0f, 26.29f, false) == 1, "Slow Sim GPU remains protected when Replay stops");
	Check(run(11.0f, 4.6f, false) == 1, "Stale fast Replay must not flood a slow GPU");
	Check(run(11.0f, 4.6f, true) == 2, "Fresh fast Replay must retain throughput");
	Check(Policy::RecentReplayMs(start + 1336, start, 26.29f) == 0.0f, "Late GPU result cannot re-arm old timing");
	Check(Policy::RecentReplayMs(1u, start, 26.29f) == 0.0f, "Frame reset invalidates old timing");
	for (uint32_t writer : { 0u, 1u }) {
		bool pending[2] = { true, true };
		const uint32_t oldest = Policy::ReplayReadSlot(writer, pending);
		Check(oldest == writer, "Two pending timestamps must free the blocked writer first");
		pending[oldest] = false;
		Check(Policy::ReplayReadSlot(writer, pending) == (writer ^ 1u), "Other timestamp must remain reachable");
	}
}

void TestGpuBoundNoReplayCpuBoundVsGpuBound()
{
	using mc::gfx::GpuBoundNoReplayState;

	// Case 1 (#71973 GT 740M, i3-4010U): Sim CPU-bound at 78 Hz (SimHz=100), Gpu=6.10ms, SimExec=3.72ms, Pres=2.31ms.
	// Render/GPU have ~40% headroom -> MUST NOT enter m_gpuBoundNoReplay and kill Replay!
	{
		GpuBoundNoReplayState st{};
		bool anyEntered = false;
		for (int f = 0; f < 40; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 78.0f, 0u, 3.72f, 2.31f, 6.10f, entered);
			if (entered || st.active) anyEntered = true;
		}
		Check(!anyEntered, "#71973 CPU-bound Sim (78Hz, Gpu=6.1ms, RT=6.03ms) must NOT trigger gpuBoundNoReplay");
	}

	// Case 2 (#33980 invariant): Genuinely GPU-bound at 72 FPS (SimHz=100, Gpu=13.2ms, RT=2.0ms).
	// MUST enter m_gpuBoundNoReplay after 12 Sim frames and recover cleanly once GPU drops to 5.0ms.
	{
		GpuBoundNoReplayState st{};
		bool enteredOnce = false;
		for (int f = 0; f < 15; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 72.0f, 0u, 1.8f, 0.2f, 13.2f, entered);
			if (entered) enteredOnce = true;
		}
		Check(enteredOnce && st.active, "#33980 genuinely GPU-bound (Gpu=13.2ms) must activate gpuBoundNoReplay");

		for (int f = 0; f < 12; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 90.0f, 0u, 1.8f, 0.2f, 5.0f, entered);
		}
		Check(!st.active, "#33980 must recover from gpuBoundNoReplay once GPU drops to 5.0ms");
	}

	// Case 3 (#51426 invariant): RT/Present-bound (SimExec=4.0ms, Pres=8.5ms -> RT=12.5ms, Gpu=6.0ms, curFps=78).
	// MUST stay stably active without 12-frame oscillation!
	{
		GpuBoundNoReplayState st{};
		int flips = 0;
		bool prev = false;
		for (int f = 0; f < 120; ++f) {
			bool entered = false;
			const bool cur = st.Update(100u, 0u, 78.0f, 0u, 4.0f, 8.5f, 6.0f, entered);
			if (cur != prev) { ++flips; prev = cur; }
		}
		Check(st.active && flips == 1, "#51426 RT-bound (RT=12.5ms, Gpu=6.0ms) must lock active with 0 oscillation (flips=%d)", flips);
	}

	// Case 4 (#165/#155): When HudEnabled=0, GPU timer must NEVER throttle to 1/32 while gpuBoundNoReplay
	// is active or lastGpuMs is near/over Sim budget, and unavailable timer (lastGpuMs=0) with clean RT headroom recovers.
	{
		uint32_t ctr = 500u;
		for (int f = 0; f < 16; ++f) {
			Check(GpuBoundNoReplayState::ShouldSampleSimGpuTimer(false, true, 5.0f, 100u, ctr),
			      "#165 gpuBoundActive must sample GPU timer every Sim frame even with HUD hidden");
			Check(GpuBoundNoReplayState::ShouldSampleSimGpuTimer(false, false, 9.5f, 100u, ctr),
			      "#165 high lastGpuMs (>=7.8ms) must sample GPU timer every Sim frame even with HUD hidden");
		}
		GpuBoundNoReplayState st{};
		for (int f = 0; f < 15; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 72.0f, 0u, 1.8f, 0.2f, 13.2f, entered);
		}
		Check(st.active, "#165 setup: expected active");
		for (int f = 0; f < 12; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 75.0f, 0u, 2.0f, 0.5f, 0.0f, entered);
		}
		Check(!st.active, "#165 clean RT headroom with unavailable GPU timer (0ms) must recover cleanly");
	}

	// Case 5 (#155 80 FPS trap): Stuck inside [0.78, 0.88)*simBudgetMs deadband (RT=8.2ms, Gpu=8.3ms at SimHz=100)
	// must NOT oscillate early (<120 frames) but MUST reset after 180 frames to re-probe Replay!
	{
		GpuBoundNoReplayState st{};
		for (int f = 0; f < 15; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 72.0f, 0u, 1.8f, 0.2f, 13.2f, entered);
		}
		Check(st.active, "#155 deadband setup: expected active");
		for (int f = 0; f < 179; ++f) {
			bool entered = false;
			st.Update(100u, 0u, 80.0f, 0u, 4.0f, 4.2f, 8.3f, entered);
		}
		Check(st.active, "#155 deadband must stay stable before 180-frame probe threshold");
		bool entered = false;
		st.Update(100u, 0u, 80.0f, 0u, 4.0f, 4.2f, 8.3f, entered);
		Check(!st.active, "#155 deadband probe must exit active at 180 frames to re-probe Replay");
	}
}

void TestCefGpuPaceDepthNo1InFlightTrap()
{
	using mc::gfx::GpuPaceDepthPolicy;

	// Case 1 (#57229 Vega 8 Arizona): effGpu=4.69ms, wsd=0. After a transient cooldown drops depth to 1,
	// it MUST climb back to 2-in-flight instead of staying serialized at 1-in-flight forever!
	{
		uint32_t depth = 1u, cool = 0u;
		int32_t hold = 0;
		for (int f = 0; f < 20; ++f)
			GpuPaceDepthPolicy::Step(0u, 150.0f, 4.69f, true, false, false, depth, hold, cool);
		Check(depth == 2u, "#57229 Arizona Vega 8 (effGpu=4.69ms, wsd=0) must climb back to 2-in-flight (got %u)", depth);
	}

	// Case 2 (#71973 GT 740M Arizona): effGpu=6.10ms, wsd=0. Must init & stay at 2-in-flight!
	{
		uint32_t depth = 0u, cool = 0u;
		int32_t hold = 0;
		for (int f = 0; f < 20; ++f)
			GpuPaceDepthPolicy::Step(0u, 110.0f, 6.10f, true, false, false, depth, hold, cool);
		Check(depth == 2u, "#71973 Arizona GT 740M (effGpu=6.10ms, wsd=0) must keep 2-in-flight (got %u)", depth);
		Check(GpuPaceDepthPolicy::CefMaxLat4Ms() >= 7.5f, "CefMaxLat4Ms must stay aligned with 2-in-flight ceiling (got %.2f)", GpuPaceDepthPolicy::CefMaxLat4Ms());
	}

	// Case 3 (WSD preemption guard invariant): real CEF preemption (wsdCool > 0) or heavy GPU (10.5ms) MUST drop to 1!
	{
		uint32_t depth = 2u, cool = 32u;
		int32_t hold = 0;
		for (int f = 0; f < 20; ++f)
			GpuPaceDepthPolicy::Step(0u, 120.0f, 4.69f, true, false, false, depth, hold, cool);
		Check(depth == 1u, "Active wsdCool must still drop CEF pace depth to 1-in-flight (got %u)", depth);

		depth = 2u; hold = 0u; cool = 0u;
		for (int f = 0; f < 20; ++f)
			GpuPaceDepthPolicy::Step(0u, 90.0f, 10.5f, true, false, false, depth, hold, cool);
		Check(depth == 1u, "Heavy GPU (10.5ms) on CEF must still drop to 1-in-flight (got %u)", depth);
	}
}

void TestVsyncLockDetectionAndBoundedRecovery()
{
	using mc::gfx::VsyncLockRecoveryState;
	using mc::gfx::VsyncLockSample;
	using mc::gfx::VsyncRecoverAction;

	auto makeBase = [](uint32_t monHz, float fps, float presMs, float paceWaitMs, float gpuMs) {
		VsyncLockSample s{};
		s.monHz          = monHz;
		s.capFps         = 0u;
		s.effCfgSimHz    = 100u;
		s.renderFps      = fps;
		s.emaPresMs      = presMs;
		s.emaPaceWaitMs  = paceWaitMs;
		s.lastGpuMs      = gpuMs;
		s.focused        = true;
		s.allowTearing   = true;
		s.swapHasTearing = true;
		s.isUserWindowed = false;
		s.isVirtualGpu   = false;
		s.cameraInterp   = true;
		return s;
	};

	// Case 1 (#57220 RX 580 75Hz lock + #473 HD 7600M WDDM 1.3 non-FSE 60Hz lock):
	// Must trigger Stage 1 (kRefreshSwapChain), Stage 2 (kRecreateSwapChain), Stage 3 (kFallbackLegacySwapChain
	// when non-FSE), then kExhausted once and kNone forever (no infinite retry loop on driver-forced VSync!).
	{
		VsyncLockRecoveryState st{};
		VsyncRecoverAction act1 = VsyncRecoverAction::kNone;
		VsyncRecoverAction act2 = VsyncRecoverAction::kNone;
		VsyncRecoverAction act3 = VsyncRecoverAction::kNone;
		int exhaustedCnt = 0, extraRetries = 0;
		for (int i = 0; i < 60; ++i) {
			VsyncLockSample s = makeBase(75u, 75.0f, 12.12f, 0.0f, 1.50f);
			s.nowMs = 10000ull + static_cast<uint64_t>(i) * 500ull;
			const VsyncRecoverAction a = st.Evaluate(s);
			if (a == VsyncRecoverAction::kRefreshSwapChain) {
				if (act1 == VsyncRecoverAction::kNone) act1 = a; else ++extraRetries;
			} else if (a == VsyncRecoverAction::kRecreateSwapChain) {
				if (act2 == VsyncRecoverAction::kNone) act2 = a; else ++extraRetries;
			} else if (a == VsyncRecoverAction::kFallbackLegacySwapChain) {
				if (act3 == VsyncRecoverAction::kNone) act3 = a; else ++extraRetries;
			} else if (a == VsyncRecoverAction::kExhausted) {
				++exhaustedCnt;
			}
		}
		Check(act1 == VsyncRecoverAction::kRefreshSwapChain, "#57220 75Hz lock must trigger Stage 1 kRefreshSwapChain");
		Check(act2 == VsyncRecoverAction::kRecreateSwapChain, "#57220 persistent 75Hz lock must escalate to Stage 2 kRecreateSwapChain");
		Check(act3 == VsyncRecoverAction::kFallbackLegacySwapChain, "#473 persistent non-FSE VSync lock must escalate to Stage 3 kFallbackLegacySwapChain");
		Check(exhaustedCnt == 1 && extraRetries == 0, "Driver-forced VSync must exhaust cleanly once with 0 extra retries (exh=%d extra=%d)", exhaustedCnt, extraRetries);
	}

	// Case 1b: Exclusive Fullscreen skips legacy BitBlt fallback and exhausts cleanly after Stage 2.
	{
		VsyncLockRecoveryState st{};
		bool sawLegacy = false;
		int exhaustedCnt = 0;
		for (int i = 0; i < 60; ++i) {
			VsyncLockSample s = makeBase(60u, 60.0f, 14.2f, 0.0f, 4.0f);
			s.isExclusiveFs = true;
			s.nowMs = 10000ull + static_cast<uint64_t>(i) * 500ull;
			const VsyncRecoverAction a = st.Evaluate(s);
			if (a == VsyncRecoverAction::kFallbackLegacySwapChain) sawLegacy = true;
			if (a == VsyncRecoverAction::kExhausted) ++exhaustedCnt;
		}
		Check(!sawLegacy && exhaustedCnt == 1, "Exclusive Fullscreen must skip legacy BitBlt fallback and exhaust cleanly after Stage 2");
	}

	// Case 2 (#57127 GT 640 60Hz lock with WaitForGpuPaceSlot absorbing VSync: Pres=0.11ms, PaceWait=14.0ms, Gpu=7.2ms):
	{
		VsyncLockRecoveryState st{};
		bool triggered = false;
		for (int i = 0; i < 10; ++i) {
			VsyncLockSample s = makeBase(60u, 60.0f, 0.11f, 14.0f, 7.2f);
			s.nowMs = 5000ull + static_cast<uint64_t>(i) * 500ull;
			if (st.Evaluate(s) == VsyncRecoverAction::kRefreshSwapChain) triggered = true;
		}
		Check(triggered, "#57127 60Hz lock via PaceWait=14ms (Pres=0.11ms) must trigger kRefreshSwapChain");
	}

	// Case 3 (#54104 Vega 8 60Hz lock in fse=1: Pres=7.46ms, Gpu=8.70ms):
	{
		VsyncLockRecoveryState st{};
		bool triggered = false;
		for (int i = 0; i < 10; ++i) {
			VsyncLockSample s = makeBase(60u, 60.0f, 7.46f, 0.0f, 8.70f);
			s.nowMs = 5000ull + static_cast<uint64_t>(i) * 500ull;
			if (st.Evaluate(s) == VsyncRecoverAction::kRefreshSwapChain) triggered = true;
		}
		Check(triggered, "#54104 60Hz lock (Pres=7.46ms, Gpu=8.70ms) must trigger kRefreshSwapChain");
	}

	// Case 4: False-positive guards (MUST ALL return kNone over 30s!)
	auto assertNeverTriggers = [&](const char *label, VsyncLockSample base) {
		VsyncLockRecoveryState st{};
		bool any = false;
		for (int i = 0; i < 60; ++i) {
			base.nowMs = 10000ull + static_cast<uint64_t>(i) * 500ull;
			if (st.Evaluate(base) != VsyncRecoverAction::kNone) any = true;
		}
		Check(!any, "False positive VSync recovery on: %s", label);
	};

	{ auto s = makeBase(60u, 60.0f, 14.0f, 0.0f, 3.0f); s.capFps = 60u; assertNeverTriggers("MaxFps=60 cap", s); }
	{ auto s = makeBase(60u, 60.0f, 14.0f, 0.0f, 3.0f); s.allowTearing = false; assertNeverTriggers("AllowTearing=0", s); }
	{ auto s = makeBase(60u, 60.0f, 14.0f, 0.0f, 3.0f); s.isUserWindowed = true; assertNeverTriggers("Windowed mode", s); }
	{ auto s = makeBase(60u, 60.0f, 14.0f, 0.0f, 3.0f); s.isVirtualGpu = true; assertNeverTriggers("Virtual GPU", s); }
	{ auto s = makeBase(60u, 60.0f, 14.0f, 0.0f, 15.5f); assertNeverTriggers("Genuinely GPU-bound (15.5ms at 60Hz)", s); }
	{ auto s = makeBase(144u, 144.0f, 0.17f, 0.0f, 2.0f); assertNeverTriggers("OS-cursor Sim-paced 144Hz (Pres=0.17ms)", s); }
	{ auto s = makeBase(60u, 60.0f, 0.15f, 0.0f, 4.0f); assertNeverTriggers("CPU-bound Sim at 60Hz without Present/Pace wait", s); }
	{ auto s = makeBase(60u, 60.0f, 1.0f, 6.0f, 6.5f); assertNeverTriggers("Normal GPU-pace wait (6ms <= Gpu*1.15) at 60Hz", s); }
	{ auto s = makeBase(60u, 60.0f, 14.0f, 0.0f, 3.0f); s.focused = false; assertNeverTriggers("Unfocused window", s); }

	// Case 4b (#165 fractional 45/30 Hz VBlank lock on 60 Hz monitor with Pres >= 0.70*periodMs and fast GPU):
	{
		VsyncLockRecoveryState st{};
		bool triggered30 = false;
		for (int i = 0; i < 10; ++i) {
			auto s = makeBase(60u, 30.0f, 14.5f, 0.0f, 2.5f);
			s.nowMs = 5000ull + static_cast<uint64_t>(i) * 500ull;
			if (st.Evaluate(s) == VsyncRecoverAction::kRefreshSwapChain) triggered30 = true;
		}
		Check(triggered30, "#165 fractional 30Hz VBlank lock on 60Hz monitor (Pres=14.5ms, Gpu=2.5ms) must trigger recovery");
	}

	// Case 5: Recovery success resets stage cleanly after cooldown (so a second spontaneous lock 5 min later can heal!)
	{
		VsyncLockRecoveryState st{};
		uint64_t t = 10000ull;
		bool healed1 = false, healed2 = false;
		for (int i = 0; i < 8; ++i, t += 500ull) {
			auto s = makeBase(60u, 60.0f, 14.5f, 0.0f, 4.0f); s.nowMs = t;
			if (st.Evaluate(s) == VsyncRecoverAction::kRefreshSwapChain) healed1 = true;
		}
		// Now unlocked at 240 FPS for 20s
		for (int i = 0; i < 40; ++i, t += 500ull) {
			auto s = makeBase(60u, 240.0f, 0.5f, 0.0f, 3.5f); s.nowMs = t;
			st.Evaluate(s);
		}
		// Second spontaneous lock 20s later -> must heal again!
		for (int i = 0; i < 8; ++i, t += 500ull) {
			auto s = makeBase(60u, 60.0f, 14.5f, 0.0f, 4.0f); s.nowMs = t;
			if (st.Evaluate(s) == VsyncRecoverAction::kRefreshSwapChain) healed2 = true;
		}
		Check(healed1 && healed2, "Second spontaneous VSync lock after prior recovery must heal again (h1=%d h2=%d)", healed1 ? 1 : 0, healed2 ? 1 : 0);
	}
}

} // namespace

int main()
{
	TestReadbackDoesNotThrottle();
	TestCappedReplayHandoff();
	TestGpuWaitAcrossReplayAndSim();
	TestPaceWaitAverage();
	TestSparseReplayGpuPace();
	TestGpuBoundNoReplayCpuBoundVsGpuBound();
	TestCefGpuPaceDepthNo1InFlightTrap();
	TestVsyncLockDetectionAndBoundedRecovery();
	if (g_fails != 0) {
		fprintf(stderr, "fps_lock_regression: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("fps_lock_regression: PASS (capped Replay handoff, Issue #6 GpuBoundNoReplay, CEF 2-in-flight pace, VSync lock recovery + false-positive guards)\n");
	return 0;
}
