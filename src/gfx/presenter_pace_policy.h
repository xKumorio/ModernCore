// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>
#include <cmath>
#include <stdint.h>

namespace mc::gfx {

enum class PresentWork : uint8_t { Flush, Minimized, Visible };

inline PresentWork ClassifyPresentWork(bool minimized, bool hasColor)
{
	// Readback and upload submissions also suppress Present, but their caller may be blocked on the result.
	if (!hasColor) return PresentWork::Flush;
	return minimized ? PresentWork::Minimized : PresentWork::Visible;
}

// Mid-frame arena flushes (PresentWork::Flush) do not present; switching to the resolved 1x 2D target
// would split subsequent draws of the same frame across two surfaces once the tail resumes on mainColor.
inline constexpr bool CanUseMsaa2dForWork(PresentWork work) noexcept
{
	return work != PresentWork::Flush;
}

struct TrimSnapshotKeep {
	bool keepSimSnaps = false;
	bool keepMsaaTargets = false;
};

// Under VA Guard (CmdOp::RetainedTrimPools), never release snapshot/MSAA targets that the currently
// executing Sim frame already populated or is about to use: dropping m_simStartColor mid-frame forces
// Replay to allocate a zero-initialized (black) snapshot and copy it over mainColorRes (#522).
inline constexpr TrimSnapshotKeep ComputeTrimSnapshotKeep(bool hasSimStartSnap, bool mainIsMsaa,
                                                          bool hasResolvedMain) noexcept
{
	return TrimSnapshotKeep{ hasSimStartSnap, mainIsMsaa || hasResolvedMain };
}

inline constexpr bool CanRestoreSimStartSnapshot(bool snapsOk, bool hasSimStartSnap,
                                                 bool overwritesMainFirst) noexcept
{
	return snapsOk && hasSimStartSnap && !overwritesMainFirst;
}

// [SimThread] A delayed scene may be displaying the previous submission.
struct ReplayBlockTrace {
	enum Reason : uint32_t {
		Surface = 1u, Texture = 2u, Buffer = 4u, OffscreenConflict = 8u, UploadSplit = 16u,
		ResetDevice = 32u, Menu = 64u, NoView = 128u, Incomplete = 256u, Minimized = 512u
	};
	uint32_t current = 0;
	uint32_t last = UINT32_MAX;
	uint64_t lastFrame = 0;

	void Submitted(uint64_t frame, bool menu, bool hasView, bool complete, bool minimized)
	{
		lastFrame = frame;
		last = current;
		if (menu) last |= Menu;
		if (!hasView) last |= NoView;
		if (!complete) last |= Incomplete;
		if (minimized) last |= Minimized;
		current = 0;
	}

	uint32_t Previous(uint64_t frame) const
	{
		return frame && lastFrame == frame - 1 ? last : UINT32_MAX;
	}
};

struct PresentSchedule {
	int64_t nextQpc = 0;
	int64_t lastEvalQpc = 0;
	uint32_t capFps = 0;

	int64_t ClampEvalQpc(int64_t candidate, int64_t freq) const
	{
		// A shorter camera lead must not rewind time across consecutive frames.
		if (lastEvalQpc > 0 && candidate < lastEvalQpc && lastEvalQpc - candidate < freq / 20LL)
			return lastEvalQpc;
		return candidate;
	}

	bool SetCap(uint32_t cap)
	{
		if (capFps == cap) return false;
		capFps = cap;
		nextQpc = 0;
		return true;
	}

