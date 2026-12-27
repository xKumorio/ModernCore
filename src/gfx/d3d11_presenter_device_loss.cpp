// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Device-loss handling part of D3D11Presenter, moved out of d3d11_presenter.cpp.
// The code is unchanged; only the file it lives in changed.
#include "d3d11_presenter.h"
#include "gpu_memory.h"
#include "live_res_snapshot.h"
#include "swapchain_transition.h"
#include "../core/debug_activity.h"
#include "d3d11_formats.h"
#include "../core/config.h"
#include "../core/delay_load_guard.h"
#include "../core/stall_progress.h"
#include "../core/debug_diag.h"
#include "../core/debug_cpu_profiler.h"
#include "../core/debug_session.h"
#include "../core/issue_reporter.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/recent_load.h"
#include "../core/local_live_pose_iface.h"
#include "../core/sentinel.h"
#include "../core/telemetry.h"
#include "../core/subtick_state.h"
#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace mc::gfx {

namespace {

// The state a driver reset is usually blamed on. The adapter still answers after its device is gone.
void LogLoadBeforeDeviceLoss(ID3D11Device *device)
{
	const GpuMemoryMb mem = QueryGpuMemory(device);
	const uint32_t now = GetTickCount();
	const auto last = g_recentLoad.Sum(now, 2u), window = g_recentLoad.Sum(now, 6u);
	LogInfo("DEVICE_LOSS_LOAD: last 1-2s creates=%u(%.1fms) rb=%u worstTick=%ums | last 5-6s creates=%u(%.1fms) rb=%u worstTick=%ums | "
	        "VA=%uMB gpuLocal=%u/%uMB gpuShared=%u/%uMB",
	        last.creates, last.createUs / 1000.0, last.readbacks, last.worstTickMs,
	        window.creates, window.createUs / 1000.0, window.readbacks, window.worstTickMs, SentinelQueryFreeVaMB(),
	        mem.localUsed, mem.localBudget, mem.sharedUsed, mem.sharedBudget);
}

} // namespace

void D3D11Presenter::HandleDeviceLoss(const char *source, HRESULT hr, HRESULT reason)
{
	if (m_deviceRemoved.exchange(true, std::memory_order_acq_rel)) return;
	if ((m_isExclusiveFs.load(std::memory_order_acquire) || IsFseDeviceLossSource(source)) &&
	    !m_fseDisabledAfterTdr.exchange(true, std::memory_order_acq_rel)) {
		LogWarn("D3D11Presenter: disabling Exclusive Fullscreen for this session after FSE device loss (%s) -> staying on Borderless Flip",
		        source ? source : "?");
	}
	Diag().dxgiErr.fetch_add(1u, std::memory_order_relaxed);
	m_gpuPaceCompletedSeq = m_gpuPaceIssuedSeq;
	bool canRecover = false;
	AcquireSRWLockExclusive(&m_lossLock);
	canRecover = m_lossState.RecordDeviceLossOnce(GetTickCount64());
	ReleaseSRWLockExclusive(&m_lossLock);
	LogLoadBeforeDeviceLoss(m_dev);
	if (FAILED(hr))
		LogError("D3D11Presenter: %s device lost (hr=0x%08X, reason=0x%08X, recovery=%d)",
		         source, static_cast<unsigned>(hr), static_cast<unsigned>(reason), canRecover ? 1 : 0);
	else
		LogError("D3D11Presenter: %s device lost (reason=0x%08X, recovery=%d)",
		         source, static_cast<unsigned>(reason), canRecover ? 1 : 0);
	EnableTextureBackup();
	SentinelOnTdr();
}

bool D3D11Presenter::CheckExecutorDeviceLoss()
{
	const HRESULT hr = m_exec.DeviceLostHr();
	if (SUCCEEDED(hr)) return false;
	const HRESULT reason = m_dev ? m_dev->GetDeviceRemovedReason() : hr;
	HandleDeviceLoss("Execute", hr, FAILED(reason) ? reason : hr);
	return true;
}

void D3D11Presenter::NoteReadbackFailure(ID3D11Device *dev, HRESULT hr)
{
	const HRESULT reason = dev ? dev->GetDeviceRemovedReason() : S_OK;
	if (IsTextureDeviceLoss(hr) || IsTextureDeviceLoss(reason))
		HandleDeviceLoss("Readback", FAILED(hr) ? hr : S_OK, FAILED(reason) ? reason : hr);
}

