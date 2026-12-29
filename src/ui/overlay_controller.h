// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/samp_detect.h"

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

namespace mc::ui {

void InitOverlayController();
void SetOverlayCursorContext(HWND hwnd, bool (*extD3dCursorVisFn)());
void TickOverlayController();
void ShutdownOverlayController();

// Returns true if the message was consumed by the ModernCore overlay / settings drawer.
bool HandleOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Publishes the clickable HUD Telegram link rect from the renderer (in swapchain coordinates).
void SetHudTgLinkRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t sw, int32_t sh);
bool IsHudTgLinkHovered();

// Coalesces high-polling (1000-8000 Hz) WM_MOUSEMOVE bursts in WH_GETMESSAGE so GTA:SA's
// unbounded while(PeekMessageA(..., PM_REMOVE | PM_NOYIELD)) loop cannot livelock when
// downstream WndProc chains exceed the mouse interval (#472).
// Never drops clicks, button-state transitions (wParam changes), or moves while the F12 menu is open.
constexpr bool ShouldCoalesceQueuedMouseMove(bool menuOpen, bool cursorVisible,
                                             uint64_t nowUs, uint64_t lastPassUs,
                                             uintptr_t curWParam, uintptr_t lastWParam) noexcept
{
	if (menuOpen) return false;
	if (lastPassUs == 0u || nowUs < lastPassUs) return false;
	if (curWParam != lastWParam) return false;
	const uint64_t minIntervalUs = cursorVisible ? 4000ull : 16000ull;
	return (nowUs - lastPassUs) < minIntervalUs;
}

struct WinMainPumpState {
	uint64_t pumpStartUs      = 0u;
	uint32_t mouseOrNullCount = 0u;
};

constexpr bool IsWinMainPumpMouseOrNullMsg(uint32_t msg) noexcept
{
	return msg == WM_MOUSEMOVE || msg == WM_NCMOUSEMOVE || msg == WM_NULL;
}

// Yields GTA:SA WinMain's unbounded while(PeekMessageA(..., PM_REMOVE | PM_NOYIELD)) loop back
// to Idle() after a WM_MOUSEMOVE/WM_NULL once no higher-priority messages (keys, clicks, posted,
// sent, hotkeys) are queued, or after a 2 ms mouse-storm budget (#472).
constexpr bool ShouldYieldWinMainPump(const WinMainPumpState &st,
                                      uint64_t nowUs,
                                      bool highPriorityPending) noexcept
{
	if (st.mouseOrNullCount == 0u) return false;
	if (!highPriorityPending) return true;
	return st.mouseOrNullCount >= 2u && st.pumpStartUs != 0u && nowUs >= st.pumpStartUs &&
	       (nowUs - st.pumpStartUs) >= 2000ull;
}

constexpr void UpdateWinMainPumpState(WinMainPumpState &st,
                                      bool peekReturnedTrue,
                                      uint32_t msg,
                                      uint64_t nowUs) noexcept
{
	if (!peekReturnedTrue || msg == WM_QUIT) {
		st.pumpStartUs      = 0u;
		st.mouseOrNullCount = 0u;
		return;
	}
	if (st.pumpStartUs == 0u || nowUs < st.pumpStartUs)
		st.pumpStartUs = nowUs;
	if (IsWinMainPumpMouseOrNullMsg(msg))
		++st.mouseOrNullCount;
}

// Internal hooks between overlay_controller.cpp and overlay_commands.cpp.
bool TryRegisterMcCommand();
bool IsMcCommandRegistered();
SampCommandEditResult ApplyMcCommandName(const char *name);
void ToggleOverlayMenu();

} // namespace mc::ui