	bool TryAdvance(int64_t now, int64_t period)
	{
		if (nextQpc > now) return false;
		if (nextQpc == 0) nextQpc = now;
		nextQpc += period;
		// A late frame consumes only its own slot; never leave the next deadline due now or in the past.
		if (nextQpc <= now) nextQpc = now + period;
		return true;
	}
};

// Lead camera/pose evalQpc and pre-exec wake time by actual RenderThread execution time (never capped by
// DXGI Present() call duration, which is ~0.2 ms under tearing and previously crushed 2.9 ms SimExec lead
// down to 0.8 ms, creating a 2:1 NEW_SIM/REP#1 phase-beat judder on Amazing Online at MaxFps > SimHz).
inline float ComputeSimLeadMs(float emaSimLeadMs, uint32_t capFps, bool paceWithCap) noexcept
{
	const float capBound = (paceWithCap && capFps > 0u)
		? (std::min)(5.0f, 0.85f * (1000.0f / static_cast<float>(capFps)))
		: 5.0f;
	const float hi = (std::max)(0.8f, capBound);
	return (std::clamp)(emaSimLeadMs, 0.25f, hi);
}

// Uncapped evalQpc phase-alignment lead: shift only the path with larger total (exec + Present)
// latency forward by the measured delta so NEW_SIM, REP#1, and REP#2+ land at the same eval->Present
// offset. On Present/GPU-bound cards (#429/#447620) Present() absorbs the exec difference, so an
// exec-only lead artificially created a 60 Hz sawtooth between NEW_SIM and REP#1.
inline float ComputeUncappedEvalLeadMs(float selfTotMs, float refTotMs, float fallbackExecMs) noexcept
{
	if (selfTotMs > 0.1f && refTotMs > 0.1f) {
		const float diff = selfTotMs - refTotMs;
		return (diff > 0.0f) ? (std::min)(diff, 5.0f) : 0.0f;
	}
	return (fallbackExecMs > 0.02f) ? (std::clamp)(fallbackExecMs, 0.25f, 5.0f) : 0.0f;
}

inline int64_t ClampPresentLeadQpc(int64_t leadQpc, int64_t minPeriod) noexcept
{
	if (leadQpc <= 0 || minPeriod <= 0) return 0LL;
	// int64_t is long on LP64 hosts and long long on MSVC, so the literal needs the same type:
	// without the cast this header cannot be included from a host test at all.
	return (std::min)(leadQpc, static_cast<int64_t>((minPeriod * 85LL) / 100LL));
}

// Whether WaitForGpuPaceSlot may block the RenderThread. The opt-out exists because the wait is not free:
// a 1.4 log from an RTX 2060 SUPER shows paceWait at 67%% of every frame (1.72 of 2.58 ms) with the GPU
// itself busy 0.81 ms, i.e. the wait costs more than the work it gates. Virtual GPUs already bypass it
// (DXGI_PRESENT_DO_NOT_WAIT starves the driver queue on real hardware, so they are never bypassed there).
inline bool BypassGpuPaceQuery(bool cfgGpuPace, bool virtualGpu, bool appleMetal) noexcept
{
	if (!cfgGpuPace) return true;
	return virtualGpu && !appleMetal;
}

struct GpuBoundNoReplayState {
	uint32_t noReplaySimStreak   = 0u;
	uint32_t gpuRecoverStreak    = 0u;
	uint32_t deadbandProbeStreak = 0u;
	bool     active              = false;

	void Reset() {
		noReplaySimStreak   = 0u;
		gpuRecoverStreak    = 0u;
		deadbandProbeStreak = 0u;
		active              = false;
	}

	// Effective frame-rate budget for GPU saturation detection: Replay targets effCfgSimHz when cap > effCfgSimHz
	// (or uncapped), capped lockstep targets cap (e.g. MaxFps=60 <= SimHz=100 on 15W iGPU/DXVK, #257),
	// and uncapped lockstep (SimHz=0, MaxFps=0) falls back to 60 Hz so heavy GPU stalls still cap queue latency.
	static constexpr uint32_t EffectiveTargetHz(uint32_t effCfgSimHz, uint32_t cap) noexcept {
		if (effCfgSimHz > 0u && (cap == 0u || cap > effCfgSimHz)) return effCfgSimHz;
		if (cap > 0u) return cap;
		return 60u;
	}

	static uint32_t NonReplayPaceDepth(bool gpuBoundActive, float lastGpuMs, float emaSimExecMs, float curFps) noexcept {
		if (!gpuBoundActive) return 0u;
		if (lastGpuMs >= 14.0f || emaSimExecMs >= 16.0f || (curFps > 1.0f && curFps < 55.0f))
			return 1u;
		return 2u;
	}

	// Non-replay GPU queue pacing (#429/#460120/#460156): when CameraInterp=0 (or cap<=SimHz) with GpuPace=1
	// on a >=2 ms GPU under CEF or blocking DXGI Present, keep 2 frames in flight so Present(0,0) does not
	// fill the swapchain and stall SimThread in WaitSlot for 6-10 ms every ~40 ms; fast GPUs (<2 ms) stay at 0.
	static uint32_t NonReplayQueuePaceDepth(bool gpuBoundActive, bool hasCef, float lastGpuMs,
	                                        float emaSimExecMs, float emaPresMs, float curFps) noexcept {
		if (gpuBoundActive) return NonReplayPaceDepth(true, lastGpuMs, emaSimExecMs, curFps);
		if (lastGpuMs >= 2.0f && (hasCef || emaPresMs >= 0.8f)) return 2u;
		return 0u;
	}

