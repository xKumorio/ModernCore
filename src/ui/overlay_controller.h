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

// Internal hooks between overlay_controller.cpp and overlay_commands.cpp.
bool TryRegisterMcCommand();
bool IsMcCommandRegistered();
SampCommandEditResult ApplyMcCommandName(const char *name);
void ToggleOverlayMenu();

} // namespace mc::ui