bool D3D11Presenter::NoteDeviceLossIfRemoved(const char *source, HRESULT hr)
{
	const HRESULT reason = m_dev ? m_dev->GetDeviceRemovedReason() : S_OK;
	if (!IsTextureDeviceLoss(hr) && !IsTextureDeviceLoss(reason))
		return false;
	HandleDeviceLoss(source, FAILED(hr) ? hr : S_OK, FAILED(reason) ? reason : hr);
	return true;
}

HRESULT D3D11Presenter::EvaluateCooperativeLevel()
{
	if (!IsDeviceRemoved())
		return D3D_OK;
	const uint64_t now = GetTickCount64();
	AcquireSRWLockExclusive(&m_lossLock);
	if (m_lossState.phase == DeviceLossPhase::kHealthy)
		m_lossState.OnDeviceLost(now);
	const HRESULT hr = m_lossState.EvaluateCooperativeLevel(now);
	ReleaseSRWLockExclusive(&m_lossLock);
	return hr;
}

bool D3D11Presenter::CanRecoverFromDeviceLoss()
{
	if (!IsDeviceRemoved())
		return false;
	const uint64_t now = GetTickCount64();
	AcquireSRWLockExclusive(&m_lossLock);
	if (m_lossState.phase == DeviceLossPhase::kHealthy)
		m_lossState.OnDeviceLost(now);
	const bool ok = m_lossState.CanAttemptReset(now);
	ReleaseSRWLockExclusive(&m_lossLock);
	return ok;
}

bool D3D11Presenter::RecreateDeviceAfterLoss(UINT width, UINT height,
                                             void (*beforeInit)(void *), void *beforeInitUser)
{
	HWND hwnd = m_hwnd;
	const UINT w = (width >= 64u) ? width : ((m_swapW >= 64u) ? m_swapW : 640u);
	const UINT h = (height >= 64u) ? height : ((m_swapH >= 64u) ? m_swapH : 480u);
	LogWarn("D3D11Presenter: recreating D3D11 device & swapchain after TDR (%ux%u)", w, h);
	ID3D11Device *oldDev = m_dev;
	if (oldDev) oldDev->AddRef();
	Shutdown();
	if (beforeInit) beforeInit(beforeInitUser);
	if (oldDev) {
		const ULONG rem = oldDev->Release();
		if (rem > 0u) LogWarn("D3D11Presenter: old D3D11Device still has %lu external ref(s) before recreate", static_cast<unsigned long>(rem));
	}
	m_textureLoss.Reset();
	m_deviceRemoved.store(false, std::memory_order_release);
	m_needSwapRecreate.store(false, std::memory_order_release);
	m_fseSyncDue.store(false, std::memory_order_release);
	m_isExclusiveFs.store(false, std::memory_order_release);
	if (Init(hwnd, w, h)) {
		AcquireSRWLockExclusive(&m_lossLock);
		m_lossState.OnResetSucceeded();
		ReleaseSRWLockExclusive(&m_lossLock);
		LogInfo("D3D11Presenter: D3D11 device recovery succeeded (%ux%u)", w, h);
		return true;
	}
	m_deviceRemoved.store(true, std::memory_order_release);
	AcquireSRWLockExclusive(&m_lossLock);
	const bool retry = m_lossState.OnResetFailed(GetTickCount64());
	const uint32_t attempts = m_lossState.failedResets;
	ReleaseSRWLockExclusive(&m_lossLock);
	LogError("D3D11Presenter: D3D11 device recovery failed (%ux%u, attempt %u%s)", w, h, attempts, retry ? "" : ", giving up");
	return false;
}

void D3D11Presenter::NoteSwapChainLoss(const char *source, HRESULT hr)
{
	RestoreHwFseGamma();
	const HRESULT reason = m_dev ? m_dev->GetDeviceRemovedReason() : hr;
	if (FAILED(reason)) {
		HandleDeviceLoss(source, hr, reason);
		return;
	}
	// A display/MUX switch can invalidate just the swap chain. Never clear a concurrent device loss.
	if (!IsDeviceRemoved() && !m_needSwapRecreate.exchange(true, std::memory_order_acq_rel)) {
		m_fseSyncDue.store(true, std::memory_order_release);
		LogWarn("D3D11Presenter: %s invalidated swapchain (hr=0x%08X, reason=0x%08X) -> auto-recreating",
		        source, static_cast<unsigned>(hr), static_cast<unsigned>(reason));
	}
}

} // namespace mc::gfx