	bool Update(uint32_t effCfgSimHz, uint32_t cap, float curFps, uint32_t replayExecForSim,
	            float emaSimExecMs, float emaPresMs, float lastGpuMs, bool &outJustEntered,
	            float emaPaceWaitMs = 0.0f) {
		outJustEntered = false;
		const uint32_t targetHz = EffectiveTargetHz(effCfgSimHz, cap);
		const float simBudgetMs = 1000.0f / static_cast<float>(targetHz);
		// Include GPU pace wait when GPU timestamps are unavailable (<=0) so activating WaitForGpuPaceSlot
		// does not move GPU blocking out of SimExec and cause 12-frame active/inactive oscillation.
		const float rtFrameMs   = emaSimExecMs + emaPresMs + ((lastGpuMs <= 0.0f) ? emaPaceWaitMs : 0.0f);
		if (!active) {
			// Only classify as GPU/RT-bound when GPU or RenderThread is actually near/over target budget:
			// a CPU-bound SimThread (e.g. 78 Hz Sim with 6.1 ms GPU and 6.0 ms RT, #71973) has ample GPU
			// headroom and MUST keep Replay pinned instead of entering a Replay-starved death spiral.
			const bool gpuOrRtBusy = (lastGpuMs >= simBudgetMs * 0.88f) ||
			                         (rtFrameMs >= simBudgetMs * 0.88f) ||
			                         (lastGpuMs <= 0.0f && rtFrameMs <= 0.0f);
			if (replayExecForSim == 0u && curFps > 1.0f && curFps < static_cast<float>(targetHz) * 0.94f && gpuOrRtBusy) {
				if (++noReplaySimStreak >= 12u) {
					active              = true;
					gpuRecoverStreak    = 0u;
					deadbandProbeStreak = 0u;
					outJustEntered      = true;
				}
			} else {
				noReplaySimStreak = 0u;
			}
		} else {
			const bool rtHeadroom = (rtFrameMs > 0.0f && rtFrameMs < simBudgetMs * 0.78f);
			// When GPU timestamp is unavailable (<=0 on disjoint/driver stall), allow clean RT headroom to recover.
			const bool gpuFast    = rtHeadroom && (lastGpuMs <= 0.0f || lastGpuMs < simBudgetMs * 0.78f);
			const bool fpsUp      = (curFps >= static_cast<float>(targetHz) * 0.98f) &&
			                        (rtFrameMs <= 0.0f || rtFrameMs < simBudgetMs * 0.88f);
			// Escape [0.78, 0.88) * simBudgetMs deadband after 180 Sim frames (#155 80 FPS trap) without disturbing
			// genuinely RT/GPU-bound (>= 0.88) locks (#51426).
			const bool inDeadband = (rtFrameMs > 0.0f && rtFrameMs < simBudgetMs * 0.88f) &&
			                        (lastGpuMs <= 0.0f || lastGpuMs < simBudgetMs * 0.88f);
			if (gpuFast || fpsUp) {
				deadbandProbeStreak = 0u;
				if (++gpuRecoverStreak >= 12u) Reset();
			} else if (inDeadband) {
				gpuRecoverStreak = 0u;
				if (++deadbandProbeStreak >= 180u) Reset();
			} else {
				gpuRecoverStreak    = 0u;
				deadbandProbeStreak = 0u;
			}
		}
		return active;
	}

	// Never throttle GPU timestamp polling to 1/32 when GpuBoundNoReplay is active or lastGpuMs is near/over
	// the target budget; otherwise HudEnabled=0 traps m_lastGpuMs stale and locks FPS at 60/80 until relog (#165/#155/#257).
	static bool ShouldSampleSimGpuTimer(bool hudActive, bool gpuBoundActive, float lastGpuMs,
	                                    uint32_t effCfgSimHz, uint32_t &hiddenCounter, uint32_t cap = 0u) {
		if (hudActive || gpuBoundActive) return true;
		const uint32_t targetHz = EffectiveTargetHz(effCfgSimHz, cap);
		if (targetHz > 0u && lastGpuMs >= (1000.0f / static_cast<float>(targetHz)) * 0.78f)
			return true;
		++hiddenCounter;
		return (hiddenCounter & (hiddenCounter < 256u ? 7u : 31u)) == 0u;
	}
};

// Backpressure cap for queued visible Sim frames in D3D11Presenter::m_pendingWork:
// keeps normal latency equivalent to quad-buffering (2), tightens to 1 when GPU-bound (#257) so SimThread
// never stacks 3-7 frames (100-300 ms) of stale input ahead of RenderThread, and opens the full cushion
// only while RenderThread is actively waiting on Async VS shader compilation (#390502).
inline int MaxQueuedVisibleFrames(bool gpuBoundActive, bool awaitingPendingVs, int maxSlots) noexcept
{
	const int hardMax = (std::max)(1, maxSlots - 2);
	if (awaitingPendingVs) return hardMax;
	return (std::min)(hardMax, gpuBoundActive ? 1 : 2);
}

struct GpuPaceDepthPolicy {
	static constexpr uint32_t kReplaySampleInterval = 128u;

	static float AverageWaitMs(int64_t totalQpc, double qpcToMs, uint32_t frameCount)
	{
		return frameCount ? static_cast<float>(static_cast<double>(totalQpc) * qpcToMs / static_cast<double>(frameCount)) : 0.0f;
	}

	static uint32_t ReplayReadSlot(uint32_t writer, const bool (&pending)[2])
	{
		// When both slots are pending the writer points at the oldest query.
		return pending[writer] ? writer : (writer ^ 1u);
	}

	static float RecentReplayMs(uint64_t frame, uint64_t measuredFrame, float ms)
	{
		// Sparse Replays can take minutes to renew one sample. One full sampling interval
		// of Sim submissions without a replacement makes the Sim GPU time more representative.
		return frame >= measuredFrame && frame - measuredFrame < kReplaySampleInterval ? ms : 0.0f;
	}

