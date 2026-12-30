// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Swap chain, fullscreen and gamma part of D3D11Presenter, moved out of d3d11_presenter_pace.cpp.
// The code is unchanged; only the file it lives in changed.
#include "d3d11_presenter.h"
#include "d3d11_formats.h"
#include "swapchain_transition.h"
#include "../core/amazing_camera_extent.h"
#include "../core/config.h"
#include "../core/delay_load_guard.h"
#include "../core/debug_diag.h"
#include "../core/debug_session.h"
#include "../core/debug_session_cam_deep.h"
#include "../core/frame_spikes.h"
#include "../core/issue_reporter.h"
#include "../core/full_log.h"
#include "../core/log.h"
#include "../core/local_live_pose_iface.h"
#include "../core/sentinel.h"
#include "../core/telemetry.h"
#include "../input/raw_input_thread.h"

#include <algorithm>
#include <string.h>

namespace mc::gfx {

void D3D11Presenter::FinishSwapResize(HRESULT hr, UINT width, UINT height)
{
	// Resize runs on RenderThread or while it is parked. The loss must be visible before it tries GetBuffer.
	if (SUCCEEDED(hr)) {
		m_swapW = width;
		m_swapH = height;
		ArmNoTearWindow();
		RecordLifecycle(LifecycleEvent::Resize, width, height);
		return;
	}
	if (IsTextureDeviceLoss(hr)) {
		NoteSwapChainLoss("ResizeBuffers", hr);
		return;
	}
	Diag().dxgiErr.fetch_add(1u, std::memory_order_relaxed);
	LogWarn("D3D11Presenter: ResizeBuffers(%ux%u) failed (hr=0x%08X)",
	        width, height, static_cast<unsigned>(hr));
}

void D3D11Presenter::ResizeSwapChain(UINT width, UINT height, bool force)
{
	if (IsDeviceRemoved() || m_inMainSwapOp.load(std::memory_order_acquire)) return;
	const UINT w = (std::max)(width, 64u), h = (std::max)(height, 64u);
	if (!force && m_isExclusiveFs.load(std::memory_order_acquire)) {
		const UINT gw = m_gameW.load(std::memory_order_relaxed), gh = m_gameH.load(std::memory_order_relaxed);
		if (gw >= 64u && gh >= 64u && (w != gw || h != gh)) return;
	}
	// WM_SIZE can arrive again before the next Present services a pending recreation.
	auto deferResize = [&]() {
		if (!m_needSwapRecreate.load(std::memory_order_acquire)) return false;
		m_recreateW = w;
		m_recreateH = h;
		return true;
	};
	if (deferResize() || !m_swapChain || !NeedsSwapResize(force, w, h, m_swapW, m_swapH)) return;
	IssueReportNotifyDeviceReset();
	if (GetCurrentThreadId() == m_hwndThreadId && PauseForMainThreadSwapOp()) {
		if (!IsDeviceRemoved() && !m_needSwapRecreate.load(std::memory_order_acquire)) {
			const HRESULT hr = m_swapChain->ResizeBuffers(SwapBufferCount(), w, h, DXGI_FORMAT_B8G8R8A8_UNORM, m_swapChainFlags);
			DebugSessionRecordResetEvent(w, h, !m_isExclusiveFs.load(std::memory_order_relaxed), m_isExclusiveFs.load(std::memory_order_relaxed), static_cast<uint32_t>(hr), "ResizeMain");
			FinishSwapResize(hr, w, h);
		}
		ResumeFromMainThreadSwapOp();
		deferResize();
		return;
	}
	struct ResizeCtx { D3D11Presenter *self; UINT w, h; bool force; };
	ResizeCtx rc{ this, w, h, force };
	RunSyncOnRenderThread([](void *u, ID3D11Device *, ID3D11DeviceContext *) {
		auto *c = static_cast<ResizeCtx *>(u); auto *s = c->self;
		if (!s->m_swapChain || s->IsDeviceRemoved() || s->m_needSwapRecreate.load(std::memory_order_acquire) ||
		    (!c->force && c->w == s->m_swapW && c->h == s->m_swapH)) return;
		s->ReleaseBackbuffer();
		const HRESULT hr = s->m_swapChain->ResizeBuffers(s->SwapBufferCount(), c->w, c->h, DXGI_FORMAT_B8G8R8A8_UNORM, s->m_swapChainFlags);
		DebugSessionRecordResetEvent(c->w, c->h, !s->m_isExclusiveFs.load(std::memory_order_relaxed), s->m_isExclusiveFs.load(std::memory_order_relaxed), static_cast<uint32_t>(hr), "ResizeSync");
		s->FinishSwapResize(hr, c->w, c->h);
		s->AcquireBackbuffer();
	}, &rc);
	deferResize();
}

bool D3D11Presenter::RecreateSwapChainMain()
{
	if (!m_dev || !m_hwnd || IsDeviceRemoved() || !PauseForMainThreadSwapOp()) return false;
	if (IsDeviceRemoved()) {
		ResumeFromMainThreadSwapOp();
		return false;
	}
	// Keep Present blocked until the render thread has actually parked.
	m_needSwapRecreate.store(false, std::memory_order_release);
	RestoreHwFseGamma();
	if (m_swapChain) {
		BOOL fs = FALSE;
		if (SUCCEEDED(m_swapChain->GetFullscreenState(&fs, nullptr)) && fs) m_swapChain->SetFullscreenState(FALSE, nullptr);
		m_swapChain->Release(); m_swapChain = nullptr;
	}
	m_isExclusiveFs.store(false, std::memory_order_release);
	IDXGIFactory1 *newFac = nullptr;
	if (EnsureDelayLoadDll(L"dxgi.dll") && SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&newFac))) && newFac) { if (m_factory) m_factory->Release(); m_factory = newFac; }
	const UINT rw = m_recreateW ? m_recreateW : (std::max)(m_swapW, 64u);
	const UINT rh = m_recreateH ? m_recreateH : (std::max)(m_swapH, 64u);
	HRESULT scHr = S_OK;
	const bool ok = CreateSwapChainAndBackbuffer(rw, rh, &scHr);
	const HRESULT devReason = (!ok && !m_swapDriverFaulted && m_dev) ? m_dev->GetDeviceRemovedReason() : S_OK;
	const bool devLost = !ok && (m_swapDriverFaulted || IsSwapChainDeviceLoss(scHr) || FAILED(devReason));
	if (ok) {
		m_swapW = rw;
		m_swapH = rh;
		m_recreateW = m_recreateH = 0;
	} else if (!devLost) {
		m_needSwapRecreate.store(true, std::memory_order_release);
	}
	ResumeFromMainThreadSwapOp();
	if (ok) { m_swapRecreateFailCnt = 0u; LogInfo("D3D11Presenter: swapchain recreated after display/MUX switch (%ux%u, mode=%s)", rw, rh, m_legacySwapChain ? "legacy-BitBlt" : "flip-model"); }
	else if (devLost) {
		HandleDeviceLoss("RecreateSwapChain", scHr, FAILED(devReason) ? devReason : scHr);
	} else {
		const uint64_t nowMs = GetTickCount64();
		if (nowMs - m_swapRecreateLastFailMs > 10000ull) m_swapRecreateFailCnt = 0u;
		m_swapRecreateLastFailMs = nowMs;
		if (++m_swapRecreateFailCnt >= 3u) {
			LogError("D3D11Presenter: swapchain recreate failed %u times (hr=0x%08X)", m_swapRecreateFailCnt, static_cast<unsigned>(scHr));
			HandleDeviceLoss("RecreateSwapChain", scHr, FAILED(devReason) ? devReason : scHr);
		} else {
			m_fseSyncDue.store(true, std::memory_order_release);
		}
	}
	return ok;
}

