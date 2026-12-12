// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "d3d11_presenter.h"
#include "d3d11_formats.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/debug_session.h"
#include "../core/issue_reporter.h"
#include "../core/log.h"
#include "../core/sentinel.h"
#include "../core/telemetry.h"

#include <algorithm>
#include <string.h>

namespace mc::gfx {

bool D3D11Presenter::ShouldBypassGpuPaceQuery(uint32_t cap, float fps) const
{
	// On ultra-fast GPUs (>=2000 FPS, <0.8 ms Replay GPU) in BOTH Borderless and FSE, DXGI_PRESENT_DO_NOT_WAIT +
	// 8-buffer swapchain already provides hardware backpressure; skipping per-frame End(EVENT)/GetData saves 20-50 us/frame.
	if (IsVirtualGpu() && !IsAppleMetal()) return true;
	const float rGpu = m_repGpuMs.load(std::memory_order_relaxed);
	const float effGpu = (rGpu > 0.0f) ? (std::max)(rGpu, m_lastGpuMs) : m_lastGpuMs;
	return (cap == 0u || cap >= 2000u) && effGpu > 0.0f && effGpu < 0.8f && fps >= 2000.0f;
}

uint32_t D3D11Presenter::ComputeGpuPaceDepth(uint32_t cap, float fps) const
{
	const float rGpu = m_repGpuMs.load(std::memory_order_relaxed);
	const float effGpu = (rGpu > 0.0f) ? (std::max)(rGpu, m_lastGpuMs) : m_lastGpuMs;
	uint32_t paceDepth = 1u;
	if ((cap == 0u || cap >= 2000u) && effGpu < 0.6f && (fps <= 0.0f || fps >= 2000.0f))
		paceDepth = 4u;
	else if ((cap == 0u || cap >= 1000u) && effGpu < 1.0f && (fps <= 0.0f || fps >= 1000.0f))
		paceDepth = 3u;
	else if ((cap == 0u || cap >= 120u) && effGpu < 5.5f && (IsVirtualGpu() || effGpu < 1.0f || m_localEmaRepMs >= effGpu * 0.35f))
		paceDepth = 2u;
	if (IsVirtualGpu() && paceDepth > 3u) paceDepth = 3u;
	return paceDepth;
}

void D3D11Presenter::UpdateDynamicMaxFrameLatency(uint32_t cap, float fps)
{
	if (!m_dxgiDev) return;
	const float rGpu = m_repGpuMs.load(std::memory_order_relaxed);
	const float effGpu = (rGpu > 0.0f) ? (std::max)(rGpu, m_lastGpuMs) : m_lastGpuMs;
	UINT want = 2u;
	if (IsAppleMetal()) {
		want = 2u;
	} else if (IsVirtualGpu()) {
		want = (cap == 0u || cap > 240u) ? 6u : 2u;
	} else if ((cap == 0u || cap >= 1000u) && effGpu < 0.9f && fps >= 1000.0f) {
		want = 8u;
	} else if ((cap == 0u || cap > 240u) && effGpu < 1.0f) {
		want = 3u;
	}
	if (want != m_curMaxLatency) {
		if (SUCCEEDED(m_dxgiDev->SetMaximumFrameLatency(want)))
			m_curMaxLatency = want;
	}
}

bool D3D11Presenter::WaitForGpuPaceSlot(uint32_t maxInFlight, bool yieldOnWork)
{
	if (maxInFlight < 1u) maxInFlight = 1u;
	if (maxInFlight > static_cast<uint32_t>(kGpuPaceSlots)) maxInFlight = static_cast<uint32_t>(kGpuPaceSlots);
	if (!m_ctx || m_gpuPaceIssuedSeq <= m_gpuPaceCompletedSeq)
		return true;
	if ((m_gpuPaceIssuedSeq - m_gpuPaceCompletedSeq) < static_cast<uint64_t>(maxInFlight))
		return true;

	const uint64_t waitSeq = m_gpuPaceIssuedSeq - static_cast<uint64_t>(maxInFlight);
	const uint32_t idx = static_cast<uint32_t>(waitSeq % static_cast<uint64_t>(kGpuPaceSlots));
	ID3D11Query *ev = m_gpuPaceEv[idx];
	if (!ev) {
		m_gpuPaceCompletedSeq = waitSeq + 1ull;
		return true;
	}

	// Fast-path: check ONCE before calling QPC (0 QPC on immediate hit!).
	BOOL done = FALSE;
	HRESULT hr = m_ctx->GetData(ev, &done, sizeof(done), D3D11_ASYNC_GETDATA_DONOTFLUSH);
	if ((hr == S_OK && done) || (hr != S_OK && hr != S_FALSE)) {
		m_gpuPaceCompletedSeq = waitSeq + 1ull;
		return true;
	}
	if (m_stop.load(std::memory_order_acquire) || (yieldOnWork && m_hasPendingWork.load(std::memory_order_acquire)))
		return false;

	LARGE_INTEGER t0{}, now{};
	QueryPerformanceCounter(&t0);
	// 35 ms safety cap: must exceed single-frame GPU time on 1080p iGPUs (e.g. Vega 8 / UHD at 8-12 ms)
	// so WaitForGpuPaceSlot never expires early and floods the driver queue into WSD/Present stalls!
	const int64_t safetyLimit = (m_qpcFreq * 35LL) / 1000LL;
	auto recordSpinWait = [&](bool haveNow) {
		if (!haveNow) QueryPerformanceCounter(&now);
		if (now.QuadPart > t0.QuadPart)
			m_localWaitQpcSum += (now.QuadPart - t0.QuadPart);
	};
	const bool gpuBound     = (m_lastGpuMs >= 0.9f || m_lastGpuMs <= 0.0f);
	const int64_t parkAfter = (std::max)(1LL, m_qpcFreq / 10000LL); // 100 us
	bool parkedOnce         = false;
	uint32_t staleWakeTries = 0u;
	uint32_t spins          = 0u;
	for (;;) {
		YieldProcessor();
		done = FALSE;
		hr = m_ctx->GetData(ev, &done, sizeof(done), D3D11_ASYNC_GETDATA_DONOTFLUSH);
		if (hr == S_OK) {
			if (done) {
				recordSpinWait(false);
				m_gpuPaceCompletedSeq = waitSeq + 1ull;
				return true;
			}
		} else if (hr != S_FALSE) {
			recordSpinWait(false);
			m_gpuPaceCompletedSeq = waitSeq + 1ull;
			return true;
		}
		if (m_stop.load(std::memory_order_acquire) || (yieldOnWork && m_hasPendingWork.load(std::memory_order_acquire))) {
			recordSpinWait(false);
			return false; // Yield immediately to fresh SimFrame or ReadbackSurfaceToCpu (zero syscall)!
		}
		++spins;
		if (gpuBound && spins >= 64u && (spins & 31u) == 0u && (parkedOnce || m_localEmaRepMs < 1.2f))
			SwitchToThread();
		if ((spins & 63u) == 0u) {
			QueryPerformanceCounter(&now);
			const int64_t elapsed = now.QuadPart - t0.QuadPart;
			if (elapsed >= safetyLimit) {
				recordSpinWait(true);
				// Do NOT fake-advance m_gpuPaceCompletedSeq or submit another Replay onto a saturated GPU;
				// yield back to the render loop so pending Sim frames / GPU drain cleanly.
				return false;
			}
			if (gpuBound && !parkedOnce && m_localEmaRepMs >= 1.2f && elapsed >= parkAfter && m_evWake) {
				if (WaitForSingleObject(m_evWake, 1) == WAIT_OBJECT_0) {
					if (m_stop.load(std::memory_order_acquire) || (yieldOnWork && m_hasPendingWork.load(std::memory_order_acquire))) {
						recordSpinWait(false);
						return false;
					}
					if (++staleWakeTries >= 2u)
						parkedOnce = true;
				} else {
					parkedOnce = true;
				}
			}
		}
	}
}

bool D3D11Presenter::ExecuteDecoupledReplay(bool sleepIfIdle)
{
	if (m_replaySlot < 0 || !m_replayColorSrv || !m_replayMainRtv)
		return false;

	if (m_hasDeferredReplayBb) {
		PresentBackbuffer(nullptr, true);
		return !m_hasDeferredReplayBb;
	}

	const uint32_t cap = GetMaxFps();
	if (cap > 0u && !WaitForPresentSlot(cap, true))
		return false;
	// Adaptive GPU pipeline depth: 1-in-flight when GPU-bound (cuts queue lag 50% at 1440p/AO), 3-4 on >=1000-2000 FPS GPUs.
	if (sleepIfIdle) {
		const float fps = m_measuredRenderFps.load(std::memory_order_relaxed);
		if (!ShouldBypassGpuPaceQuery(cap, fps) && !WaitForGpuPaceSlot(ComputeGpuPaceDepth(cap, fps), true))
			return false;
	}
	if (m_latencyEvent) {
		HANDLE hs[2] = { m_evWake, m_latencyEvent };
		const DWORD wr = WaitForMultipleObjects(2, hs, FALSE, 8);
		if (wr == WAIT_OBJECT_0 || wr == WAIT_TIMEOUT)
			return false;
	}
	LARGE_INTEGER now{};
	QueryPerformanceCounter(&now);
	const float repEmaMs = m_localEmaRepMs;
	const int64_t repLeadQpc = (repEmaMs > 0.02f)
		? static_cast<int64_t>(static_cast<double>((std::min)(repEmaMs, 4.0f)) * static_cast<double>(m_qpcFreq) / 1000.0) : 0LL;

	int64_t repEvalQpc = now.QuadPart + repLeadQpc;
	if (m_lastEvalQpc > 0 && repEvalQpc < m_lastEvalQpc && (m_lastEvalQpc - repEvalQpc) < (m_qpcFreq / 20LL))
		repEvalQpc = m_lastEvalQpc;
	m_lastEvalQpc = repEvalQpc;

	D3DMATRIX liveView{};
	float subTickAlpha = 1.0f, projScale = 1.0f, radarDYaw = 0.0f;
	const bool hasLive = g_cfg.cameraInterp && m_liveViewFn &&
	                     m_liveViewFn(liveView, subTickAlpha, projScale, radarDYaw, repEvalQpc, m_replayFrameId);
	if (!hasLive) {
		if (sleepIfIdle) WaitForSingleObject(m_evWake, 8);
		return false;
	}
	const bool doRepDiag = ((++m_repDiagTick & 127u) == 0u);
	bool doRepTs = false;
	if (doRepDiag) {
		PollReplayGpuTimer();
		if (m_ctx && m_swapChain && m_bbRtv && !m_repTsIssued[m_repTsWriteIdx] &&
		    m_repTsDisjoint[m_repTsWriteIdx] && m_repTsStart[m_repTsWriteIdx] && m_repTsEnd[m_repTsWriteIdx]) {
			m_ctx->Begin(m_repTsDisjoint[m_repTsWriteIdx]);
			m_ctx->End(m_repTsStart[m_repTsWriteIdx]);
			doRepTs = true;
		}
	}
	const bool tryDirectBb = m_replayMatchSwap && m_bbRtv && m_bbTex;
	if (tryDirectBb && IsVirtualGpu() && m_ctx1)
		m_ctx1->DiscardView(m_bbRtv);
	const bool onBb = m_exec.Execute(m_cmdBufs[m_replaySlot], true, &liveView,
	                                 m_replayMainRtv, tryDirectBb ? m_bbRtv : nullptr,
	                                 tryDirectBb ? m_bbTex : nullptr, subTickAlpha, false, projScale, radarDYaw);
	LARGE_INTEGER tr1{};
	QueryPerformanceCounter(&tr1);
	const float repMs = static_cast<float>(static_cast<double>(tr1.QuadPart - now.QuadPart) * m_qpcToMs);
	m_lastRepExecMs = repMs;
	m_localEmaRepMs = (m_localEmaRepMs <= 0.0f) ? repMs : (m_localEmaRepMs * 0.9f + repMs * 0.1f);
	++m_localReplayBatch;
	if ((++m_emaFlushCounter & 63u) == 0u) {
		m_replayCount.fetch_add(m_localReplayBatch, std::memory_order_relaxed);
		m_localReplayBatch = 0u;
		m_emaRepExecMs.store(m_localEmaRepMs, std::memory_order_relaxed);
		const float avgWait = static_cast<float>(static_cast<double>(m_localWaitQpcSum) * m_qpcToMs / 64.0);
		m_avgWaitMs.store(avgWait, std::memory_order_relaxed);
		m_localWaitQpcSum = 0LL;
		if (m_localWsdBatch > 0u) {
			m_wsdCount.fetch_add(m_localWsdBatch, std::memory_order_relaxed);
			m_localWsdBatch = 0u;
		}
	}
	HANDLE savedLat = m_latencyEvent;
	m_latencyEvent = nullptr;
	PresentBackbuffer(onBb ? nullptr : m_replayColorSrv, true, doRepTs);
	m_latencyEvent = savedLat;
	return true;
}

HRESULT D3D11Presenter::PresentSwapChain(UINT flags, bool fromReplay, bool recordPace, float &outPresMs, int64_t &outEndQpc)
{
	outPresMs = 0.0f;
	outEndQpc = 0;
	if (!m_swapChain)
		return E_FAIL;

	const bool bypassPace = fromReplay &&
	                        ShouldBypassGpuPaceQuery(GetMaxFps(), m_measuredRenderFps.load(std::memory_order_relaxed));
	bool paceRecorded = false;
	if (recordPace && !bypassPace && m_ctx) {
		const uint32_t paceSlot = static_cast<uint32_t>(m_gpuPaceIssuedSeq % static_cast<uint64_t>(kGpuPaceSlots));
		if (m_gpuPaceEv[paceSlot]) {
			// End(EVENT) right before Present() so Present() flushes the fence with zero extra Flush() calls.
			m_ctx->End(m_gpuPaceEv[paceSlot]);
			++m_gpuPaceIssuedSeq;
			paceRecorded = true;
		}
	}

	// On virtual WDDM GPUs (Parallels/VMware), DO_NOT_WAIT drops 85%+ of replay frames as WAS_STILL_DRAWING
	// and spin-storms RenderThread (starving GTA Sim); let Present wait cleanly on the swapchain instead.
	const bool tryDoNotWait = fromReplay && m_doNotWaitSupported && !IsVirtualGpu();
	LARGE_INTEGER tp0{}, tp1{};
	QueryPerformanceCounter(&tp0);
	m_inPresent.store(true, std::memory_order_release);
	HRESULT hr = m_swapChain->Present(0, tryDoNotWait ? (flags | DXGI_PRESENT_DO_NOT_WAIT) : flags);
	if (hr == DXGI_ERROR_INVALID_CALL) {
		if (tryDoNotWait && !m_isExclusiveFs && (flags & DXGI_PRESENT_ALLOW_TEARING) == 0u) {
			m_doNotWaitSupported = false;
			LogInfo("D3D11Presenter: DXGI_PRESENT_DO_NOT_WAIT unsupported with flags=0x%X -> standard Present", flags);
			hr = m_swapChain->Present(0, flags);
		} else {
			if (m_isExclusiveFs) m_fseSyncDue = true;
			if (flags & DXGI_PRESENT_ALLOW_TEARING) m_noTearFrames.store(3, std::memory_order_release);
			Diag().dxgiErr.fetch_add(1u, std::memory_order_relaxed);
			static uint32_t s_presWarn = 0u;
			if (s_presWarn < 8u) {
				++s_presWarn;
				LogWarn("D3D11Presenter: Present(flags=0x%X, dnw=%d) INVALID_CALL -> fallback Present(0,0)",
				        flags, tryDoNotWait ? 1 : 0);
			}
			hr = m_swapChain->Present(0, 0);
		}
	}
	if (hr == DXGI_STATUS_OCCLUDED && m_isExclusiveFs)
		m_fseSyncDue = true;
	if (tryDoNotWait && hr == DXGI_ERROR_WAS_STILL_DRAWING) {
		++m_localWsdBatch;
		if (IsDebugSessionActive())
			DebugSessionRecordRenderFrame(fromReplay, 0.0f, 0.0f, -1.0f, 0.0f, true, m_lastCmdBytes);
		// Drop immediately without 50 us kernel syscall spin-storm or redundant Flush(); next Replay samples fresh RawInput.
		SwitchToThread();
	}
	m_inPresent.store(false, std::memory_order_release);
	QueryPerformanceCounter(&tp1);
	outEndQpc = tp1.QuadPart;
	outPresMs = static_cast<float>(static_cast<double>(tp1.QuadPart - tp0.QuadPart) * m_qpcToMs);
	return hr;
}

void D3D11Presenter::PollGpuTimer()
{
	const uint32_t r = (m_tsWriteIdx + 1u) % kGpuQuerySlots;
	if (!m_tsIssued[r] || !m_tsDisjoint[r] || !m_tsStart[r] || !m_tsEnd[r]) return;
	D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disj{};
	if (m_ctx->GetData(m_tsDisjoint[r], &disj, sizeof(disj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
		return;
	uint64_t t0 = 0, t1 = 0;
	if (m_ctx->GetData(m_tsStart[r], &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
	    m_ctx->GetData(m_tsEnd[r],   &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
		if (!disj.Disjoint && disj.Frequency > 0 && t1 >= t0) {
			const float ms = static_cast<float>(static_cast<double>(t1 - t0) * 1000.0 /
			                                    static_cast<double>(disj.Frequency));
			m_lastGpuMs = (m_lastGpuMs <= 0.0f) ? ms : (m_lastGpuMs * 0.85f + ms * 0.15f);
			m_exec.UpdateAdaptiveAniso(m_lastGpuMs);
		}
		m_tsIssued[r] = false;
	}
}

void D3D11Presenter::PollReplayGpuTimer()
{
	const uint32_t r = m_repTsWriteIdx ^ 1u;
	if (!m_repTsIssued[r] || !m_repTsDisjoint[r] || !m_repTsStart[r] || !m_repTsEnd[r])
		return;
	D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disj{};
	if (m_ctx->GetData(m_repTsDisjoint[r], &disj, sizeof(disj), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
		return;
	uint64_t t0 = 0, t1 = 0;
	if (m_ctx->GetData(m_repTsStart[r], &t0, sizeof(t0), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
	    m_ctx->GetData(m_repTsEnd[r],   &t1, sizeof(t1), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
		if (!disj.Disjoint && disj.Frequency > 0 && t1 >= t0) {
			const float ms = static_cast<float>(static_cast<double>(t1 - t0) * 1000.0 /
			                                    static_cast<double>(disj.Frequency));
			const float prev = m_repGpuMs.load(std::memory_order_relaxed);
			m_repGpuMs.store((prev <= 0.0f) ? ms : (prev * 0.85f + ms * 0.15f),
			                 std::memory_order_relaxed);
		}
		m_repTsIssued[r] = false;
	}
}

void D3D11Presenter::GetReplayDiagStats(ReplayDiagStats &out)
{
	out = ReplayDiagStats{};
	m_exec.GetLastReplayExecDiag(out);
	out.repGpuMs  = m_repGpuMs.load(std::memory_order_relaxed);
	out.avgWaitMs = m_avgWaitMs.load(std::memory_order_relaxed);
	out.wsdCount  = m_wsdCount.exchange(0u, std::memory_order_relaxed);
}

void D3D11Presenter::UpdateRenderFps(float frameExecMs, float presMs, int64_t nowQpc, bool fromReplay)
{
	if (nowQpc <= 0) {
		LARGE_INTEGER li{};
		QueryPerformanceCounter(&li);
		nowQpc = li.QuadPart;
	}
	const bool windowElapsed = (m_fpsWindowQpc > 0) && ((nowQpc - m_fpsWindowQpc) >= (m_qpcFreq / 2LL));
	if (m_lastPresentQpc > 0) {
		const float dtMs = static_cast<float>(static_cast<double>(nowQpc - m_lastPresentQpc) * m_qpcToMs);
		if (dtMs > 0.01f && dtMs < 500.0f) {
			m_frameDtMs[m_frameDtHead] = dtMs;
			m_frameDtHead = (m_frameDtHead + 1u) % kFpsRingSize;
			if (m_frameDtCount < kFpsRingSize) ++m_frameDtCount;
			if (m_cachedFocused) {
				const uint32_t t = static_cast<uint32_t>(dtMs * 10.0f);
				uint32_t prev = m_maxDtTenthMs.load(std::memory_order_relaxed);
				while (t > prev && !m_maxDtTenthMs.compare_exchange_weak(prev, t, std::memory_order_relaxed)) {}
			}
		}
		if (IsDebugSessionActive())
			DebugSessionRecordRenderFrame(fromReplay, dtMs, frameExecMs, presMs, fromReplay ? m_repGpuMs.load(std::memory_order_relaxed) : m_lastGpuMs, false, m_lastCmdBytes);
		if (!fromReplay || dtMs >= 4.0f || windowElapsed) {
			const auto &dg = Diag();
			const uint32_t curRb   = dg.readbackCnt.load(std::memory_order_relaxed);
			const uint32_t curFull = dg.dynFullUploads.load(std::memory_order_relaxed);
			const uint32_t curNoow = dg.dynNoOverwrite.load(std::memory_order_relaxed);
			const uint32_t curFnt  = dg.fontReal.load(std::memory_order_relaxed);
			const float simMs = TelemetryGetSimMs();
			HitchFrameSample hs{};
			hs.frameId  = m_lastFrameId;
			hs.dtMs     = dtMs;
			hs.execMs   = frameExecMs;
			hs.presMs   = presMs;
			hs.simMs    = simMs;
			hs.cmdBytes = m_lastCmdBytes;
			hs.dRb      = curRb   - m_prevHitchRb;
			hs.dFull    = curFull - m_prevHitchFull;
			hs.dNoow    = curNoow - m_prevHitchNoow;
			hs.dFnt     = curFnt  - m_prevHitchFnt;
			m_prevHitchRb   = curRb;
			m_prevHitchFull = curFull;
			m_prevHitchNoow = curNoow;
			m_prevHitchFnt  = curFnt;
			if (m_cachedFocused && dtMs >= 12.0f && dtMs < 500.0f) {
				const uint64_t nowMs = GetTickCount64();
				if (nowMs - m_lastRtSpikeLogMs >= 250ull) {
					m_lastRtSpikeLogMs = nowMs;
					LogInfo("RT_SPIKE: dt=%.1fms exec=%.1fms pres=%.1fms sim=%.1fms dRB=%u dFull=%u cmd=%uKB",
					        dtMs, frameExecMs, presMs, simMs, hs.dRb, hs.dFull, hs.cmdBytes / 1024u);
				}
			}
			IssueReportRecordFrameTiming(hs, m_cachedFocused);
		}
	}
	m_lastPresentQpc = nowQpc;
	++m_fpsFrames;
	if (m_fpsWindowQpc == 0) {
		m_fpsWindowQpc = nowQpc;
		return;
	}
	if (windowElapsed) {
		const int64_t elapsed = nowQpc - m_fpsWindowQpc;
		const float fps = static_cast<float>(static_cast<double>(m_fpsFrames) * static_cast<double>(m_qpcFreq) /
		                                     static_cast<double>(elapsed));
		m_measuredRenderFps.store(fps, std::memory_order_relaxed);
		if (m_localPresentBatch > 0u) {
			m_presentCount.fetch_add(m_localPresentBatch, std::memory_order_relaxed);
			m_localPresentBatch = 0u;
		}
		if (m_localReplayBatch > 0u) {
			m_replayCount.fetch_add(m_localReplayBatch, std::memory_order_relaxed);
			m_localReplayBatch = 0u;
		}
		if (m_localWsdBatch > 0u) {
			m_wsdCount.fetch_add(m_localWsdBatch, std::memory_order_relaxed);
			m_localWsdBatch = 0u;
		}
		m_emaPresentMs.store(m_localEmaPresMs, std::memory_order_relaxed);
		m_emaRepExecMs.store(m_localEmaRepMs, std::memory_order_relaxed);
		if (m_frameDtCount >= 16u) {
			float sorted[kFpsRingSize];
			memcpy(sorted, m_frameDtMs, m_frameDtCount * sizeof(float));
			std::sort(sorted, sorted + m_frameDtCount);
			const uint32_t idx1  = (std::min)(m_frameDtCount - 1u, (m_frameDtCount * 99u) / 100u);
			const uint32_t idx01 = (std::min)(m_frameDtCount - 1u, (m_frameDtCount * 999u) / 1000u);
			m_fps1PctLow  = (sorted[idx1]  > 0.01f) ? (1000.0f / sorted[idx1])  : fps;
			m_fps01PctLow = (sorted[idx01] > 0.01f) ? (1000.0f / sorted[idx01]) : fps;
		} else {
			m_fps1PctLow  = fps;
			m_fps01PctLow = fps;
		}
		TelemetrySetRenderMetrics(fps, m_fps1PctLow, m_fps01PctLow, frameExecMs, m_lastGpuMs);
		UpdateDynamicMaxFrameLatency(GetMaxFps(), fps);
		m_fpsWindowQpc = nowQpc;
		m_fpsFrames    = 0;
	}
}

bool D3D11Presenter::WaitForPresentSlot(uint32_t cap, bool yieldOnWake)
{
	if (cap == 0u)
		return true;
	if (cap != m_lastCapFps) {
		m_lastCapFps     = cap;
		m_nextPresentQpc = 0;
	}
	const int64_t minPeriod  = m_qpcFreq / static_cast<int64_t>(cap);
	const int64_t spinMargin = m_qpcFreq / 2000LL; // 0.5 ms spin tail for microsecond pacing

	for (;;) {
		LARGE_INTEGER now{};
		QueryPerformanceCounter(&now);
		if (m_nextPresentQpc == 0)
			m_nextPresentQpc = now.QuadPart;
		const int64_t rem = m_nextPresentQpc - now.QuadPart;
		if (rem <= 0) {
			m_nextPresentQpc += minPeriod;
			if (now.QuadPart - m_nextPresentQpc > minPeriod)
				m_nextPresentQpc = now.QuadPart + minPeriod;
			return true;
		}
		if (rem > spinMargin && m_paceTimer) {
			const int64_t wait100ns = ((rem - spinMargin) * 10000000LL) / m_qpcFreq;
			if (wait100ns > 1000LL) {
				LARGE_INTEGER due{};
				due.QuadPart = -wait100ns;
				SetWaitableTimer(m_paceTimer, &due, 0, nullptr, nullptr, FALSE);
				if (yieldOnWake) {
					HANDLE hs[2] = { m_evWake, m_paceTimer };
					if (WaitForMultipleObjects(2, hs, FALSE, 20) == WAIT_OBJECT_0)
						return false; // New Sim frame arrived -> yield Replay slot immediately.
				} else {
					WaitForSingleObject(m_paceTimer, 20);
				}
				continue;
			}
		} else if (rem > spinMargin) {
			const int64_t remMs = (rem * 1000LL) / m_qpcFreq;
			if (remMs >= 2LL) {
				if (yieldOnWake) {
					if (WaitForSingleObject(m_evWake, static_cast<DWORD>(remMs - 1LL)) == WAIT_OBJECT_0)
						return false;
				} else {
					Sleep(static_cast<DWORD>(remMs - 1LL));
				}
				continue;
			}
		}
		if (yieldOnWake && (m_hasPendingWork.load(std::memory_order_acquire) || m_stop.load(std::memory_order_acquire)))
			return false;
		YieldProcessor();
	}
}

bool D3D11Presenter::EnqueueStaticTexUpload(D11Surface9 *owner, ID3D11Texture2D *tex, uint32_t subres,
                                            uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                            const void *data, uint32_t rowPitch, uint32_t bytes, bool isBC)
{
	constexpr size_t kMaxStaticUpQueueBytes = 48u * 1024u * 1024u;
	if (!m_thread || !owner || !tex || !data || bytes == 0 || bytes > 16u * 1024u * 1024u)
		return false;
	if (m_staticUpBytes.load(std::memory_order_relaxed) + bytes > kMaxStaticUpQueueBytes)
		return false;
	const auto *srcBytes = static_cast<const uint8_t *>(data);
	const auto &cb = owner->CpuBuf();
	uint8_t *bufPtr = nullptr;
	bool ownsData = true;
	if (!cb.empty() && srcBytes >= cb.data() && srcBytes + bytes <= cb.data() + cb.size()) {
		// Zero-copy handoff: RenderThread reads directly from owner->m_cpuBuf (guarded by m_inflightUploads).
		bufPtr   = const_cast<uint8_t *>(srcBytes);
		ownsData = false;
		owner->AddInflightUpload();
	} else {
		bufPtr = new (std::nothrow) uint8_t[bytes];
		if (!bufPtr)
			return false;
		memcpy(bufPtr, data, bytes);
	}
	owner->AddRefPrivate();
	StaticTexUpload op{ owner, tex, bufPtr, subres, x, y, w, h, rowPitch, bytes, isBC, ownsData };
	AcquireSRWLockExclusive(&m_staticUpLock);
	m_staticUpQ.push_back(op);
	m_staticUpBytes.fetch_add(bytes, std::memory_order_relaxed);
	m_hasStaticUploads.store(true, std::memory_order_release);
	ReleaseSRWLockExclusive(&m_staticUpLock);
	SetEvent(m_evWake);
	return true;
}

bool D3D11Presenter::EnqueueStaticTexUploadConverted(D11Surface9 *owner, ID3D11Texture2D *tex, uint32_t subres,
                                                     D3DFORMAT srcFmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                                     const uint8_t *src, int srcPitch)
{
	constexpr size_t kMaxStaticUpQueueBytes = 48u * 1024u * 1024u;
	const uint32_t rowPitch = w * 4u;
	const uint32_t bytes    = rowPitch * h;
	if (!m_thread || !owner || !tex || !src || bytes == 0 || bytes > 16u * 1024u * 1024u)
		return false;
	if (m_staticUpBytes.load(std::memory_order_relaxed) + bytes > kMaxStaticUpQueueBytes)
		return false;
	auto *copy = new (std::nothrow) uint8_t[bytes];
	if (!copy)
		return false;
	ConvertToBgra8(srcFmt, src, srcPitch, copy, static_cast<int>(rowPitch), w, h);
	owner->AddRefPrivate();
	StaticTexUpload op{ owner, tex, copy, subres, x, y, w, h, rowPitch, bytes, false, true };
	AcquireSRWLockExclusive(&m_staticUpLock);
	m_staticUpQ.push_back(op);
	m_staticUpBytes.fetch_add(bytes, std::memory_order_relaxed);
	m_hasStaticUploads.store(true, std::memory_order_release);
	ReleaseSRWLockExclusive(&m_staticUpLock);
	SetEvent(m_evWake);
	return true;
}

void D3D11Presenter::DrainStaticTexUploads(int64_t budgetQpc, bool interleaveReplay)
{
	if (!m_hasStaticUploads.load(std::memory_order_acquire))
		return;
	LARGE_INTEGER t0{}, now{};
	if (budgetQpc > 0)
		QueryPerformanceCounter(&t0);

	for (;;) {
		StaticTexUpload op{};
		AcquireSRWLockExclusive(&m_staticUpLock);
		if (m_staticUpQ.empty()) {
			m_hasStaticUploads.store(false, std::memory_order_release);
			ReleaseSRWLockExclusive(&m_staticUpLock);
			return;
		}
		op = m_staticUpQ.front();
		m_staticUpQ.pop_front();
		if (m_staticUpQ.empty())
			m_hasStaticUploads.store(false, std::memory_order_release);
		ReleaseSRWLockExclusive(&m_staticUpLock);

		if (m_ctx && op.tex && op.data && op.w && op.h) {
			if (op.isBC) {
				m_ctx->UpdateSubresource(op.tex, op.subres, nullptr, op.data, op.rowPitch, 0);
			} else {
				D3D11_BOX box{ op.x, op.y, 0, op.x + op.w, op.y + op.h, 1 };
				m_ctx->UpdateSubresource(op.tex, op.subres, &box, op.data, op.rowPitch, 0);
			}
		}
		if (op.ownsData) delete[] op.data;
		else if (op.owner) op.owner->ReleaseInflightUpload();
		m_staticUpBytes.fetch_sub(op.bytes, std::memory_order_relaxed);
		if (op.owner) op.owner->ReleasePrivate();

		if (budgetQpc > 0) {
			if (m_stop.load(std::memory_order_acquire) || m_hasPendingWork.load(std::memory_order_acquire))
				return;
			QueryPerformanceCounter(&now);
			if (now.QuadPart - t0.QuadPart >= budgetQpc)
				return;
		} else if (interleaveReplay && m_replaySlot >= 0 && m_cachedFocused && g_cfg.decoupledTick &&
		           SentinelLevel() >= DegradeLevel::kL4UniversalUltra &&
		           !m_deviceRemoved.load(std::memory_order_acquire) && m_lastPresentQpc > 0) {
			// Even during full pre-frame drain of a large texture burst, keep presenting live Replay frames
			// every ~3 ms so the display never sees a 12-19 ms upload hitch.
			QueryPerformanceCounter(&now);
			if (now.QuadPart - m_lastPresentQpc >= (m_qpcFreq * 3LL) / 1000LL)
				ExecuteDecoupledReplay(false);
		}
	}
}

void D3D11Presenter::DiscardStaticTexUploads()
{
	std::deque<StaticTexUpload> local;
	AcquireSRWLockExclusive(&m_staticUpLock);
	local.swap(m_staticUpQ);
	m_hasStaticUploads.store(false, std::memory_order_release);
	m_staticUpBytes.store(0, std::memory_order_relaxed);
	ReleaseSRWLockExclusive(&m_staticUpLock);
	for (auto &op : local) {
		if (op.ownsData) delete[] op.data;
		else if (op.owner) op.owner->ReleaseInflightUpload();
		if (op.owner) op.owner->ReleasePrivate();
	}
}

void D3D11Presenter::SyncExclusiveFullscreen(bool forceCheck)
{
	if (!m_swapChain || !m_dev || !m_hwnd)
		return;
	const bool want = g_cfg.exclusiveFullscreen && !g_cfg.borderless && m_cachedFocused && !IsIconic(m_hwnd);
	const uint64_t nowMs = GetTickCount64();
	if (!forceCheck && !m_fseSyncDue && want == m_isExclusiveFs) {
		if (!m_isExclusiveFs)
			return;
		if (nowMs - m_fseLastCheckMs < 200ull)
			return;
	}
	m_fseLastCheckMs = nowMs;
	m_fseSyncDue     = false;

	BOOL curFs = FALSE;
	if (SUCCEEDED(m_swapChain->GetFullscreenState(&curFs, nullptr)))
		m_isExclusiveFs = (curFs != FALSE);

	if (want == m_isExclusiveFs)
		return;
	if (want && nowMs < m_fseRetryAfterMs)
		return;

	ReleaseBackbuffer();
	m_replayMatchSwap     = false;
	m_hasDeferredReplayBb = false;
	m_gpuPaceCompletedSeq = m_gpuPaceIssuedSeq;

	if (want) {
		m_swapChainFlags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
		m_swapChain->ResizeBuffers(SwapBufferCount(), m_swapW, m_swapH, DXGI_FORMAT_B8G8R8A8_UNORM, m_swapChainFlags);
		DXGI_MODE_DESC md{};
		md.Width  = m_swapW;
		md.Height = m_swapH;
		md.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		m_swapChain->ResizeTarget(&md);
		const HRESULT hrFs = m_swapChain->SetFullscreenState(TRUE, nullptr);
		if (SUCCEEDED(hrFs)) {
			const HRESULT hrRb = m_swapChain->ResizeBuffers(SwapBufferCount(), m_swapW, m_swapH,
			                                                DXGI_FORMAT_B8G8R8A8_UNORM, m_swapChainFlags);
			m_isExclusiveFs = true;
			m_noTearFrames.store(0, std::memory_order_release);
			LogInfo("D3D11Presenter: True Exclusive Fullscreen ACTIVE (%ux%u, rb=0x%08X)",
			        m_swapW, m_swapH, static_cast<unsigned>(hrRb));
		} else {
			m_isExclusiveFs   = false;
			m_fseRetryAfterMs = nowMs + 1500ull;
			LogWarn("D3D11Presenter: SetFullscreenState(TRUE) failed (hr=0x%08X) -> staying Borderless",
			        static_cast<unsigned>(hrFs));
		}
	} else {
		m_swapChain->SetFullscreenState(FALSE, nullptr);
		m_swapChainFlags &= ~DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
		m_swapChain->ResizeBuffers(SwapBufferCount(), m_swapW, m_swapH,
		                           DXGI_FORMAT_B8G8R8A8_UNORM, m_swapChainFlags);
		RefreshDisplayHz();
		m_isExclusiveFs   = false;
		m_noTearFrames.store(3, std::memory_order_release);
		m_fseRetryAfterMs = nowMs + 500ull;
		LogInfo("D3D11Presenter: exited True Exclusive Fullscreen -> Borderless Flip");
	}

	if (SUCCEEDED(m_swapChain->GetBuffer(0, IID_PPV_ARGS(&m_bbTex))) && m_bbTex)
		m_dev->CreateRenderTargetView(m_bbTex, nullptr, &m_bbRtv);
}

void D3D11Presenter::RefreshDisplayHz()
{
	uint32_t hz = 60u;
	MONITORINFOEXA mi{};
	mi.cbSize = sizeof(mi);
	HMONITOR hm = m_hwnd ? MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTOPRIMARY) : nullptr;
	if (hm && GetMonitorInfoA(hm, &mi)) {
		DEVMODEA dm{};
		dm.dmSize = sizeof(dm);
		if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30u && dm.dmDisplayFrequency <= 1000u)
			hz = dm.dmDisplayFrequency;
	}
	m_displayRefreshHz = hz;
}

} // namespace mc::gfx