	static int64_t WaitBudgetQpc(bool yieldOnWork, float effGpu, uint32_t buffers, int64_t freq, int64_t waited)
	{
		if (yieldOnWork || !(effGpu > 0.0f && effGpu < 4.0f) || buffers < 4u) {
			const int64_t capMs = (!yieldOnWork && effGpu > 25.0f)
				? (std::min)(static_cast<int64_t>(80), static_cast<int64_t>(effGpu * 1.5f))
				: static_cast<int64_t>(35);
			return (freq * capMs) / 1000LL;
		}

		// A new Sim can interrupt Replay on the same outstanding fence. Both waits precede one Present.
		// int64_t is long long on MSVC and long on the LP64 hosts, so the literal needs the same type:
		// without the cast this header cannot be included from a host test at all.
		const int64_t limitMs = (std::max)(static_cast<int64_t>(8), static_cast<int64_t>(effGpu * 4.0f + 4.0f));
		return (std::max)(0LL, (freq * limitMs) / 1000LL - waited);
	}

	// On CEF servers (Amazing/Arizona), keep 2-in-flight up to 7.5/9.5 ms so mid/low-end GPUs (Vega 8, GT 740M,
	// MX130 at 4.5-7.5 ms, #57229/#71973) pipeline smoothly instead of serializing in 1-in-flight lockstep;
	// wsdCool still drops immediately to 1-in-flight on any real Chromium CEF preemption stall.
	static constexpr float CefInit2InFlightMs()  { return 8.00f; }
	static constexpr float CefClimb2InFlightMs() { return 7.50f; }
	static constexpr float CefDrop1InFlightMs()  { return 9.50f; }
	static constexpr float CefMaxLat4Ms()        { return 9.50f; }

	static float CefPreemptPresThresholdMs(float effGpuMs) {
		return (std::max)(4.00f, effGpuMs * 1.15f);
	}

	static uint32_t Step(uint32_t cap, float fps, float effGpu, bool hasCef, bool directBb, bool isVirtualGpu,
	                     uint32_t &paceDepthState, int32_t &paceHoldFrames, uint32_t &wsdCooldownFrames) {
		uint32_t maxAllowed = 4u;
		if (cap > 0u && cap < 120u) maxAllowed = 1u;
		else if (cap > 0u && cap < 500u) maxAllowed = 2u;
		else if (cap > 0u && cap < 2000u) maxAllowed = 3u;
		if (isVirtualGpu && maxAllowed > 3u) maxAllowed = 3u;
		if (hasCef && maxAllowed > (directBb ? 3u : 2u)) maxAllowed = directBb ? 3u : 2u;

		const bool wsdCool = (wsdCooldownFrames > 0u);
		if (wsdCool) --wsdCooldownFrames;
		if (paceDepthState == 0u) {
			uint32_t init = 1u;
			if (effGpu < 0.65f && (fps <= 0.0f || fps >= 1800.0f)) init = 4u;
			else if (effGpu < 1.50f && (fps <= 0.0f || fps >= 500.0f)) init = 3u;
			else if (effGpu < 12.0f) init = 2u;
			if (hasCef) {
				const uint32_t cefCap = wsdCool ? 1u
				    : ((effGpu > 0.0f && effGpu < 0.70f) ? 3u
				    : ((effGpu > 0.0f && effGpu < CefInit2InFlightMs()) ? 2u : 1u));
				if (init > cefCap) init = cefCap;
			}
			paceDepthState = (init > maxAllowed) ? maxAllowed : init;
			paceHoldFrames = 0;
			return paceDepthState;
		}
		const uint32_t cur = paceDepthState;
		if (cur > maxAllowed) {
			paceDepthState = maxAllowed;
			paceHoldFrames = 0;
			return paceDepthState;
		}
		uint32_t want = cur;
		if (cur == 1u) {
			if (!wsdCool && maxAllowed >= 2u &&
			    (hasCef ? (effGpu > 0.0f && effGpu < CefClimb2InFlightMs()) : (effGpu < 10.0f)))
				want = 2u;
		} else if (cur == 2u) {
			if (wsdCool || (hasCef ? (effGpu <= 0.0f || effGpu > CefDrop1InFlightMs()) : (effGpu > 14.0f)))
				want = 1u;
			else if (maxAllowed >= 3u &&
			         (hasCef ? (effGpu > 0.0f && effGpu < 0.65f)
			                 : (effGpu < 1.35f && (fps <= 0.0f || fps >= 540.0f))))
				want = 3u;
		} else if (cur == 3u) {
			if (wsdCool || (hasCef ? (effGpu <= 0.0f || effGpu > 0.80f)
			                       : (effGpu > 1.70f || (fps > 0.0f && fps < 450.0f))))
				want = 2u;
			else if (!hasCef && maxAllowed >= 4u && effGpu < 0.58f && (fps <= 0.0f || fps >= 1900.0f))
				want = 4u;
		} else if (wsdCool || effGpu > 0.75f || (fps > 0.0f && fps < 1650.0f)) {
			want = 3u;
		}
		if (want != cur) {
			// Count consecutive samples in one direction, even when both transitions are possible.
			paceHoldFrames = want > cur ? (std::max)(0, paceHoldFrames) + 1 : (std::min)(0, paceHoldFrames) - 1;
			if (paceHoldFrames >= 16 || paceHoldFrames <= -16) {
				paceDepthState = want;
				paceHoldFrames = 0;
			}
		} else {
			paceHoldFrames = 0;
		}
		return paceDepthState;
	}
};

enum class VsyncRecoverAction : uint8_t {
	kNone              = 0u,
	kRefreshSwapChain  = 1u,
	kRecreateSwapChain = 2u,
	kExhausted         = 3u,
};

struct VsyncLockSample {
	uint64_t nowMs          = 0ull;
	uint32_t monHz          = 60u;
	uint32_t capFps         = 0u;
	uint32_t effCfgSimHz    = 0u;
	float    renderFps      = 0.0f;
	float    emaPresMs      = 0.0f;
	float    emaPaceWaitMs  = 0.0f;
	float    lastGpuMs      = 0.0f;
	bool     focused        = false;
	bool     allowTearing   = false;
	bool     swapHasTearing = false;
	bool     isUserWindowed = false;
	bool     isVirtualGpu          = false;
	bool     cameraInterp          = false;
	bool     externalOverlayActive = false;
};

struct VsyncLockRecoveryState {
	static constexpr uint32_t kStage1Windows      = 6u;     // 3.0s sustained at monHz -> ResizeBuffers / FSE refresh
	static constexpr uint32_t kStage2Windows      = 8u;     // 4.0s still locked -> RecreateSwapChain
	static constexpr uint32_t kUnlockedResetWin   = 4u;     // 2.0s cleanly above monHz -> clear recovery stage
	static constexpr uint64_t kEpisodeCooldownMs  = 15000ull;
	static constexpr uint64_t kStageRetryGapMs    = 4000ull;

