// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0.
#pragma once

#include <stdint.h>

namespace mc {

struct AmazingStartupExtent {
	uint32_t width;
	uint32_t height;
	bool operator==(const AmazingStartupExtent &) const = default;
};

AmazingStartupExtent FitAmazingStartupExtent(AmazingStartupExtent requested, AmazingStartupExtent client);
void PlanAmazingCameraExtent(AmazingStartupExtent requested, AmazingStartupExtent fitted);
void UninstallAmazingCameraExtent();

// Keeps user32!GetClientRect non-zero for Amazing Online's minimized game HWND so CEF's background
// CefRenderWidgetHostViewOSR::GetScreenInfo() never aborts on CHECK_GT(view_rect.width, 0) while
// real SW_MINIMIZE lets Alt+Tab and Win+D minimize the game cleanly.
bool InstallAmazingClientRectGuard(void *hwnd, uint32_t width, uint32_t height);
void UpdateAmazingClientRectTarget(void *hwnd, uint32_t width, uint32_t height) noexcept;
bool IsAmazingClientRectGuarded() noexcept;
void UninstallAmazingClientRectGuard() noexcept;

} // namespace mc
