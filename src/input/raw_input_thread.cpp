// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "raw_input_thread.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/samp_detect.h"

namespace mc::input {

namespace {

using GetRawInputDataFn = UINT(WINAPI *)(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData,
                                         PUINT pcbSize, UINT cbSizeHeader);
GetRawInputDataFn g_origGetRawInputData = nullptr;

UINT WINAPI hkGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData,
                              PUINT pcbSize, UINT cbSizeHeader)
{
	const UINT ret = g_origGetRawInputData
		? g_origGetRawInputData(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader)
		: static_cast<UINT>(-1);
	if (uiCommand == RID_INPUT && pData != nullptr && ret != static_cast<UINT>(-1) &&
	    ret >= sizeof(RAWINPUTHEADER)) {
		auto &inst = RawInputThread::Instance();
		if (inst.IsRunning())
			inst.ObserveRawInputPacket(static_cast<const RAWINPUT *>(pData));
	}
	return ret;
}

} // namespace

RawInputThread &RawInputThread::Instance()
{
	static RawInputThread s_inst;
	return s_inst;
}

bool RawInputThread::Start(HWND gameHwnd)
{
	m_gameHwnd = gameHwnd;
	if (InterlockedCompareExchange(&m_running, 1, 0) != 0)
		return true;

	if (!g_origGetRawInputData) {
		HMODULE hUser32 = GetModuleHandleA("user32.dll");
		if (!hUser32 || !PatchExportJump5(hUser32, "GetRawInputData",
		                                  reinterpret_cast<void *>(&hkGetRawInputData),
		                                  reinterpret_cast<void **>(&g_origGetRawInputData))) {
			InterlockedExchange(&m_running, 0);
			LogWarn("RawInputThread: user32!GetRawInputData hook failed -> sub-tick camera disabled");
			return false;
		}
	}
	LogInfo("RawInputThread: passive GetRawInputData observer armed (zero dinput8 conflict)");
	return true;
}

void RawInputThread::Stop()
{
	InterlockedExchange(&m_running, 0);
}

bool RawInputThread::IsGameFocused() const
{
	if (!m_gameHwnd) return false;
	HWND fg = GetForegroundWindow();
	return fg == m_gameHwnd && IsIconic(m_gameHwnd) == FALSE;
}

bool RawInputThread::IsOsCursorVisible() const
{
	// Throttle Win32 GetCursorInfo syscall to ~60 Hz with plain MOV loads (zero LOCK prefixes on RenderThread).
	const uint32_t nowMs  = GetTickCount();
	const uint32_t prevMs = m_lastCurCheckMs.load(std::memory_order_relaxed);
	if (prevMs != 0u && static_cast<uint32_t>(nowMs - prevMs) < 16u)
		return m_cachedOsCursor.load(std::memory_order_relaxed);
	CURSORINFO ci{};
	ci.cbSize = sizeof(ci);
	const bool vis = GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0) && (ci.hCursor != nullptr);
	m_cachedOsCursor.store(vis, std::memory_order_relaxed);
	m_lastCurCheckMs.store(nowMs ? nowMs : 1u, std::memory_order_relaxed);
	return vis;
}

bool RawInputThread::IsAnyCursorVisible() const
{
	if (m_d3dCursorFn && m_d3dCursorFn())
		return true;
	return IsOsCursorVisible();
}