	uint32_t lockedWindows   = 0u;
	uint32_t unlockedWindows = 0u;
	uint8_t  stage           = 0u;
	bool     exhausted       = false;
	uint64_t lastActionMs    = 0ull;

	void ResetOnFocusOrReset() {
		lockedWindows   = 0u;
		unlockedWindows = 0u;
		stage           = 0u;
		exhausted       = false;
	}

	VsyncRecoverAction Evaluate(const VsyncLockSample &s) {
		if (!s.focused || !s.allowTearing || !s.swapHasTearing || s.isUserWindowed || s.isVirtualGpu ||
		    s.externalOverlayActive || s.monHz < 30u || s.monHz > 240u) {
			lockedWindows = 0u;
			return VsyncRecoverAction::kNone;
		}
		if (s.capFps > 0u && s.capFps <= s.monHz + 5u) {
			lockedWindows = 0u;
			return VsyncRecoverAction::kNone;
		}
		if (s.effCfgSimHz > 0u && !s.cameraInterp && s.effCfgSimHz <= s.monHz + 5u) {
			lockedWindows = 0u;
			return VsyncRecoverAction::kNone;
		}

		const float monHzF = static_cast<float>(s.monHz);
		if (s.renderFps >= monHzF * 1.10f) {
			lockedWindows = 0u;
			if (++unlockedWindows >= kUnlockedResetWin &&
			    (lastActionMs == 0ull || (s.nowMs >= lastActionMs && s.nowMs - lastActionMs >= kEpisodeCooldownMs))) {
				stage     = 0u;
				exhausted = false;
			}
			return VsyncRecoverAction::kNone;
		}
		unlockedWindows = 0u;

		const float periodMs    = 1000.0f / monHzF;
		const float hzTol       = (std::max)(1.5f, monHzF * 0.025f);
		const bool  fpsAtFullHz = (fabsf(s.renderFps - monHzF) <= hzTol);
		const bool  fpsAtFracHz = (s.emaPresMs >= periodMs * 0.70f) &&
		                          (fabsf(s.renderFps - monHzF * 0.75f) <= hzTol ||
		                           fabsf(s.renderFps - monHzF * 0.50f) <= hzTol);
		const bool  fpsAtHz     = fpsAtFullHz || fpsAtFracHz;
		const bool  gpuNotBound = (s.lastGpuMs <= 0.0f || s.lastGpuMs < periodMs * 0.85f);
		const bool  waitBlocked = (s.emaPresMs >= (std::max)(1.0f, periodMs * 0.30f)) ||
		                          (s.emaPaceWaitMs >= (std::max)(1.5f, periodMs * 0.55f) &&
		                           (s.lastGpuMs <= 0.0f || s.emaPaceWaitMs > s.lastGpuMs * 1.15f));

		if (!fpsAtHz || !gpuNotBound || !waitBlocked) {
			lockedWindows = 0u;
			return VsyncRecoverAction::kNone;
		}
		if (exhausted)
			return VsyncRecoverAction::kNone;

		++lockedWindows;
		if (stage == 0u) {
			if (lockedWindows >= kStage1Windows &&
			    (lastActionMs == 0ull || (s.nowMs >= lastActionMs && s.nowMs - lastActionMs >= kEpisodeCooldownMs))) {
				stage         = 1u;
				lockedWindows = 0u;
				lastActionMs  = s.nowMs;
				return VsyncRecoverAction::kRefreshSwapChain;
			}
		} else if (stage == 1u) {
			if (lockedWindows >= kStage2Windows &&
			    (s.nowMs >= lastActionMs && s.nowMs - lastActionMs >= kStageRetryGapMs)) {
				stage         = 2u;
				lockedWindows = 0u;
				lastActionMs  = s.nowMs;
				return VsyncRecoverAction::kRecreateSwapChain;
			}
		} else {
			if (lockedWindows >= kStage2Windows &&
			    (s.nowMs >= lastActionMs && s.nowMs - lastActionMs >= kStageRetryGapMs)) {
				exhausted     = true;
				lockedWindows = 0u;
				lastActionMs  = s.nowMs;
				return VsyncRecoverAction::kExhausted;
			}
		}
		return VsyncRecoverAction::kNone;
	}
};

struct DisplayLuid {
	uint32_t low  = 0u;
	int32_t  high = 0;