bool D3D11Presenter::FseOwnsDisplayMode() const
{
	return ExclusiveFullscreenOwnsDisplayMode(g_cfg.exclusiveFullscreen && !g_cfg.borderless, m_crossAdapterDisplay,
	                                          m_swapChainHasTearing, g_cfg.allowTearing, m_crossAdapterTearingBroken);
}

void D3D11Presenter::SyncExclusiveFullscreenMain(bool forceCheck, bool forceExit)
{
	if (!m_dev || !m_hwnd || IsDeviceRemoved() || GetCurrentThreadId() != m_hwndThreadId) return;
	if (m_inSyncWait || m_inMainSwapOp.load(std::memory_order_acquire)) { m_fseSyncDue.store(true, std::memory_order_release); return; }
	if (m_needSwapRecreate.load(std::memory_order_acquire)) {
		if (!RecreateSwapChainMain()) return;
		// Recheck the new output without overriding the cooldown for a failed FSE entry.
		m_fseSyncDue.store(true, std::memory_order_release);
	}
	if (!m_swapChain) return;
	const bool focused = m_focusState.IsEffectiveFocused(
		IsWindowVisible(m_hwnd) != FALSE, IsIconic(m_hwnd) != FALSE, GetForegroundWindow() == m_hwnd);
	if (const uint8_t vReq = m_vsyncRecoverReq.exchange(0u, std::memory_order_acq_rel);
	    vReq != 0u && focused && g_cfg.allowTearing && !m_userWindowed.load(std::memory_order_acquire) &&
	    !m_fseOverlayActive.load(std::memory_order_acquire) && !m_fseExternalDrop.load(std::memory_order_acquire)) {
		if (vReq >= 2u) {
			if (m_crossAdapterDisplay && !m_isExclusiveFs.load(std::memory_order_acquire) &&
			    g_cfg.exclusiveFullscreen && !g_cfg.borderless && !m_crossAdapterTearingBroken) {
				m_crossAdapterTearingBroken = true;
				LogWarn("D3D11Presenter: cross-adapter Borderless Flip tearing remained VSync-locked -> escalating to FSE");
			}
			if (RecreateSwapChainMain()) {
				m_paceStateResetReq.store(true, std::memory_order_release);
				forceCheck = true;
			}
		} else if (m_isExclusiveFs.load(std::memory_order_acquire)) {
			// Stage 1 in FSE: exit & re-enter exclusive fullscreen + ResizeBuffers to reclaim hardware flip tearing.
			if (PauseForMainThreadSwapOp()) {
				UINT tw = m_swapW, th = m_swapH;
				const auto ex = ExitExclusive(*m_swapChain, true, SwapBufferCount(), tw, th, m_swapChainFlags, m_swapChainFlags,
				                              [](UINT &, UINT &) {});
				if (ex.DeviceLost()) {
					NoteSwapChainLoss("VsyncExitFSE", ex.LossHr());
				} else if (ex.ModeInProgress()) {
					m_fseSyncDue.store(true, std::memory_order_release);
				} else if (ex.NeedsRecreate()) {
					m_isExclusiveFs.store(false, std::memory_order_release);
					m_needSwapRecreate.store(true, std::memory_order_release);
					m_fseSyncDue.store(true, std::memory_order_release);
				} else {
					m_isExclusiveFs.store(false, std::memory_order_release);
					forceCheck = true;
				}
				ResumeFromMainThreadSwapOp();
			}
		} else {
			// Stage 1 in Borderless Flip: re-assert exact full-monitor borderless rect + force ResizeBuffers to re-promote DWM Independent Flip.
			HMONITOR hMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
			MONITORINFO mi{ sizeof(mi) };
			WINDOWINFO wiStg1{}; wiStg1.cbSize = sizeof(wiStg1);
			if (hMon && GetMonitorInfoA(hMon, &mi) && GetWindowInfo(m_hwnd, &wiStg1) && (wiStg1.dwStyle & WS_CAPTION) == 0u) {
				const int monW = static_cast<int>((std::max)(64L, mi.rcMonitor.right - mi.rcMonitor.left));
				const int monH = static_cast<int>((std::max)(64L, mi.rcMonitor.bottom - mi.rcMonitor.top));
				RECT wr{};
				if (!GetWindowRect(m_hwnd, &wr) || wr.left != mi.rcMonitor.left || wr.top != mi.rcMonitor.top ||
				    (wr.right - wr.left) != monW || (wr.bottom - wr.top) != monH) {
					SetWindowPos(m_hwnd, HWND_NOTOPMOST, mi.rcMonitor.left, mi.rcMonitor.top, monW, monH,
					             SWP_FRAMECHANGED | SWP_NOACTIVATE);
				}
			}
			ResizeSwapChain(m_swapW, m_swapH, true);
			m_paceStateResetReq.store(true, std::memory_order_release);
			if (!g_cfg.exclusiveFullscreen || g_cfg.borderless) {
				m_fseSyncDue.store(false, std::memory_order_release);
				return;
			}
		}
	}
	if (!m_swapChain || IsDeviceRemoved()) return;
	const bool userWin      = m_userWindowed.load(std::memory_order_acquire);
	const bool cfgFse       = g_cfg.exclusiveFullscreen && !g_cfg.borderless;
	const bool cfgToggledOn = cfgFse && !m_lastCfgFse;
	m_lastCfgFse            = cfgFse;
	if (cfgToggledOn) {
		m_fseRetryAfterMs = 0ull;
		m_fseDropState.Reset();
		m_fseOverlayActive.store(false, std::memory_order_release);
		m_crossAdapterTearingBroken = false;
	}
	const bool wantRaw = !forceExit && cfgFse && focused && !userWin &&
	                     !m_fseDisabledAfterTdr.load(std::memory_order_acquire);
	const bool curFs0  = m_isExclusiveFs.load(std::memory_order_acquire);
	const bool due     = m_fseSyncDue.load(std::memory_order_acquire);
	const uint64_t nowMs = GetTickCount64();
	const bool monPollDue = (wantRaw || curFs0) && (nowMs - m_fseLastCheckMs >= 1000ull);
	if (forceCheck || due || wantRaw != m_lastFseWantRaw || monPollDue) {
		const HMONITOR hMonNow = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
		if (forceCheck || due || wantRaw != m_lastFseWantRaw || hMonNow != m_lastFseMonitor) {
			if (hMonNow != m_lastFseMonitor)
				m_crossAdapterTearingBroken = false;
			m_crossAdapterDisplay = QueryWindowDisplayCrossAdapter(
				m_hwnd, m_exec.AdapterLuid(), IsVirtualGpu(), m_exec.AdapterVramMb(),
				m_exec.AdapterHasOutputs(), &m_crossAdapterDispLuid);
			m_exec.SetHybridGpu(m_crossAdapterDisplay);
			m_lastFseMonitor = hMonNow;
		}
		m_lastFseWantRaw = wantRaw;
		if (monPollDue) m_fseLastCheckMs = nowMs;
	}
	const FseModeAction fseMode = EvaluateExclusiveFullscreenPolicy({
		wantRaw, focused, userWin, m_crossAdapterDisplay, m_swapChainHasTearing, g_cfg.allowTearing,
		m_crossAdapterTearingBroken
	});
	const bool want = (fseMode == FseModeAction::kEnterExclusiveFullscreen);
	if (fseMode == FseModeAction::kKeepBorderlessFlipTearing) {
		if (!m_fseCrossAdapterLogged) {
			const LUID rl = m_exec.AdapterLuid();
			LogInfo("D3D11Presenter: cross-adapter hybrid display (renderLUID=%08lX:%08lX dispLUID=%08lX:%08lX) -> keeping Borderless Flip + ALLOW_TEARING instead of emulated FSE",
			        static_cast<unsigned long>(rl.HighPart), static_cast<unsigned long>(rl.LowPart),
			        static_cast<unsigned long>(m_crossAdapterDispLuid.HighPart), static_cast<unsigned long>(m_crossAdapterDispLuid.LowPart));
			m_fseCrossAdapterLogged = true;
		}
		if (!curFs0) {
			m_fseSyncDue.store(false, std::memory_order_release);
			return;
		}
	} else {
		m_fseCrossAdapterLogged = false;
	}
	const bool extDrop = m_fseExternalDrop.exchange(false, std::memory_order_acq_rel);
	if (!focused || forceExit || !wantRaw) {
		m_fseDropState.Reset();
		if (ShouldClearFseCooldownOnUnfocused(cfgFse, userWin, m_fseRetryAfterMs))
			m_fseRetryAfterMs = 0ull;
		m_fseOverlayActive.store(false, std::memory_order_release);
	} else if (curFs0 && !extDrop) {
		m_fseDropState.OnStableTick(nowMs, true);
		m_fseOverlayActive.store(false, std::memory_order_release);
	}
	if (!forceCheck && !due && !extDrop && want == curFs0)
		return;
	if (!extDrop && ShouldThrottleFseEnter(want, curFs0, forceCheck, cfgToggledOn, nowMs, m_fseRetryAfterMs)) {
		m_fseOverlayActive.store(m_fseDropState.IsCoolingDown(nowMs), std::memory_order_release);
		m_fseSyncDue.store(true, std::memory_order_release);
		return;
	}
	m_fseLastCheckMs = nowMs;
	m_fseSyncDue.store(false, std::memory_order_release);

	// Repair Amazing Online stripped GWL_STYLE (0x14000000 without WS_POPUP/WS_MINIMIZEBOX) before FSE entry.
	if (want && !curFs0 && !extDrop && !userWin && !IsIconic(m_hwnd)) {
		WINDOWINFO wiPre{}; wiPre.cbSize = sizeof(wiPre);
		if (GetWindowInfo(m_hwnd, &wiPre)) {
			const uint32_t curSt = static_cast<uint32_t>(wiPre.dwStyle);
			const uint32_t fixSt = SanitizeBorderlessWindowStyle(curSt, false, false);
			if (fixSt != curSt) {
				SetWindowLongW(m_hwnd, GWL_STYLE, static_cast<LONG>(fixSt));
				HMONITOR hMonPre = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
				MONITORINFO miPre{ sizeof(miPre) };
				if (hMonPre && GetMonitorInfoA(hMonPre, &miPre)) {
					const int monW = static_cast<int>((std::max)(64L, miPre.rcMonitor.right - miPre.rcMonitor.left));
					const int monH = static_cast<int>((std::max)(64L, miPre.rcMonitor.bottom - miPre.rcMonitor.top));
					SetWindowPos(m_hwnd, HWND_NOTOPMOST, miPre.rcMonitor.left, miPre.rcMonitor.top, monW, monH,
					             SWP_FRAMECHANGED | SWP_NOACTIVATE);
				}
			}
		}
	}

	// Never touch IDXGISwapChain from MainThread while RenderThread may be inside Present() (DXGI/RTSS/AMD race).
	if (!PauseForMainThreadSwapOp()) {
		if (extDrop) m_fseExternalDrop.store(true, std::memory_order_release);
		m_fseSyncDue.store(true, std::memory_order_release);
		return;
	}

	BOOL curFs = FALSE;
	if (SUCCEEDED(m_swapChain->GetFullscreenState(&curFs, nullptr)))
		m_isExclusiveFs.store(curFs != FALSE, std::memory_order_release);

	bool exitedFse = false, enteredNonNativeFse = false;
	int fseMonX = 0, fseMonY = 0; UINT fseTargetW = 0u, fseTargetH = 0u;
	const bool effWasFse = curFs0 || extDrop;
	const FseSyncAction fseAct = WindowFocusState::DecideFseAction(want, effWasFse, curFs != FALSE);
	if (fseAct != FseSyncAction::kNone) {
		if (fseAct == FseSyncAction::kYieldExternalOverlay) {
			RestoreHwFseGamma();
			// DXGI requires ResizeBuffers() after an external overlay/app drops FSE; skipping it causes 6 s of Present INVALID_CALL (#170).
			const UINT noModeFlags = m_swapChainFlags & ~DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
			UINT exitW = m_swapW, exitH = m_swapH;
			const auto ex = ExitExclusive(
				*m_swapChain, false, SwapBufferCount(), exitW, exitH,
				m_swapChainFlags, noModeFlags, [&](UINT &rw, UINT &rh) {
					RECT cr{};
					if (m_hwnd && !IsIconic(m_hwnd) && GetClientRect(m_hwnd, &cr)) {
						const int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
						if (cw >= 64 && ch >= 64) { rw = static_cast<UINT>(cw); rh = static_cast<UINT>(ch); }
					}
				});
			if (ex.DeviceLost()) {
				NoteSwapChainLoss("YieldFSE", ex.LossHr());
			} else if (ex.ModeInProgress()) {
				m_fseExternalDrop.store(true, std::memory_order_release);
				m_fseSyncDue.store(true, std::memory_order_release);
				LogWarn("D3D11Presenter: YieldFSE deferred (DXGI_STATUS_MODE_CHANGE_IN_PROGRESS)");
			} else {
				if (ex.Succeeded()) {
					m_swapW = exitW; m_swapH = exitH; m_swapChainFlags = ex.flags;
				} else {
					m_needSwapRecreate.store(true, std::memory_order_release);
					m_fseSyncDue.store(true, std::memory_order_release);
				}
				const uint64_t backoffMs = m_fseDropState.OnExternalDrop(nowMs);
				const bool yielded = m_fseDropState.IsSessionYielded();
				m_isExclusiveFs.store(false, std::memory_order_release);
				ArmNoTearWindow();
				m_fseRetryAfterMs = yielded ? UINT64_MAX : (nowMs + backoffMs);
				m_fseOverlayActive.store(true, std::memory_order_release);
				DebugSessionRecordSwapMeta(m_swapW, m_swapH, SwapBufferCount(), m_curMaxLatency, m_swapChainHasTearing, false, m_hasWaitableLatency, IsVirtualGpu(), !IsVirtualGpu());
				DebugSessionRecordResetEvent(m_swapW, m_swapH, true, false, static_cast<uint32_t>(ex.resize), "YieldFSE");
				if (yielded)
					LogInfo("D3D11Presenter: external overlay dropped FSE %u consecutive times -> staying in Borderless Flip until Alt-Tab or /mc fse (rb=0x%08X)",
					        m_fseDropState.consecutiveDrops, static_cast<unsigned>(ex.resize));
				else
					LogInfo("D3D11Presenter: external overlay dropped FSE while focused -> yielding to Borderless Flip for %llu ms (rb=0x%08X)",
					        static_cast<unsigned long long>(backoffMs), static_cast<unsigned>(ex.resize));
			}
		} else if (fseAct == FseSyncAction::kEnterFse) {
			RefreshDisplayHz();
			HMONITOR hMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
			MONITORINFO mi{ sizeof(mi) };
			UINT monW = m_swapW, monH = m_swapH;
			if (hMon && GetMonitorInfoA(hMon, &mi)) { fseMonX = mi.rcMonitor.left; fseMonY = mi.rcMonitor.top; monW = static_cast<UINT>((std::max)(64L, mi.rcMonitor.right - mi.rcMonitor.left)); monH = static_cast<UINT>((std::max)(64L, mi.rcMonitor.bottom - mi.rcMonitor.top)); }
			IDXGIOutput *out = nullptr;
			if (hMon && m_dxgiDev) {
				IDXGIAdapter *ad = nullptr;
				if (SUCCEEDED(m_dxgiDev->GetAdapter(&ad)) && ad) {
					for (UINT i = 0; !out; ++i) {
						IDXGIOutput *cand = nullptr;
						if (FAILED(ad->EnumOutputs(i, &cand)) || !cand) break;
						DXGI_OUTPUT_DESC od{};
						if (SUCCEEDED(cand->GetDesc(&od)) && od.Monitor == hMon) out = cand; else cand->Release();
					}
					ad->Release();
				}
			}
			if (!out) m_swapChain->GetContainingOutput(&out);
			const UINT gw = m_gameW.load(std::memory_order_relaxed), gh = m_gameH.load(std::memory_order_relaxed);
			const UINT wantW = (gw >= 64u && gh >= 64u) ? gw : m_swapW, wantH = (gw >= 64u && gh >= 64u) ? gh : m_swapH;
			const bool isNativeRes = (wantW == monW && wantH == monH);
			UINT targetW = wantW, targetH = wantH;
			if (isNativeRes) {
				// Zero-modeset native FSE: no ALLOW_MODE_SWITCH and no ResizeTarget -> prevents VidPN/DSC blackout on 2nd monitor.
				if ((m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH) != 0u) {
					const UINT nf = m_swapChainFlags & ~DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
					if (SUCCEEDED(m_swapChain->ResizeBuffers(SwapBufferCount(), m_swapW, m_swapH, DXGI_FORMAT_B8G8R8A8_UNORM, nf))) m_swapChainFlags = nf;
				}
			} else {
				DXGI_MODE_DESC wantMd{ wantW, wantH, { m_displayRefreshHz, 1u }, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED, DXGI_MODE_SCALING_UNSPECIFIED };
				DXGI_MODE_DESC matchedMd = wantMd;
				if (!out || FAILED(out->FindClosestMatchingMode(&wantMd, &matchedMd, m_dev))) matchedMd = wantMd;
				if ((m_swapChainFlags & DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH) == 0u) {
					const UINT tf = m_swapChainFlags | DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
					if (SUCCEEDED(m_swapChain->ResizeBuffers(SwapBufferCount(), m_swapW, m_swapH, DXGI_FORMAT_B8G8R8A8_UNORM, tf))) m_swapChainFlags = tf;
				}
				m_swapChain->ResizeTarget(&matchedMd);
				targetW = matchedMd.Width; targetH = matchedMd.Height;
				if (matchedMd.RefreshRate.Denominator > 0u && matchedMd.RefreshRate.Numerator > 0u)
					m_displayRefreshHz = (matchedMd.RefreshRate.Numerator + matchedMd.RefreshRate.Denominator / 2u) / matchedMd.RefreshRate.Denominator;
			}
			const auto entry = EnterExclusive(*m_swapChain, out, SwapBufferCount(), targetW, targetH, m_swapChainFlags);
			if (entry.Active()) {
				m_swapW = targetW; m_swapH = targetH;
				if (!isNativeRes) { enteredNonNativeFse = true; fseTargetW = m_swapW; fseTargetH = m_swapH; }
				m_isExclusiveFs.store(true, std::memory_order_release); m_noTearFrames.store(0, std::memory_order_release);
				SyncHwFseGamma(out);
				m_fseDropState.OnFseEntered(nowMs); m_fseOverlayActive.store(false, std::memory_order_release);
				DebugSessionRecordSwapMeta(m_swapW, m_swapH, SwapBufferCount(), m_curMaxLatency, m_swapChainHasTearing, true, m_hasWaitableLatency, IsVirtualGpu(), !IsVirtualGpu());
				DebugSessionRecordResetEvent(m_swapW, m_swapH, false, true, static_cast<uint32_t>(entry.resize), "EnterFSE");
				WINDOWINFO wiLog{}; wiLog.cbSize = sizeof(wiLog);
				const bool hasWiLog = (GetWindowInfo(m_hwnd, &wiLog) != FALSE);
				LogInfo("D3D11Presenter: True Exclusive Fullscreen ACTIVE (%ux%u@%uHz, native=%d, rb=0x%08X, flags=0x%X, st=0x%08lX, ex=0x%08lX)",
				        m_swapW, m_swapH, m_displayRefreshHz, isNativeRes ? 1 : 0, static_cast<unsigned>(entry.resize), m_swapChainFlags,
				        static_cast<unsigned long>(hasWiLog ? wiLog.dwStyle : 0u),
				        static_cast<unsigned long>(hasWiLog ? wiLog.dwExStyle : 0u));
			} else {
				const uint64_t backoffMs = m_fseDropState.OnReentryFailed(nowMs);
				m_isExclusiveFs.store(false, std::memory_order_release);
				m_fseRetryAfterMs = m_fseDropState.IsSessionYielded() ? UINT64_MAX : (nowMs + backoffMs);
				m_fseOverlayActive.store(true, std::memory_order_release);
				if (entry.DeviceLost()) {
					NoteSwapChainLoss("EnterFSE", entry.LossHr());
				} else if (entry.NeedsRecreate()) {
					m_needSwapRecreate.store(true, std::memory_order_release);
					m_fseSyncDue.store(true, std::memory_order_release);
				}
				LogWarn("D3D11Presenter: FSE entry incomplete (mode=0x%08X resize=0x%08X recreate=%d backoff=%llums)",
				        static_cast<unsigned>(entry.mode), static_cast<unsigned>(entry.resize),
				        entry.NeedsRecreate() ? 1 : 0, static_cast<unsigned long long>(backoffMs));
			}
			if (out) out->Release();
		} else {
			RestoreHwFseGamma();
			m_fseDropState.Reset(); m_fseOverlayActive.store(false, std::memory_order_release);
			const UINT noModeFlags = m_swapChainFlags & ~DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
			UINT exitW = m_swapW, exitH = m_swapH;
			const auto ex = ExitExclusive(
				*m_swapChain, fseAct == FseSyncAction::kExitFse, SwapBufferCount(), exitW, exitH,
				m_swapChainFlags, noModeFlags, [&](UINT &rw, UINT &rh) {
					RECT cr{};
					if (m_hwnd && !IsIconic(m_hwnd) && GetClientRect(m_hwnd, &cr)) {
						const int cw = cr.right - cr.left, ch = cr.bottom - cr.top;
						if (cw >= 64 && ch >= 64) { rw = static_cast<UINT>(cw); rh = static_cast<UINT>(ch); }
					}
				});
			if (ex.DeviceLost()) {
				NoteSwapChainLoss("ExitFSE", ex.LossHr());
			} else if (ex.ModeInProgress()) {
				m_fseSyncDue.store(true, std::memory_order_release);
				LogWarn("D3D11Presenter: ExitFSE deferred (DXGI_STATUS_MODE_CHANGE_IN_PROGRESS)");
			} else {
				if (ex.Succeeded()) {
					m_swapW = exitW; m_swapH = exitH; m_swapChainFlags = ex.flags;
				} else {
					m_needSwapRecreate.store(true, std::memory_order_release);
					m_fseSyncDue.store(true, std::memory_order_release);
					LogWarn("D3D11Presenter: ExitFSE resize failed (mode=0x%08X resize=0x%08X) -> scheduling swapchain recreate",
					        static_cast<unsigned>(ex.mode), static_cast<unsigned>(ex.resize));
				}
				RefreshDisplayHz();
				m_isExclusiveFs.store(false, std::memory_order_release); ArmNoTearWindow();
				DebugSessionRecordSwapMeta(m_swapW, m_swapH, SwapBufferCount(), m_curMaxLatency, m_swapChainHasTearing, false, m_hasWaitableLatency, IsVirtualGpu(), !IsVirtualGpu());
				DebugSessionRecordResetEvent(m_swapW, m_swapH, true, false, static_cast<uint32_t>(ex.resize), "ExitFSE");
				m_fseRetryAfterMs = ComputeFseExitCooldownMs(forceExit, cfgFse, nowMs); exitedFse = true;
				LogInfo("D3D11Presenter: exited True Exclusive Fullscreen -> Borderless Flip (MainThread, %ux%u, rb=0x%08X)",
				        m_swapW, m_swapH, static_cast<unsigned>(ex.resize));
			}
		}
	}

	ResumeFromMainThreadSwapOp();
	if (enteredNonNativeFse && fseTargetW >= 64u && fseTargetH >= 64u)
		SetWindowPos(m_hwnd, HWND_TOPMOST, fseMonX, fseMonY, static_cast<int>(fseTargetW), static_cast<int>(fseTargetH), SWP_NOACTIVATE | SWP_FRAMECHANGED);
	if (exitedFse) {
		// SetFullscreenState(FALSE) can dispatch WM_ACTIVATEAPP(0) while m_inMainSwapOp is true;
		// reconcile focus state immediately so a deactivated non-iconic window cannot re-enter FSE.
		const HWND fgNow = GetForegroundWindow();
		if (fgNow != m_hwnd && m_focusState.IsAppActive()) {
			mc::input::RawInputThread::Instance().SetAppActive(false);
			m_focusState.OnActivateApp(false);
		}
		const bool stillFocused = !forceExit && m_focusState.IsEffectiveFocused(
			IsWindowVisible(m_hwnd) != FALSE, IsIconic(m_hwnd) != FALSE, fgNow == m_hwnd);
		if (!IsIconic(m_hwnd)) {
			WINDOWINFO wiEx{}; wiEx.cbSize = sizeof(wiEx);
			if (GetWindowInfo(m_hwnd, &wiEx)) {
				DWORD curSt = wiEx.dwStyle;
				if (!userWin) {
					const uint32_t fixSt = SanitizeBorderlessWindowStyle(static_cast<uint32_t>(curSt), false, false);
					if (fixSt != curSt) {
						SetWindowLongW(m_hwnd, GWL_STYLE, static_cast<LONG>(fixSt));
						curSt = fixSt;
					}
				}
				const LONG exSt = static_cast<LONG>(wiEx.dwExStyle);
				if ((exSt & WS_EX_APPWINDOW) == 0 || (exSt & WS_EX_TOOLWINDOW) != 0)
					SetWindowLongW(m_hwnd, GWL_EXSTYLE, (exSt & ~WS_EX_TOOLWINDOW) | WS_EX_APPWINDOW);
				const bool dropOnExit = !stillFocused && (curSt & WS_CAPTION) == 0u;
				if (dropOnExit && !ShouldMinimizeOnFullscreenDeactivation(SentinelEnv().hasAmazing, IsAmazingClientRectGuarded())) {
					// HWND_BOTTOM atomically clears WS_EX_TOPMOST and lowers below all non-topmost windows
					// without briefly raising the window to the top of non-topmost apps (HWND_NOTOPMOST).
					const UINT swpFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
					                      ((exSt & WS_EX_TOPMOST) != 0 ? SWP_FRAMECHANGED : 0u);
					SetWindowPos(m_hwnd, HWND_BOTTOM, 0, 0, 0, 0, swpFlags);
				} else {
					if ((exSt & WS_EX_TOPMOST) != 0)
						SetWindowPos(m_hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
					if (dropOnExit)
						ShowWindow(m_hwnd, SW_MINIMIZE);
				}
			}
		}
	}
}

void D3D11Presenter::RefreshDisplayHz()
{
	uint32_t hz = 60u;
	MONITORINFOEXA mi{}; mi.cbSize = sizeof(mi);
	HMONITOR hm = m_hwnd ? MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
	if (hm && GetMonitorInfoA(hm, &mi)) {
		DEVMODEA dm{}; dm.dmSize = sizeof(dm);
		if (EnumDisplaySettingsA(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30u && dm.dmDisplayFrequency <= 1000u) hz = dm.dmDisplayFrequency;
	}
	m_displayRefreshHz = hz; SetDisplayRefreshHz(hz);
}

void D3D11Presenter::ExecuteOffscreenCmdSync(FrameCmdBuffer &buf, ID3D11RenderTargetView *mainRtv, SyncTaskFn afterFn, void *afterUser, bool drainStaticUploads)
{
	if (!m_thread) return;
	struct OffCtx { D3D11Presenter *self; FrameCmdBuffer *buf; ID3D11RenderTargetView *mainRtv; SyncTaskFn afterFn; void *afterUser; } ctx{ this, &buf, mainRtv, afterFn, afterUser };
	RunSyncOnRenderThread([](void *u, ID3D11Device *dev, ID3D11DeviceContext *dctx) {
		auto *c = static_cast<OffCtx *>(u);
		if (c->buf && c->buf->CmdBytes() > 0u) {
			if (!c->self->IsDeviceRemoved())
				c->self->m_exec.ExecuteIsolatedOffscreen(*c->buf, c->mainRtv);
			c->buf->ReleaseRetained();
		}
		if (c->afterFn)
			c->afterFn(c->afterUser, dev, dctx);
	}, &ctx, /*preserveReplay=*/true, drainStaticUploads);
}

bool D3D11Presenter::RefreshStaleSimPresent(const WorkItem &wi, bool simCanDirectBb, bool endGpuQ)
{
	const auto liveFn = m_liveViewFn.load(std::memory_order_acquire);
	if (!liveFn || !wi.mainRtv || !wi.colorSrv)
		return false;
	LARGE_INTEGER tFresh{};
	QueryPerformanceCounter(&tFresh);
	const float repEmaMs = m_localEmaRepMs;
	const int64_t repLeadQpc = (repEmaMs > 0.02f)
		? static_cast<int64_t>(static_cast<double>((std::min)(repEmaMs, 4.0f)) * static_cast<double>(m_qpcFreq) / 1000.0) : 0LL;
	const int64_t evalQpc = m_presentSchedule.ClampEvalQpc(tFresh.QuadPart + repLeadQpc, m_qpcFreq);
	m_presentSchedule.lastEvalQpc = evalQpc;
	D3DMATRIX freshView{};
	float freshAlpha = 1.0f, freshProj = 1.0f, freshRadar = 0.0f;
	mc::retained::BeginRtLocalLivePoseFrame(evalQpc, m_cmdBufs[wi.slot].FrameSeq());
	if (!liveFn(freshView, freshAlpha, freshProj, freshRadar, evalQpc, wi.frameId))
		return false;
	const bool repDirect = m_exec.Execute(m_cmdBufs[wi.slot], true, &freshView, wi.mainRtv,
	                                      simCanDirectBb ? m_bbRtv : nullptr, simCanDirectBb ? m_bbTex : nullptr,
	                                      freshAlpha, false, freshProj, freshRadar);
	if (CheckExecutorDeviceLoss()) return true;
	if (endGpuQ) {
		m_ctx->End(m_tsEnd[m_tsWriteIdx]);
		m_ctx->End(m_tsDisjoint[m_tsWriteIdx]);
		m_tsIssued[m_tsWriteIdx] = true;
		m_tsWriteIdx = (m_tsWriteIdx + 1u) % kGpuQuerySlots;
	}
	PresentBackbuffer(repDirect ? nullptr : wi.colorSrv);
	return true;
}

namespace {
std::atomic<D3D11Presenter *> g_activeHwGammaPres{ nullptr };
void RestoreGlobalHwGammaAtExit()
{
	if (auto *p = g_activeHwGammaPres.exchange(nullptr, std::memory_order_acq_rel))
		p->RestoreHwFseGamma();
}
} // namespace

void D3D11Presenter::SyncHwFseGamma(IDXGIOutput *explicitOut)
{
	if (!m_isExclusiveFs.load(std::memory_order_acquire) || m_crossAdapterDisplay || IsVirtualGpu() || !m_swapChain) {
		RestoreHwFseGamma();
		return;
	}
	if (!m_gammaState.IsActive()) {
		RestoreHwFseGamma();
		return;
	}
	IDXGIOutput *out = explicitOut;
	if (out) out->AddRef();
	else if (FAILED(m_swapChain->GetContainingOutput(&out)) || !out) return;

	DXGI_GAMMA_CONTROL_CAPABILITIES caps{};
	D3DGAMMARAMP ramp{};
	m_gammaState.CopyRamp(ramp);
	auto *ctrl = new (std::nothrow) DXGI_GAMMA_CONTROL{};
	bool applied = false;
	if (ctrl && SUCCEEDED(out->GetGammaControlCapabilities(&caps)) && BuildDxgiGammaControl(ramp, caps, *ctrl)) {
		AcquireSRWLockExclusive(&m_hwGammaLock);
		if (!m_hwGammaHasSaved || m_hwGammaOut != out) {
			if (m_hwGammaHasSaved && m_hwGammaOut) {
				m_hwGammaOut->SetGammaControl(&m_hwGammaSaved);
				m_hwGammaOut->Release();
				m_hwGammaOut = nullptr;
				m_hwGammaHasSaved = false;
			}
			if (SUCCEEDED(out->GetGammaControl(&m_hwGammaSaved))) {
				m_hwGammaOut = out;
				m_hwGammaOut->AddRef();
				m_hwGammaHasSaved = true;
			}
		}
		if (m_hwGammaHasSaved && SUCCEEDED(out->SetGammaControl(ctrl))) {
			applied = true;
			static std::atomic<bool> s_atexitReg{ false };
			if (!s_atexitReg.exchange(true, std::memory_order_acq_rel))
				atexit(RestoreGlobalHwGammaAtExit);
			g_activeHwGammaPres.store(this, std::memory_order_release);
		}
		ReleaseSRWLockExclusive(&m_hwGammaLock);
	}
	delete ctrl;
	out->Release();
	m_hwFseGammaActive.store(applied, std::memory_order_release);
}

void D3D11Presenter::RestoreHwFseGamma()
{
	m_hwFseGammaActive.store(false, std::memory_order_release);
	AcquireSRWLockExclusive(&m_hwGammaLock);
	if (m_hwGammaHasSaved && m_hwGammaOut) {
		m_hwGammaOut->SetGammaControl(&m_hwGammaSaved);
		m_hwGammaOut->Release();
		m_hwGammaOut = nullptr;
		m_hwGammaHasSaved = false;
	}
	D3D11Presenter *expected = this;
	g_activeHwGammaPres.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
	ReleaseSRWLockExclusive(&m_hwGammaLock);
}

bool D3D11Presenter::SetGammaRamp(const D3DGAMMARAMP &ramp)
{
	if (!m_gammaState.SetRamp(ramp)) {
		static uint32_t s_badGammaWarn = 0u;
		if (s_badGammaWarn++ < 4u) LogWarn("SetGammaRamp: rejected degenerate ramp (mid=%u/%u/%u end=%u/%u/%u)", ramp.red[128] >> 8u, ramp.green[128] >> 8u, ramp.blue[128] >> 8u, ramp.red[255] >> 8u, ramp.green[255] >> 8u, ramp.blue[255] >> 8u);
		return false;
	}
	if (m_isExclusiveFs.load(std::memory_order_acquire)) SyncHwFseGamma();
	return true;
}

void D3D11Presenter::SyncGammaLutOnRenderThread()
{
	D3DGAMMARAMP tmp{};
	if (m_gammaState.ConsumePendingUpload(tmp))
		m_exec.UpdateGammaLut(tmp);
}

void D3D11Presenter::WaitForVisibleQueueSlot()
{
	if (!m_evQueuePop) return;
	for (;;) {
		if (m_stop.load(std::memory_order_acquire) || IsDeviceRemoved()) return;
		const int limit = MaxQueuedVisibleFrames(m_gpuBoundAtomic.load(std::memory_order_acquire),
		                                         m_awaitingPendingVs.load(std::memory_order_acquire), kNumSlots);
		if (m_queuedVisible.load(std::memory_order_acquire) < limit) return;
		const DWORD r = MsgWaitForMultipleObjects(1, &m_evQueuePop, FALSE, 16, QS_SENDMESSAGE);
		if (r == WAIT_FAILED) return;
		MSG msg{};
		PeekMessageA(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
	}
}


} // namespace mc::gfx
