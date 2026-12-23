// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "raw_input_thread.h"
#include "../core/debug_session.h"
#include "../core/debug_session_cam_deep.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/samp_detect.h"

#include <intrin.h>

namespace mc::input {

namespace {

using GetRawInputDataFn = UINT(WINAPI *)(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData,
                                         PUINT pcbSize, UINT cbSizeHeader);
GetRawInputDataFn g_origGetRawInputData = nullptr;
RawPacketReaders  g_packetReaders;

UINT WINAPI hkGetRawInputData(HRAWINPUT hRawInput, UINT uiCommand, LPVOID pData,
                              PUINT pcbSize, UINT cbSizeHeader)
{
	const UINT ret = g_origGetRawInputData
		? g_origGetRawInputData(hRawInput, uiCommand, pData, pcbSize, cbSizeHeader)
		: static_cast<UINT>(-1);
	if (uiCommand == RID_INPUT && pData != nullptr && ret != static_cast<UINT>(-1) &&
	    ret >= sizeof(RAWINPUTHEADER)) {
		auto &inst = RawInputThread::Instance();
		if (inst.IsRunning() && g_packetReaders.IsFirstRead(hRawInput, _ReturnAddress(), GetMessageTime(), *static_cast<const RAWINPUT *>(pData)))
			inst.ObserveRawInputPacket(static_cast<const RAWINPUT *>(pData));
	}
	return ret;
}

} // namespace

bool RawPacketReaders::IsFirstRead(HRAWINPUT handle, const void *caller, LONG time, const RAWINPUT &ri)
{
	if (ri.header.dwType != RIM_TYPEMOUSE) return false;
	AcquireSRWLockExclusive(&m_lock);
	const bool repeated = m_caller && caller != m_caller && handle == m_handle && time == m_time &&
	                      memcmp(&m_mouse, &ri.data.mouse, sizeof(m_mouse)) == 0;
	if (!repeated) {
		m_handle = handle;
		m_caller = caller;
		m_time   = time;
		m_mouse  = ri.data.mouse;
	}
	ReleaseSRWLockExclusive(&m_lock);
	return !repeated;
}

RawInputThread &RawInputThread::Instance()
{
	static RawInputThread s_inst;
	return s_inst;
}

bool RawInputThread::Start(HWND gameHwnd)
{
	m_gameHwnd.store(gameHwnd, std::memory_order_release);
	LARGE_INTEGER fq{};
	QueryPerformanceFrequency(&fq);
	m_qpcFreq = fq.QuadPart;
	bool expected = false;
	if (!m_running.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
		return true;

	if (!g_origGetRawInputData) {
		HMODULE hUser32 = GetModuleHandleA("user32.dll");
		if (!hUser32 || !PatchExportJump5(hUser32, "GetRawInputData",
		                                  reinterpret_cast<void *>(&hkGetRawInputData),
		                                  reinterpret_cast<void **>(&g_origGetRawInputData))) {
			m_running.store(false, std::memory_order_release);
			LogWarn("RawInputThread: user32!GetRawInputData hook failed -> sub-tick camera disabled");
			return false;
		}
	}
	LogInfo("RawInputThread: passive GetRawInputData observer armed (zero dinput8 conflict)");
	return true;
}

void RawInputThread::Stop()
{
	m_running.store(false, std::memory_order_release);
	ResetAbsoluteInput();
}

bool RawInputThread::IsGameFocused() const
{
	HWND hwnd = m_gameHwnd.load(std::memory_order_acquire);
	if (!hwnd) return false;
	HWND fg = GetForegroundWindow();
	return fg == hwnd && IsIconic(hwnd) == FALSE;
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
	if (auto fn = m_d3dCursorFn.load(std::memory_order_acquire); fn && fn())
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
	if (!gateOk) {
		ResetAbsoluteInput();
		return;
	}

	InterlockedIncrement(&m_packetCount);
	const RAWMOUSE &m = ri->data.mouse;
	LONG dx = m.lLastX, dy = m.lLastY;
	if (m.usFlags & MOUSE_MOVE_ABSOLUTE) {
		const bool desk = (m.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
		const POINT size{ GetSystemMetrics(desk ? SM_CXVIRTUALSCREEN : SM_CXSCREEN),
		                  GetSystemMetrics(desk ? SM_CYVIRTUALSCREEN : SM_CYSCREEN) };
		const POINT pos{ MulDiv(m.lLastX, size.x, 65535), MulDiv(m.lLastY, size.y, 65535) };
		AcquireSRWLockExclusive(&m_absLock);
		// An absolute position can only be compared with the same device and coordinate space.
		const bool hadOrigin = m_absValid.exchange(true, std::memory_order_relaxed);
		const bool sameOrigin = hadOrigin && m_absDevice == ri->header.hDevice && m_absVirtualDesktop == desk &&
		                        m_absSize.x == size.x && m_absSize.y == size.y && !(m.usFlags & MOUSE_ATTRIBUTES_CHANGED);
		dx = sameOrigin ? pos.x - m_absOrigin.x : 0;
		dy = sameOrigin ? pos.y - m_absOrigin.y : 0;
		m_absOrigin = pos;
		m_absSize = size;
		m_absDevice = ri->header.hDevice;
		m_absVirtualDesktop = desk;
		ReleaseSRWLockExclusive(&m_absLock);
	} else if (m_absValid.load(std::memory_order_relaxed)) {
		ResetAbsoluteInput();
	}
	const bool moved = dx != 0 || dy != 0;
	int64_t pktQpc = 0;
	if (moved || mc::IsDebugSessionActive()) {
		LARGE_INTEGER rLi{}; QueryPerformanceCounter(&rLi);
		pktQpc = rLi.QuadPart;
		if (mc::IsDebugSessionActive()) {
			mc::DebugDeepRecordRawPacket(pktQpc, dx, dy);
		}
	}
	int32_t curX = 0, curY = 0;
	if (moved) {
		InterlockedExchangeAdd(&m_simDx, dx);
		InterlockedExchangeAdd(&m_simDy, dy);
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
		curX = m_rawX.load(std::memory_order_relaxed) + dx;
		curY = m_rawY.load(std::memory_order_relaxed) + dy;
		m_rawX.store(curX, std::memory_order_relaxed);
		m_rawY.store(curY, std::memory_order_relaxed);
		if (m_qpcFreq > 0 && pktQpc > 0) {
			const int64_t dt = (m_pktQpc > 0) ? (pktQpc - m_pktQpc) : 0;
			if (dt >= m_qpcFreq / 5000LL && dt <= (m_qpcFreq * 10LL) / 1000LL)
				m_pktPeriodQpc = (m_pktPeriodQpc > 0) ? ((m_pktPeriodQpc * 7LL + dt) / 8LL) : dt;
			m_lastDx = ((m_lastDx > 0 && dx < 0) || (m_lastDx < 0 && dx > 0)) ? 0 : dx;
			m_lastDy = ((m_lastDy > 0 && dy < 0) || (m_lastDy < 0 && dy > 0)) ? 0 : dy;
			m_pktQpc = pktQpc;
		}
		m_rawSeq.store(seq + 2u, std::memory_order_release);
	} else if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
		ReadTotalRaw(curX, curY);
	}
	if (m.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) {
		InterlockedOr(&m_latchMask, static_cast<long>(kBtnLmb));
		ClickState expected = ClickState::Empty;
		if (m_clickState.compare_exchange_strong(expected, ClickState::Writing, std::memory_order_acquire,
		                                         std::memory_order_relaxed)) {
			LARGE_INTEGER cLi{};
			QueryPerformanceCounter(&cLi);
			m_clickQpc = cLi.QuadPart;
			m_clickX = curX;
			m_clickY = curY;
			m_clickState.store(ClickState::Ready, std::memory_order_release);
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

void RawInputThread::ReadTotalRawSmooth(int64_t nowQpc, int64_t rtDtQpc, bool snapNow, float &outX, float &outY) const
{
	int32_t x = 0, y = 0, ldx = 0, ldy = 0;
	int64_t pQpc = 0, per = 0;
	for (;;) {
		const uint32_t s0 = m_rawSeq.load(std::memory_order_acquire);
		if (s0 & 1u) { YieldProcessor(); continue; }
		x    = m_rawX.load(std::memory_order_relaxed);
		y    = m_rawY.load(std::memory_order_relaxed);
		pQpc = m_pktQpc;
		per  = m_pktPeriodQpc;
		ldx  = m_lastDx;
		ldy  = m_lastDy;
		std::atomic_thread_fence(std::memory_order_acquire);
		if (s0 == m_rawSeq.load(std::memory_order_relaxed)) break;
	}
	outX = static_cast<float>(x);
	outY = static_cast<float>(y);
	if (snapNow || m_qpcFreq <= 0 || pQpc <= 0 || per <= 0 || (ldx == 0 && ldy == 0))
		return;
	if (m_clickState.load(std::memory_order_relaxed) != ClickState::Empty)
		return;
	const int64_t minPer = (m_qpcFreq * 14LL) / 10000LL; // >= 1.4 ms (<=500 Hz mice only; 1000-8000 Hz bypassed at 0.0 ms)
	const int64_t maxPer = (m_qpcFreq * 90LL) / 10000LL; // <= 9.0 ms
	if (per < minPer || per > maxPer)
		return;
	if (rtDtQpc > 0 && rtDtQpc * 10LL >= per * 14LL)
		return;
	const int64_t capPer = (per < (m_qpcFreq * 45LL) / 10000LL) ? per : ((m_qpcFreq * 45LL) / 10000LL);
	const int64_t age    = nowQpc - pQpc;
	if (age >= 0 && age < capPer && capPer > 0) {
		const float rem = 1.0f - static_cast<float>(static_cast<double>(age) / static_cast<double>(capPer));
		outX -= rem * static_cast<float>(ldx);
		outY -= rem * static_cast<float>(ldy);
	}
}

bool RawInputThread::ConsumeClickWatermark(int32_t &outClickX, int32_t &outClickY, int64_t *outClickQpc)
{
	if (m_clickState.load(std::memory_order_acquire) != ClickState::Ready)
		return false;
	outClickX = m_clickX;
	outClickY = m_clickY;
	if (outClickQpc) *outClickQpc = m_clickQpc;
	// Publishing Empty earlier lets a new click replace part or all of the sample being read.
	m_clickState.store(ClickState::Empty, std::memory_order_release);
	return true;
}

void RawInputThread::DrainSimMouse(int32_t &dx, int32_t &dy, uint32_t &latchedButtons)
{
	dx             = static_cast<int32_t>(InterlockedExchange(&m_simDx, 0));
	dy             = static_cast<int32_t>(InterlockedExchange(&m_simDy, 0));
	latchedButtons = static_cast<uint32_t>(InterlockedExchange(&m_latchMask, 0));
}

} // namespace mc::input