	bool IsZero() const { return low == 0u && high == 0; }
	bool operator==(const DisplayLuid &o) const { return low == o.low && high == o.high; }
	bool operator!=(const DisplayLuid &o) const { return !(*this == o); }
};

struct DisplayPathLuid {
	DisplayLuid sourceLuid{};
	DisplayLuid targetLuid{};
};

inline bool IsCrossAdapterDisplayTopology(bool isVirtualGpu, uint32_t vramMb, bool adapterHasOutputs,
                                          DisplayLuid renderLuid, const DisplayPathLuid *matchedPaths,
                                          size_t matchedPathCount, DisplayLuid *outDisplayLuid = nullptr)
{
	if (outDisplayLuid) *outDisplayLuid = DisplayLuid{};
	if (isVirtualGpu) return false;
	if (matchedPaths && matchedPathCount > 0u && !renderLuid.IsZero()) {
		for (size_t i = 0u; i < matchedPathCount; ++i) {
			const DisplayPathLuid &p = matchedPaths[i];
			const DisplayLuid disp = !p.targetLuid.IsZero() ? p.targetLuid : p.sourceLuid;
			if (outDisplayLuid && outDisplayLuid->IsZero() && !disp.IsZero())
				*outDisplayLuid = disp;
			const bool targetDiff = !p.targetLuid.IsZero() && (p.targetLuid != renderLuid);
			const bool sourceDiff = !p.sourceLuid.IsZero() && (p.sourceLuid != renderLuid);
			if (targetDiff || sourceDiff) {
				if (outDisplayLuid) *outDisplayLuid = targetDiff ? p.targetLuid : p.sourceLuid;
				return true;
			}
		}
		return false;
	}
	return !adapterHasOutputs && (vramMb >= 512u);
}

enum class FseModeAction : uint8_t {
	kBorderlessWindowed        = 0u,
	kEnterExclusiveFullscreen  = 1u,
	kKeepBorderlessFlipTearing = 2u,
};

struct ExclusiveFullscreenPolicyInput {
	bool wantConfigFse             = false;
	bool focused                   = false;
	bool userWindowed              = false;
	bool crossAdapterDisplay       = false;
	bool swapChainHasTearing       = false;
	bool allowTearing              = false;
	bool crossAdapterTearingBroken = false;
};

inline FseModeAction EvaluateExclusiveFullscreenPolicy(const ExclusiveFullscreenPolicyInput &in)
{
	if (!in.wantConfigFse || !in.focused || in.userWindowed)
		return FseModeAction::kBorderlessWindowed;
	// On cross-adapter hybrid displays (Optimus / MSHybrid: dGPU renders, iGPU drives the panel),
	// hardware Exclusive Fullscreen cannot physically exist; DXGI SetFullscreenState(TRUE) enters
	// emulated cross-adapter FSE and forbids DXGI_PRESENT_ALLOW_TEARING, dropping CASO/DirectFlip
	// throughput (#71159/#77337: 1269 -> 990/781 FPS, 1% low 860 -> 126 FPS, Pres 0.34 -> 1.17 ms).
	// If Stage 2 VSync recovery proved Borderless Flip tearing stayed VSync-locked (#165), permit FSE escalation.
	if (in.crossAdapterDisplay && in.swapChainHasTearing && in.allowTearing && !in.crossAdapterTearingBroken)
		return FseModeAction::kKeepBorderlessFlipTearing;
	return FseModeAction::kEnterExclusiveFullscreen;
}

// DXGI switches the monitor mode only when real FSE will be entered. When the policy keeps Borderless
// Flip, the emulated-fullscreen path must switch it, or a non-native window covers only a corner.
inline bool ExclusiveFullscreenOwnsDisplayMode(bool cfgFse, bool crossAdapterDisplay, bool swapChainHasTearing,
                                               bool allowTearing, bool crossAdapterTearingBroken = false)
{
	return cfgFse && !(crossAdapterDisplay && swapChainHasTearing && allowTearing && !crossAdapterTearingBroken);
}

inline float UpdateHybridPresentPaceDelayMs(float curDelayMs, float presMs)
{
	// Adaptive pre-Present sleep on Optimus/MSHybrid laptops: rises on real Present stalls (> 0.85 ms,
	// #50260) and decays below 0.50 ms so fast Win11 CASO laptops (0.34-0.38 ms steady-state Present,
	// #77337) recover cleanly to 0.0 ms after transient spikes.
	if (presMs > 0.85f)
		return (std::min)(4.0f, curDelayMs + (std::min)(1.0f, (presMs - 0.55f) * 0.35f));
	if (presMs < 0.50f && curDelayMs > 0.0f)
		return (curDelayMs > 0.20f) ? (std::max)(0.0f, curDelayMs * 0.85f - 0.05f) : 0.0f;
	return curDelayMs;
}

// Tracks external DWM/OS overlay FSE ejections (e.g. Windows Volume OSD, Xbox Game Bar) while the
// game stays focused so we yield smoothly to Borderless Flip instead of thrashing SetFullscreenState(TRUE) (#15).
struct FseExternalDropState {
	static constexpr uint64_t kBaseBackoffMs      = 6000ull;  // > typical 3-5s Volume OSD display duration
	static constexpr uint64_t kMaxBackoffMs       = 30000ull;
	static constexpr uint64_t kStableResetMs      = 15000ull;
	static constexpr uint32_t kSessionYieldDrops  = 8u;       // persistent overlay (e.g. Radeon/CEF) -> stop 30s FSE thrashing

