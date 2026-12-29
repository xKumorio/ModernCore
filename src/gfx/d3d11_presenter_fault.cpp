// ModernCore by Softik Inquisitor (https://github.com/xKumorio/ModernCore), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// What the render thread does after a failure outside of a frame's commands (those are handled by the executor).
#include "d3d11_presenter.h"
#include "render_fault.h"
#include "../core/thread_name.h"

#include "../core/log.h"
#include "../core/sentinel.h"

#include <stdio.h>

namespace mc::gfx {

void D3D11Presenter::OnRenderThreadCrash(DWORD exCode)
{
	LogError("D3D11Presenter: RenderThread exception 0x%08lX -> marking device lost and unblocking SimThread",
	         static_cast<unsigned long>(exCode));
	m_stop.store(true, std::memory_order_release);
	m_deviceRemoved.store(true, std::memory_order_release);
	m_hasPendingWork.store(false, std::memory_order_release);
	AcquireSRWLockExclusive(&m_queueLock);
	for (int i = 0; i < kNumSlots; ++i) {
		m_slotFree[i].store(true, std::memory_order_release);
		if (m_slotEvents.free[i]) SetEvent(m_slotEvents.free[i]);
		if (m_slotEvents.executed[i]) SetEvent(m_slotEvents.executed[i]);
	}
	while (m_qCount > 0) {
		m_slotEvents.Complete(m_pendingWork[m_qHead].executed);
		m_qHead = (m_qHead + 1) % kNumSlots;
		--m_qCount;
	}
	m_syncFn = nullptr;
	m_syncUser = nullptr;
	m_queuedVisible.store(0, std::memory_order_release);
	m_awaitingPendingVs.store(false, std::memory_order_release);
	ReleaseSRWLockExclusive(&m_queueLock);
	if (m_evSyncDone)   SetEvent(m_evSyncDone);
	if (m_evMainPaused) SetEvent(m_evMainPaused);
	if (m_evQueuePop)   SetEvent(m_evQueuePop);
	SentinelOnTdr();
}

// Hands a slot back without touching what it holds: one of those objects may be the one that failed. They leak.
void D3D11Presenter::AbandonSlot(int slot)
{
	if (slot < 0 || slot >= kNumSlots || m_slotFree[slot].load(std::memory_order_acquire)) return;
	m_cmdBufs[slot].AbandonRetained();
	AcquireSRWLockExclusive(&m_queueLock);
	m_slotFree[slot].store(true, std::memory_order_release);
	SetEvent(m_slotEvents.free[slot]);
	ReleaseSRWLockExclusive(&m_queueLock);
}

// True when the thread can go on with the next frame. The device, its textures and the queue stay as they are.
bool D3D11Presenter::ResumeAfterFault(const RenderFault &fault)
{
	const uintptr_t driver = (IsAppleMetal() && m_ctx) ? ImageOf(*reinterpret_cast<void *const *>(m_ctx)) : 0u;
	const bool resume = !m_exec.InFrame() && IsPassingFault(fault.code, OwnerOfFault(fault, driver)) && m_dev &&
	                    !m_stop.load(std::memory_order_acquire) && !IsDeviceRemoved() &&
	                    SUCCEEDED(m_dev->GetDeviceRemovedReason()) && m_threadFaults.Take(GetTickCount64());
	char what[96] = {};
	_snprintf_s(what, sizeof(what), _TRUNCATE, "slot=%d in-between=%d sync=%d present=%d, %s", m_running.slot, m_replaySlot,
	            m_runningSync ? 1 : 0, m_inPresent.load(std::memory_order_relaxed) ? 1 : 0, resume ? "going on" : "new device");
	LogRenderFault(fault, what);
	if (!resume) return false;

	m_inPresent.store(false, std::memory_order_release);
	m_exec.InvalidateReplayCache();
	const int replay = m_replaySlot;
	m_replayColorSrv = nullptr; m_replayColorTex = nullptr; m_replayMainRtv = nullptr;
	m_replaySlot = -1; m_lastCanPinReplay = false; m_replayFrameId = 0; m_replayMatchSwap = false;
	m_replaySlotAtomic.store(-1, std::memory_order_release);
	AbandonSlot(replay);
	AbandonSlot(m_running.slot);
	m_slotEvents.Complete(m_running.executed);
	m_running = {};
	if (m_runningSync) {
		m_runningSync = false;
		SetEvent(m_evSyncDone);
	}
	return true;
}

DWORD WINAPI D3D11Presenter::ThreadEntry(LPVOID param)
{
	mc::NameThread("ModernCore:Render");
	auto *self = static_cast<D3D11Presenter *>(param);
	RenderFault fault;
	for (;;) {
		__try {
			self->ThreadLoop();
			return 0;
		} __except (CaptureRenderFault(GetExceptionInformation(), fault), EXCEPTION_EXECUTE_HANDLER) {
		}
		if (!self->ResumeAfterFault(fault)) break;
	}
	self->OnRenderThreadCrash(fault.code);
	return 0;
}

} // namespace mc::gfx
