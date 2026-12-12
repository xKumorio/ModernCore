// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

#include <stdint.h>
#include <windows.h>

namespace mc::ui {

constexpr int32_t kMenuRowCount  = 8;
constexpr int32_t kPanelWidth    = 480;
constexpr int32_t kHeaderHeight  = 64;
constexpr int32_t kSectionHeight = 26;
constexpr int32_t kRowHeight     = 33;
constexpr int32_t kDescHeight    = 96;
constexpr int32_t kFooterHeight  = 58;
constexpr int32_t kPanelPadX     = 24;
constexpr int32_t kTgBtnHitId    = 100; // Special hit-test ID for footer Telegram button

// Computes the exact screen-Y top coordinate of menu row `row` (0..kMenuRowCount-1) inside the right-docked drawer.
int32_t GetMenuRowTopY(int32_t row);

// Returns section header text if row `row` starts a new visual section, else nullptr.
const char *GetMenuSectionBeforeRow(int32_t row);

// Initializes UI controller state from Config (HudEnabled) and registers /mc once SA-MP CInput is ready.
void InitOverlayController();
void SetOverlayCursorContext(HWND hwnd, bool (*d3dCursorVisFn)());
void TickOverlayController(); // Called on SimThread to defer /mc command registration & chat greeting.
void ShutdownOverlayController();

// WndProc message filter registered on d3d9_bridge: handles F9/F10/F11 hotkeys and Settings Drawer mouse/keyboard.
bool HandleOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Atomic HUD Telegram link bounding box in backbuffer pixels (written on RenderThread, read on Sim/WndProc thread).
void SetHudTgLinkRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t sw, int32_t sh);
bool IsHudTgLinkHovered();

// Formats a row's display label, description & current value for the Settings Drawer renderer.
const char *GetMenuRowLabel(int32_t row);
const char *GetMenuRowDesc1(int32_t row);
const char *GetMenuRowDesc2(int32_t row);
void        FormatMenuRowValue(int32_t row, char *outBuf, size_t outCap, bool &outIsAccent, bool &outIsStepper);

} // namespace mc::ui