	uint32_t consecutiveDrops = 0u;
	uint64_t cooldownUntilMs  = 0ull;
	uint64_t stableSinceMs    = 0ull;
	bool     overlayActive    = false;

	void Reset() {
		consecutiveDrops = 0u;
		cooldownUntilMs  = 0ull;
		stableSinceMs    = 0ull;
		overlayActive    = false;
	}

	uint64_t ComputeBackoffMs() const {
		const uint32_t shift = (consecutiveDrops > 0u) ? ((consecutiveDrops - 1u < 3u) ? (consecutiveDrops - 1u) : 3u) : 0u;
		const uint64_t ms    = kBaseBackoffMs << shift;
		return (ms > kMaxBackoffMs) ? kMaxBackoffMs : ms;
	}

	uint64_t OnExternalDrop(uint64_t nowMs) {
		if (consecutiveDrops < kSessionYieldDrops) ++consecutiveDrops;
		const uint64_t backoffMs = ComputeBackoffMs();
		cooldownUntilMs = nowMs + backoffMs;
		stableSinceMs   = 0ull;
		overlayActive   = true;
		return backoffMs;
	}

	uint64_t OnReentryFailed(uint64_t nowMs) {
		return OnExternalDrop(nowMs);
	}

	void OnFseEntered(uint64_t nowMs) {
		overlayActive   = false;
		cooldownUntilMs = 0ull;
		stableSinceMs   = nowMs;
	}

	void OnStableTick(uint64_t nowMs, bool inFse) {
		if (!inFse) return;
		overlayActive = false;
		if (stableSinceMs == 0ull) {
			stableSinceMs = nowMs;
		} else if (nowMs >= stableSinceMs && (nowMs - stableSinceMs) >= kStableResetMs) {
			consecutiveDrops = 0u;
		}
	}

	bool IsSessionYielded() const {
		return overlayActive && (consecutiveDrops >= kSessionYieldDrops);
	}

	bool IsCoolingDown(uint64_t nowMs) const {
		return overlayActive && (IsSessionYielded() || ((cooldownUntilMs != 0ull) && (nowMs < cooldownUntilMs)));
	}
};

// Debounces OS cursor visibility across rapid UI/chat hover cursor handle swaps (Arrow <-> IBeam <-> Hand)
// so transient SetCursor(nullptr) / WM_SETCURSOR frames never trigger redundant software BlitCursorOverlay flicker (#15).
struct OsCursorOverlayState {
	static constexpr uint64_t kSteadyPollMs       = 32ull;
	static constexpr uint64_t kFallbackPollMs     = 16ull;
	static constexpr uint32_t kHiddenThreshold    = 4u; // ~128 ms sustained !CURSOR_SHOWING before software fallback
	static constexpr uint32_t kNullHandleThresh   = 6u; // ~192 ms sustained CURSOR_SHOWING + hCursor==nullptr

	bool      initialized    = false;
	bool      osCursorActive = false;
	uint32_t  hiddenStreak   = 0u;
	uintptr_t lastHandle     = 0u;

	void OnCursorHidden() {
		initialized    = false;
		osCursorActive = false;
		hiddenStreak   = 0u;
		lastHandle     = 0u;
	}