void RawInputThread::ObserveRawInputPacket(const RAWINPUT *ri)
{
	if (!ri || ri->header.dwType != RIM_TYPEMOUSE)
		return;
	// Throttle Win32 focus/cursor syscalls to ~60 Hz so 1000-8000 Hz gaming mice never spam kernel calls.
	const uint32_t nowMs  = GetTickCount();
	const uint32_t prevMs = m_lastGateMs.load(std::memory_order_relaxed);
	bool gateOk = m_cachedGateOk.load(std::memory_order_relaxed);
	if (prevMs == 0u || static_cast<uint32_t>(nowMs - prevMs) >= 16u) {
		gateOk = (!mc::IsGtaInputLocked() && IsGameFocused() && !IsAnyCursorVisible());
		m_cachedGateOk.store(gateOk, std::memory_order_relaxed);
		m_lastGateMs.store(nowMs ? nowMs : 1u, std::memory_order_relaxed);
	}
	if (!gateOk)
		return;

	InterlockedIncrement(&m_packetCount);
	const RAWMOUSE &m = ri->data.mouse;
	int32_t curX = 0, curY = 0;
	if ((m.usFlags & MOUSE_MOVE_ABSOLUTE) == 0 && (m.lLastX != 0 || m.lLastY != 0)) {
		InterlockedExchangeAdd(&m_simDx, m.lLastX);
		InterlockedExchangeAdd(&m_simDy, m.lLastY);
		InterlockedExchangeAdd(&m_renderDx, m.lLastX);
		InterlockedExchangeAdd(&m_renderDy, m.lLastY);
		uint32_t seq = m_rawSeq.load(std::memory_order_relaxed);
		for (;;) {
			if (seq & 1u) {
				YieldProcessor();
				seq = m_rawSeq.load(std::memory_order_relaxed);
				continue;
			}
			if (m_rawSeq.compare_exchange_weak(seq, seq + 1u, std::memory_order_acq_rel, std::memory_order_relaxed))
				break;
		}
		curX = m_rawX.load(std::memory_order_relaxed) + m.lLastX;
		curY = m_rawY.load(std::memory_order_relaxed) + m.lLastY;
		m_rawX.store(curX, std::memory_order_relaxed);
		m_rawY.store(curY, std::memory_order_relaxed);
		m_rawSeq.store(seq + 2u, std::memory_order_release);
	} else if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
		ReadTotalRaw(curX, curY);
	}
	if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
		InterlockedOr(&m_latchMask, static_cast<long>(kBtnLmb));
		if (InterlockedCompareExchange(&m_hasClickSnap, 0, 0) == 0) {
			LARGE_INTEGER cLi{};
			QueryPerformanceCounter(&cLi);
			const LONG64 latestPacked = static_cast<LONG64>(
				static_cast<uint64_t>(static_cast<uint32_t>(curX)) |
				(static_cast<uint64_t>(static_cast<uint32_t>(curY)) << 32));
			InterlockedExchange64(&m_clickQpc, cLi.QuadPart);
			InterlockedExchange64(&m_clickRawXY, latestPacked);
			InterlockedExchange(&m_hasClickSnap, 1);
		}
	}
	if (m.usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN)
		InterlockedOr(&m_latchMask, static_cast<long>(kBtnRmb));
	if (m.usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN)
		InterlockedOr(&m_latchMask, static_cast<long>(kBtnMmb));
}

void RawInputThread::ReadTotalRaw(int32_t &outX, int32_t &outY) const
{
	for (;;) {
		const uint32_t s0 = m_rawSeq.load(std::memory_order_acquire);
		if (s0 & 1u) {
			YieldProcessor();
			continue;
		}
		const int32_t x = m_rawX.load(std::memory_order_relaxed);
		const int32_t y = m_rawY.load(std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_acquire);
		const uint32_t s1 = m_rawSeq.load(std::memory_order_relaxed);
		if (s0 == s1) {
			outX = x;
			outY = y;
			return;
		}
	}
}

bool RawInputThread::ConsumeClickWatermark(int32_t &outClickX, int32_t &outClickY, int64_t *outClickQpc)
{
	if (InterlockedExchange(&m_hasClickSnap, 0) == 0)
		return false;
	const LONG64 packed = InterlockedCompareExchange64(&m_clickRawXY, 0, 0);
	const LONG64 cQpc   = InterlockedCompareExchange64(&m_clickQpc, 0, 0);
	outClickX = static_cast<int32_t>(static_cast<uint32_t>(packed & 0xFFFFFFFFull));
	outClickY = static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(packed) >> 32));
	if (outClickQpc) *outClickQpc = static_cast<int64_t>(cQpc);
	return true;
}

void RawInputThread::DrainSimMouse(int32_t &dx, int32_t &dy, uint32_t &latchedButtons)
{
	dx             = static_cast<int32_t>(InterlockedExchange(&m_simDx, 0));
	dy             = static_cast<int32_t>(InterlockedExchange(&m_simDy, 0));
	latchedButtons = static_cast<uint32_t>(InterlockedExchange(&m_latchMask, 0));
}

void RawInputThread::ResetRenderAccum()
{
	InterlockedExchange(&m_renderDx, 0);
	InterlockedExchange(&m_renderDy, 0);
}

void RawInputThread::ReadRenderDelta(int32_t &dx, int32_t &dy) const
{
	dx = static_cast<int32_t>(InterlockedCompareExchange(const_cast<volatile long *>(&m_renderDx), 0, 0));
	dy = static_cast<int32_t>(InterlockedCompareExchange(const_cast<volatile long *>(&m_renderDy), 0, 0));
}

} // namespace mc::input