	uint64_t PollIntervalMs() const {
		return osCursorActive ? kSteadyPollMs : kFallbackPollMs;
	}

	// Returns true when software D3D9 BlitCursorOverlay should run, false when native OS cursor handles rendering.
	bool Update(bool getCursorOk, bool osShowing, uintptr_t handle) {
		if (getCursorOk && osShowing && handle != 0u) {
			initialized    = true;
			osCursorActive = true;
			hiddenStreak   = 0u;
			lastHandle     = handle;
			return false;
		}
		if (!initialized) {
			initialized    = true;
			osCursorActive = false;
			hiddenStreak   = 0u;
			return true;
		}
		if (osCursorActive) {
			const uint32_t thresh = (getCursorOk && osShowing && handle == 0u) ? kNullHandleThresh : kHiddenThreshold;
			if (++hiddenStreak < thresh)
				return false;
			osCursorActive = false;
			hiddenStreak   = 0u;
		}
		return true;
	}
};

// Effective SimHz that SimThread is actually paced to. When DecoupledLoop is inactive
// (DecoupledTick=0 or Sentinel below L4), SimThread runs unpaced, so Presenter must NOT
// assume SimThread enforces MaxFps or downsample by SimHz/MaxFps (#430/#447356).
inline constexpr uint32_t EffectivePacedSimHz(bool decoupledActive, uint32_t resolvedSimHz) noexcept
{
	return decoupledActive ? resolvedSimHz : 0u;
}

inline constexpr bool ShouldPresenterWaitForCap(uint32_t cap, uint32_t effCfgSimHz,
                                                bool equalCapReplay = false) noexcept
{
	return cap > 0u && (effCfgSimHz == 0u || cap != effCfgSimHz || equalCapReplay);
}

// A 1:1 stride is owned by DecoupledLoop only while it is actually installed. In coupled mode
// the presenter must still enforce MaxFps (#447356).
inline constexpr bool ShouldSkipPresentCapWait(bool decoupledPaced, bool subtickDownsample, uint32_t presentStride) noexcept
{
	return subtickDownsample || (decoupledPaced && presentStride == 1u);
}

// Engages True-3D Replay when MaxFps == SimHz (e.g. 165/165 or 100/100) and SimThread is CPU-bound
// below MaxFps while GPU/RenderThread still has headroom (#511/#597835).
// Keeps fast CPUs hitting SimHz == MaxFps in zero-latency 1:1 DecoupledLoop lockstep (0 Replay work,
// 0 dual-clock drift), and warms SimThread motion/anchor capture for 2 Sim frames before pinning Replay.
struct EqualCapReplayState {
	static constexpr uint32_t kEnterStreak   = 4u;  // ~40-60 ms of sustained CPU-bound Sim below cap
	static constexpr uint32_t kExitStreak    = 30u; // ~200-300 ms of Sim back at cap with CPU headroom
	static constexpr uint32_t kWarmSimFrames = 2u;  // 2 Sim frames with interp so MotionTracker has prev+curr

	uint32_t underCapStreak = 0u;
	uint32_t caughtUpStreak = 0u;
	uint32_t warmSimFrames  = 0u;
	bool     active         = false;

	void Reset() noexcept {
		underCapStreak = 0u;
		caughtUpStreak = 0u;
		warmSimFrames  = 0u;
		active         = false;
	}

	bool IsReady() const noexcept {
		return active && warmSimFrames >= kWarmSimFrames;
	}

	bool Update(bool eligible, uint32_t cap, float simDtMs, float lastGpuMs,
	            float rtFrameMs, float simWorkMs) noexcept {
		if (!eligible || cap == 0u) {
			Reset();
			return false;
		}
		// Ignore focus-loss / Alt-Tab / loading gaps (> 250 ms) and uninitialized first-frame dt (<= 0).
		if (simDtMs <= 0.0f || simDtMs > 250.0f) {
			return IsReady();
		}
		const float periodMs = 1000.0f / static_cast<float>(cap);
		const bool  gpuFast  = (lastGpuMs <= 0.0f || lastGpuMs < periodMs * 0.88f);
		const bool  rtFast   = (rtFrameMs <= 0.0f || rtFrameMs < periodMs * 0.88f);
		if (!active) {
			if (simDtMs > periodMs * 1.08f && gpuFast && rtFast) {
				if (++underCapStreak >= kEnterStreak) {
					active         = true;
					underCapStreak = 0u;
					caughtUpStreak = 0u;
					warmSimFrames  = 0u;
				}
			} else {
				underCapStreak = 0u;
			}
			return false;
		}
		if (warmSimFrames < kWarmSimFrames)
			++warmSimFrames;
		const bool simCaughtUp = (simDtMs <= periodMs * 1.03f) &&
		                         (simWorkMs <= 0.0f || simWorkMs < periodMs * 0.90f);
		if (simCaughtUp) {
			if (++caughtUpStreak >= kExitStreak) {
				Reset();
				return false;
			}
		} else {
			caughtUpStreak = 0u;
		}
		return IsReady();
	}
};

} // namespace mc::gfx
