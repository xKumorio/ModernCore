// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "overlay_controller.h"
#include "../core/version.h"
#include "overlay_model.h"
#include "numeric_edit.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/debug_session.h"
#include "../core/gta_addrs.h"
#include "../core/issue_reporter.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/samp_detect.h"
#include "../core/telemetry.h"
#include "../input/camera_1000hz.h"
#include "../input/raw_input_thread.h"

#include <atomic>
#include <math.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windowsx.h>

namespace mc::ui {

namespace {

static constexpr const char kTgUrl[] = "https://t.me/softik_inquisitor";
static constexpr const char *const kSocialUrls[4] = {
	"https://t.me/softik_inquisitor",
	"https://www.youtube.com/@softikq",
	"https://www.tiktok.com/@softik_inquisitor",
	"https://discord.gg/a9tQ66UfpX",
};

using D3DCursorVisFn = bool (*)();

HWND                   g_gameHwnd          = nullptr;
D3DCursorVisFn         g_extD3dCursorVisFn = nullptr;
HHOOK                  g_getMsgHook        = nullptr;
bool                   g_cmdRegDone        = false;
bool                   g_welcomeSent       = false;
ULONGLONG              g_spawnedAtMs       = 0;
ULONGLONG              g_lastToggleMs      = 0;
ULONGLONG              g_swallowEscUntilMs = 0;

DrawerRenderState      g_st{};
bool                   g_f12PollWasDown    = false;
uint32_t               g_bindChord[Config::kMaxHudToggleKeys]{};
uint8_t                g_bindChordCount    = 0u;
uint32_t               g_swallowComboUpVk  = 0u;

// Balanced, CEF/SA-MP-safe cursor & GTA mouse lock state (MainThread only).
bool                   g_cursorLocked      = false;
bool                   g_patchedGtaMouse   = false;
bool                   g_patched6194A0     = false;
bool                   g_extUiAtLock       = false;
int                    g_cursorShowAdds    = 0;
int                    g_hideCursorFrames  = 0;
uint8_t                g_orig541DF5[5]     = {};
uint8_t                g_orig53F417[5]     = {};
uint8_t                g_orig53F41F[4]     = {};
uint8_t                g_orig6194A0[1]     = {};

std::atomic<int32_t>   g_hudTgX0{ 0 }, g_hudTgY0{ 0 }, g_hudTgX1{ 0 }, g_hudTgY1{ 0 }, g_hudTgSw{ 0 }, g_hudTgSh{ 0 };
std::atomic<bool>      g_hudTgHovered{ false };
std::atomic<ULONGLONG> g_lastTgOpenMs{ 0 };

void PublishState()
{
	g_st.hudVisible = UiIsHudVisible();
	strcpy_s(g_st.hudToggleKeyName, g_cfg.hudToggleKeyName);
	strcpy_s(g_st.chatCommandName, g_cfg.chatCommandName);
	PublishDrawerRenderState(g_st);
}

bool IsOwnForeground()
{
	HWND fg = GetForegroundWindow();
	DWORD fgPid = 0;
	if (fg) GetWindowThreadProcessId(fg, &fgPid);
	return fgPid == GetCurrentProcessId();
}

bool IsExternalUiActive()
{
	if (SampIsUiActive()) return true;
	if (g_extD3dCursorVisFn && g_extD3dCursorVisFn()) return true;
	return false;
}

bool IsCursorVisibleNow()
{
	if (UiIsMenuOpen()) return true;
	if (IsExternalUiActive()) return true;
	CURSORINFO ci{};
	ci.cbSize = sizeof(ci);
	return GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0) && (ci.hCursor != nullptr);
}

void SetDiMouseAcquired(bool acquire)
{
	if (!IsGta10US()) return;
	__try {
		auto *psGlobal = *reinterpret_cast<uint8_t *const *>(gta::kPsGlobalPtr);
		if (!psGlobal) return;
		void *mouse = *reinterpret_cast<void *const *>(psGlobal + 0x1Cu);
		if (!mouse) return;
		void **vt = *reinterpret_cast<void ***>(mouse);
		const int slot = acquire ? (0x1C / 4) : (0x20 / 4); // Acquire / Unacquire
		if (!vt || !vt[slot]) return;
		reinterpret_cast<HRESULT(STDMETHODCALLTYPE *)(void *)>(vt[slot])(mouse);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

void EnsureCursorVisibleBalanced()
{
	g_hideCursorFrames = 0;
	CURSORINFO ci{};
	ci.cbSize = sizeof(ci);
	const bool alreadyVis = GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0);
	if (!alreadyVis) {
		for (int i = 0; i < 16; ++i) {
			const int cnt = ShowCursor(TRUE);
			++g_cursorShowAdds;
			if (cnt >= 0) break;
		}
	}
}

void RestoreCursorVisibilityBalanced(bool extUiNow)
{
	if (extUiNow) {
		// External UI (SA-MP chat/dialog, Amazing/Arizona CEF, ImGui) needs cursor visible -> never hide it.
		g_cursorShowAdds   = 0;
		g_hideCursorFrames = 0;
		return;
	}
	while (g_cursorShowAdds > 0) {
		ShowCursor(FALSE);
		--g_cursorShowAdds;
	}
	CURSORINFO ci{};
	ci.cbSize = sizeof(ci);
	if (GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0)) {
		for (int i = 0; i < 8; ++i) {
			if (ShowCursor(FALSE) < 0) break;
		}
	}
	SetCursor(nullptr);
	g_hideCursorFrames = 4;
}

HCURSOR PickMenuCursor()
{
	static HCURSOR s_arrow = LoadCursorA(nullptr, IDC_ARROW);
	static HCURSOR s_hand  = LoadCursorA(nullptr, IDC_HAND);
	static HCURSOR s_ibeam = LoadCursorA(nullptr, IDC_IBEAM);
	if (g_st.editRow >= 0 && g_st.hoverInputRow == g_st.editRow)
		return s_ibeam;
	if (g_st.hoverInputRow >= 0)
		return s_ibeam;
	if (g_st.dragRow >= 0 || g_st.hoverInfoRow >= 0 || g_st.hoverSocialIdx >= 0 || g_st.hoverRow >= 0)
		return s_hand;
	if (g_hudTgHovered.load(std::memory_order_relaxed))
		return s_hand;
	return s_arrow;
}

void RestoreGtaMousePatches()
{
	static constexpr uint8_t kNop5[5]  = { 0x90, 0x90, 0x90, 0x90, 0x90 };
	static constexpr uint8_t kSkip4[4] = { 0x33, 0xC0, 0x0F, 0x84 };
	static constexpr uint8_t kRet1[1]  = { 0xC3 };
	// Only overwrite sites that still hold our injected bytes (never clobber SA-MP/CEF patches).
	PatchBytes(gta::kPadMouseLock3, kNop5, g_orig541DF5, 5);
	PatchBytes(gta::kPadMouseLock1, kNop5, g_orig53F417, 5);
	PatchBytes(gta::kPadMouseLock2, kSkip4, g_orig53F41F, 4);
	if (g_patched6194A0) {
		PatchBytes(gta::kRsMouseSetPos, kRet1, g_orig6194A0, 1);
		g_patched6194A0 = false;
	}
	__try {
		*reinterpret_cast<uint32_t *>(gta::kPadMouseDeltaX) = 0;
		*reinterpret_cast<uint32_t *>(gta::kPadMouseDeltaY) = 0;
		reinterpret_cast<void(__cdecl *)()>(gta::kPadClearMouseHistory)();
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	SetDiMouseAcquired(true);
	g_patchedGtaMouse = false;
	g_extUiAtLock     = false;
}

void TryPatchGtaMouseForMenu(bool extUiNow)
{
	if (g_patchedGtaMouse || !IsGta10US()) return;
	uint8_t cur541DF5[5]{}, cur53F417[5]{}, cur53F41F[4]{}, cur6194A0[1]{};
	if (!SafeReadBytes(reinterpret_cast<const void *>(gta::kPadMouseLock3), cur541DF5, 5) ||
	    !SafeReadBytes(reinterpret_cast<const void *>(gta::kPadMouseLock1), cur53F417, 5) ||
	    !SafeReadBytes(reinterpret_cast<const void *>(gta::kPadMouseLock2), cur53F41F, 4) ||
	    !SafeReadBytes(reinterpret_cast<const void *>(gta::kRsMouseSetPos), cur6194A0, 1))
		return;
	// Only patch GTA mouse lock when SA-MP / CEF hasn't already NOPed 0x53F417 or 0x541DF5.
	// Do NOT gate on IsExternalUiActive(): if a 3rd-party client/mod (e.g. ExsellentClient,
	// SAMPFUNCS, ImGui) leaves D3D9 ShowCursor(TRUE) or a UI flag set while GTA's mouse sites
	// are still live, skipping this leaves the cursor stuck at screen center and camera spinning.
	const bool alreadyLockedByMod = (cur53F417[0] == 0x90u || cur541DF5[0] == 0x90u);
	if (alreadyLockedByMod) return;
	memcpy(g_orig541DF5, cur541DF5, 5);
	memcpy(g_orig53F417, cur53F417, 5);
	memcpy(g_orig53F41F, cur53F41F, 4);
	memcpy(g_orig6194A0, cur6194A0, 1);

	static constexpr uint8_t kNop5[5]  = { 0x90, 0x90, 0x90, 0x90, 0x90 };
	static constexpr uint8_t kSkip4[4] = { 0x33, 0xC0, 0x0F, 0x84 };
	static constexpr uint8_t kRet1[1]  = { 0xC3 };
	PatchBytes(gta::kPadMouseLock3, cur541DF5, kNop5, 5);
	PatchBytes(gta::kPadMouseLock1, cur53F417, kNop5, 5);
	PatchBytes(gta::kPadMouseLock2, cur53F41F, kSkip4, 4);
	// Vanilla GTA:SA 1.0 US RsMouseSetPos (0x006194A0) is a 5-byte tail-jump `E9 4B BF 12 00`
	// (`jmp psMouseSetPos`). Replacing only byte 0 (`E9 -> C3`) matches SA-MP's own cursor lock
	// and preserves bytes 1..4 (vanilla target or external detour rel32) intact on restore.
	g_patched6194A0 = (cur6194A0[0] != 0xC3u) &&
	                  PatchBytes(gta::kRsMouseSetPos, cur6194A0, kRet1, 1);
	__try {
		*reinterpret_cast<uint32_t *>(gta::kPadMouseDeltaX) = 0;
		*reinterpret_cast<uint32_t *>(gta::kPadMouseDeltaY) = 0;
		reinterpret_cast<void(__cdecl *)()>(gta::kPadClearMouseHistory)(); // CPad::ClearMouseHistory
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	SetDiMouseAcquired(false);
	g_extUiAtLock     = extUiNow;
	g_patchedGtaMouse = true;
}

void ApplyMenuCursorLock(bool lock)
{
	if (lock == g_cursorLocked) {
		if (lock) {
			TryPatchGtaMouseForMenu(IsExternalUiActive());
			ClipCursor(nullptr);
			SetCursor(PickMenuCursor());
		} else {
			if (g_patchedGtaMouse && IsGta10US() && (!IsExternalUiActive() || g_extUiAtLock))
				RestoreGtaMousePatches();
			if (g_hideCursorFrames > 0) {
				--g_hideCursorFrames;
				if (!IsExternalUiActive())
					SetCursor(nullptr);
				else
					g_hideCursorFrames = 0;
			}
		}
		return;
	}

	mc::input::Camera1000Hz::Instance().SetUiCursorActive(lock);

	if (lock) {
		TryPatchGtaMouseForMenu(IsExternalUiActive());
		ClipCursor(nullptr);
		EnsureCursorVisibleBalanced();
		SetCursor(PickMenuCursor());
	} else {
		if (g_gameHwnd && GetCapture() == g_gameHwnd)
			ReleaseCapture();
		const bool extUiNow  = IsExternalUiActive();
		const bool keepExtUi = extUiNow && !g_extUiAtLock;
		if (g_patchedGtaMouse && IsGta10US() && !keepExtUi) {
			RestoreGtaMousePatches();
		}
		RestoreCursorVisibilityBalanced(keepExtUi);
	}
	g_cursorLocked = lock;
}

bool IsLocalPlayerSpawned()
{
	if (!IsGta10US()) return true;
	__try {
		if (*reinterpret_cast<const int *>(gta::kGameState) != 9 || *reinterpret_cast<const uint8_t *>(gta::kFrontEndMenuActive) != 0) return false;
		const auto *ped = *reinterpret_cast<const uint8_t *const *>(gta::kPlayersArrayPed);
		if (!ped || *reinterpret_cast<const float *>(ped + 0x540u) <= 0.0f) return false;
		const auto *cObj = reinterpret_cast<const uint8_t *>(gta::kTheCamera);
		if (cObj[0x03Du] != 0) return false;
		const uint8_t *cam = cObj + 0x174u + static_cast<size_t>((cObj[0x059u] < 3u) ? cObj[0x059u] : 0u) * 0x238u;
		const int16_t mode = *reinterpret_cast<const int16_t *>(cam + 0x00Cu);
		return mode != 0 && mode != 15 && *reinterpret_cast<const void *const *>(cam + 0x21Cu) != nullptr;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void TryOpenUrl(const char *url)
{
	if (!url || !url[0]) return;
	const ULONGLONG now  = GetTickCount64();
	const ULONGLONG prev = g_lastTgOpenMs.load(std::memory_order_relaxed);
	if (prev != 0u && (now - prev) < 600u) return;
	g_lastTgOpenMs.store(now, std::memory_order_relaxed);
	ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

void TryOpenTgUrl()
{
	TryOpenUrl(kTgUrl);
}

bool MapClientToSwap(HWND hwnd, int32_t cx, int32_t cy, float &outX, float &outY, uint32_t &outSw, uint32_t &outSh)
{
	RECT rc{};
	if (!hwnd || !GetClientRect(hwnd, &rc)) return false;
	const int32_t cw = rc.right - rc.left;
	const int32_t ch = rc.bottom - rc.top;
	if (cw <= 0 || ch <= 0) return false;
	GetOverlaySwapSize(outSw, outSh);
	if (outSw == 0u || outSh == 0u) {
		outSw = static_cast<uint32_t>(cw);
		outSh = static_cast<uint32_t>(ch);
	}
	outX = static_cast<float>(cx) * (static_cast<float>(outSw) / static_cast<float>(cw));
	outY = static_cast<float>(cy) * (static_cast<float>(outSh) / static_cast<float>(ch));
	return true;
}

bool BuildCurrentLayout(uint32_t sw, uint32_t sh, DrawerLayout &lo)
{
	if (sw < 64u || sh < 64u) return false;
	float lblW[kSettingCount]{};
	const bool hasLbl = GetOverlayLabelWidths(lblW, sw, sh);
	ComputeDrawerLayout(sw, sh, lo, hasLbl ? lblW : nullptr);
	return true;
}

bool HitTestHudTg(HWND hwnd, int32_t cx, int32_t cy)
{
	if (!UiIsHudVisible()) return false;
	const int32_t x0 = g_hudTgX0.load(std::memory_order_relaxed);
	const int32_t y0 = g_hudTgY0.load(std::memory_order_relaxed);
	const int32_t x1 = g_hudTgX1.load(std::memory_order_relaxed);
	const int32_t y1 = g_hudTgY1.load(std::memory_order_relaxed);
	const int32_t sw = g_hudTgSw.load(std::memory_order_relaxed);
	const int32_t sh = g_hudTgSh.load(std::memory_order_relaxed);
	if (x1 <= x0 || y1 <= y0 || sw <= 0 || sh <= 0) return false;
	int32_t mx = cx, my = cy;
	RECT rc{};
	if (hwnd && GetClientRect(hwnd, &rc)) {
		const int32_t cw = rc.right - rc.left;
		const int32_t ch = rc.bottom - rc.top;
		if (cw > 0 && ch > 0 && (cw != sw || ch != sh)) {
			mx = static_cast<int32_t>((static_cast<int64_t>(cx) * sw) / cw);
			my = static_cast<int32_t>((static_cast<int64_t>(cy) * sh) / ch);
		}
	}
	return mx >= (x0 - 4) && mx <= (x1 + 4) && my >= (y0 - 5) && my <= (y1 + 8);
}

void CommitActiveEdit(bool saveNow)
{
	if (g_st.editRow < 0) return;
	const int32_t row = g_st.editRow;
	g_st.editRow = -1;
	g_st.editSelectAll = false;
	if (row == static_cast<int32_t>(SettingId::ChatCommand)) {
		g_st.chatCommandResult = ApplyMcCommandName(g_st.editBuf);
		if (g_st.chatCommandResult == SampCommandEditResult::Applied && saveNow) SaveConfig();
	} else if (g_st.editLen > 0) {
		CommitSettingNumericText(row, g_st.editBuf, saveNow);
	}
	g_st.editBuf[0] = '\0';
	g_st.editLen = 0;
}

void CancelActiveEdit()
{
	g_st.editRow       = -1;
	g_st.editSelectAll = false;
	g_st.editBuf[0]    = '\0';
	g_st.editLen       = 0;
}

void BeginEditRow(int32_t row)
{
	if (row < 0 || row >= kSettingCount) return;
	const auto kind = GetSettingDesc(row).kind;
	if (kind == ControlKind::CommandName) {
		strcpy_s(g_st.editBuf, g_cfg.chatCommandName);
		g_st.chatCommandResult = SampCommandEditResult::Applied;
	} else if (kind == ControlKind::SliderInt) {
		FormatSettingNumericEditSeed(row, g_st.editBuf, sizeof(g_st.editBuf));
	} else {
		return;
	}
	g_st.editRow = row;
	g_st.editLen = static_cast<int32_t>(strlen(g_st.editBuf));
	g_st.editSelectAll = true;
	g_st.editCaretTickMs = GetTickCount64();
}

bool IsModifierVk(uint32_t vk)
{
	return vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU;
}

bool IsBindableMenuVk(uint32_t vk)
{
	vk = NormalizeComboVk(vk);
	if ((vk >= VK_F1 && vk <= VK_F24) ||
	    (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') ||
	    (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9))
		return true;
	switch (vk) {
	case VK_CONTROL: case VK_SHIFT: case VK_MENU:
	case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END:
	case VK_PRIOR: case VK_NEXT: case VK_PAUSE: case VK_SCROLL:
	case VK_OEM_3: case VK_OEM_MINUS: case VK_OEM_PLUS:
	case VK_MULTIPLY: case VK_ADD: case VK_SUBTRACT: case VK_DECIMAL: case VK_DIVIDE:
		return true;
	default:
		return false;
	}
}

void CancelBindChord()
{
	g_st.bindingKey = false;
	g_bindChordCount = 0u;
	g_bindChord[0] = g_bindChord[1] = g_bindChord[2] = 0u;
	g_st.bindPreview[0] = '\0';
}

void CommitBindChord(ULONGLONG now)
{
	if (g_bindChordCount == 0u) {
		CancelBindChord();
		return;
	}
	SetHudToggleCombo(g_bindChord, g_bindChordCount);
	SaveConfig();
	CancelBindChord();
	g_f12PollWasDown = true;
	g_lastToggleMs = now;
	PublishState();
	LogInfo("OverlayMenu: MenuHotkey=%s (keys=%u)", g_cfg.hudToggleKeyName, static_cast<unsigned>(g_cfg.hudToggleVkCount));
}

uint8_t ResolveActiveToggleCombo(uint32_t outVks[Config::kMaxHudToggleKeys])
{
	outVks[0] = outVks[1] = outVks[2] = 0u;
	if (g_cfg.hudToggleVkCount >= 2u && g_cfg.hudToggleVkCount <= Config::kMaxHudToggleKeys &&
	    g_cfg.hudToggleVk == g_cfg.hudToggleVks[g_cfg.hudToggleVkCount - 1u]) {
		memcpy(outVks, g_cfg.hudToggleVks, sizeof(uint32_t) * g_cfg.hudToggleVkCount);
		return g_cfg.hudToggleVkCount;
	}
	if (g_cfg.hudToggleVk == 0u) return 0u;
	outVks[0] = NormalizeComboVk(g_cfg.hudToggleVk);
	return 1u;
}

bool ComboContainsVk(const uint32_t *vks, uint8_t count, uint32_t vk)
{
	for (uint8_t i = 0u; i < count; ++i)
		if (vks[i] == vk) return true;
	return false;
}

bool IsComboActiveNow(const uint32_t *vks, uint8_t count, uint32_t justPressedVk, bool altFlagFromLp, bool useAltFlag)
{
	if (count == 0u) return false;
	for (uint8_t i = 0u; i < count; ++i) {
		if (vks[i] == justPressedVk) continue;
		if ((GetAsyncKeyState(static_cast<int>(vks[i])) & 0x8000) == 0) return false;
	}
	const bool usesAlt = ComboContainsVk(vks, count, VK_MENU);
	if (!usesAlt) {
		const bool altDown = useAltFlag ? altFlagFromLp : ((GetKeyState(VK_MENU) & 0x8000) != 0);
		if (altDown) return false;
	}
	return true;
}

// Suppress non-function-key bindings (letters, DEL/INS/HOME/END, modifier chords) while chat, dialogs,
// Arizona _chat.asi / CEF cursor, or GTA input lock is active (#327). Pure F1-F12 (e.g. default F12)
// stays available over login dialogs and chat so the menu remains reachable.
bool IsChatOrUiInputBlockingOpen()
{
	if (IsExternalUiActive() || IsGtaInputLocked()) return true;
	if (g_gameHwnd && IsWindow(g_gameHwnd)) {
		CURSORINFO ci{};
		ci.cbSize = sizeof(ci);
		if (GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0) && (ci.hCursor != nullptr))
			return true;
	}
	return false;
}

bool IsTypingToggleCombo(const uint32_t *vks, uint8_t count)
{
	if (count == 0u || UiIsMenuOpen()) return false;
	if (count == 1u && vks[0] >= VK_F1 && vks[0] <= VK_F12) return false;
	return IsChatOrUiInputBlockingOpen();
}

void SetMenuOpen(bool open)
{
	const bool prev = UiIsMenuOpen();
	if (prev == open) return;
	const ULONGLONG now = GetTickCount64();
	g_lastToggleMs = now;
	if (!open) {
		CommitActiveEdit(true);
		CancelBindChord();
		if (g_st.dragRow >= 0) {
			g_st.dragRow = -1;
			SaveConfig();
		}
		g_st.hoverRow       = -1;
		g_st.hoverInfoRow   = -1;
		g_st.hoverInputRow  = -1;
		g_st.hoverSegIdx    = -1;
		g_st.hoverSocialIdx = -1;
		g_st.resetConfirmUntilMs = 0u;
	} else {
		// Seed mouse position immediately so hover state is crisp on the very first frame.
		HWND hwnd = (g_gameHwnd && IsWindow(g_gameHwnd)) ? g_gameHwnd : GetForegroundWindow();
		POINT pt{};
		if (hwnd && GetCursorPos(&pt) && ScreenToClient(hwnd, &pt)) {
			uint32_t sw = 0u, sh = 0u;
			MapClientToSwap(hwnd, pt.x, pt.y, g_st.mouseX, g_st.mouseY, sw, sh);
		}
	}
	g_st.menuOpen = open;
	g_st.openToggleTickMs = now;
	UiSetMenuOpen(open);
	ApplyMenuCursorLock(open);
	PublishState();
	LogInfo("OverlayMenu: %s (%s)", open ? "opened" : "closed", g_cfg.hudToggleKeyName);
}

void UpdateHoverAt(const DrawerLayout &lo, float mx, float my)
{
	g_st.mouseX         = mx;
	g_st.mouseY         = my;
	g_st.hoverRow       = -1;
	g_st.hoverInfoRow   = -1;
	g_st.hoverInputRow  = -1;
	g_st.hoverSegIdx    = -1;
	g_st.hoverSocialIdx = -1;
	for (int32_t s = 0; s < 4; ++s) {
		if (lo.socialRect[s].Contains(mx, my)) {
			g_st.hoverSocialIdx = s;
			return;
		}
	}

	for (int32_t i = 0; i < kSettingCount; ++i) {
		const RowLayout &rl = lo.rows[i];
		if (!rl.rowRect.Contains(mx, my)) continue;
		g_st.hoverRow = i;
		const SettingDescriptor &d = GetSettingDesc(i);
		// Generous 4px halo around the circular (i) badge so hovering feels effortless.
		UiRect infoHit{ rl.infoRect.x - 4.0f, rl.infoRect.y - 4.0f, rl.infoRect.w + 8.0f, rl.infoRect.h + 8.0f };
		if (rl.infoRect.w > 0.0f && infoHit.Contains(mx, my)) {
			g_st.hoverInfoRow = i;
			return;
		}
		if ((d.kind == ControlKind::SliderInt || d.kind == ControlKind::CommandName) && rl.inputRect.Contains(mx, my)) {
			g_st.hoverInputRow = i;
			return;
		}
		if (d.kind == ControlKind::Segment3) {
			constexpr int32_t cnt = 3;
			for (int32_t k = 0; k < cnt; ++k) {
				if (rl.segRect[k].Contains(mx, my)) {
					g_st.hoverSegIdx = k;
					return;
				}
			}
		}
		return;
	}
}

void ApplySliderAtX(int32_t row, const DrawerLayout &lo, float mx, bool persistNow)
{
	if (row < 0 || row >= kSettingCount) return;
	const UiRect &tr = lo.rows[row].trackRect;
	if (tr.w <= 1.0f) return;
	float frac = (mx - tr.x) / tr.w;
	if (frac < 0.0f) frac = 0.0f;
	if (frac > 1.0f) frac = 1.0f;
	const uint32_t val = SettingSliderFracToValue(row, frac);
	ApplySettingUint(row, val, persistNow);
}

bool HandleMenuMouseMsg(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	float mx = 0.0f, my = 0.0f;
	uint32_t sw = 0u, sh = 0u;
	if (msg == WM_MOUSEWHEEL) {
		POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
		ScreenToClient(hwnd, &pt);
		if (!MapClientToSwap(hwnd, pt.x, pt.y, mx, my, sw, sh)) return true;
	} else {
		if (!MapClientToSwap(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), mx, my, sw, sh)) return true;
	}
	DrawerLayout lo{};
	if (!BuildCurrentLayout(sw, sh, lo)) return true;

	if (msg == WM_MOUSEMOVE) {
		g_hudTgHovered.store(HitTestHudTg(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)), std::memory_order_relaxed);
		UpdateHoverAt(lo, mx, my);
		if (g_st.dragRow >= 0) {
			ApplySliderAtX(g_st.dragRow, lo, mx, false);
		}
		SetCursor(PickMenuCursor());
		PublishState();
		return true;
	}

	if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
		UpdateHoverAt(lo, mx, my);
		if (HitTestHudTg(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
			TryOpenTgUrl();
			return true;
		}
		for (int32_t s = 0; s < 4; ++s) {
			if (lo.socialRect[s].Contains(mx, my)) {
				TryOpenUrl(kSocialUrls[s]);
				return true;
			}
		}
		if (!lo.panelRect.Contains(mx, my)) {
			if (g_st.bindingKey) {
				CancelBindChord();
				PublishState();
			} else if (g_st.editRow >= 0) {
				CommitActiveEdit(true);
				PublishState();
			} else {
				SetMenuOpen(false);
			}
			return true;
		}

		// Check if user clicked into a numeric input box.
		for (int32_t i = 0; i < kSettingCount; ++i) {
			const SettingDescriptor &d = GetSettingDesc(i);
			const RowLayout &rl = lo.rows[i];
			if ((d.kind == ControlKind::SliderInt || d.kind == ControlKind::CommandName) && rl.inputRect.Contains(mx, my)) {
				if (g_st.editRow != i) {
					CommitActiveEdit(true);
					BeginEditRow(i);
				} else {
					g_st.editSelectAll = true;
					g_st.editCaretTickMs = GetTickCount64();
				}
				PublishState();
				return true;
			}
		}

		// Clicking anywhere else inside the drawer commits an active numeric edit / cancels keybind first.
		if (g_st.editRow >= 0)
			CommitActiveEdit(true);
		const bool wasBinding = g_st.bindingKey;
		CancelBindChord();

		for (int32_t i = 0; i < kSettingCount; ++i) {
			const RowLayout &rl = lo.rows[i];
			if (!rl.rowRect.Contains(mx, my)) continue;
			const SettingDescriptor &d = GetSettingDesc(i);
			// Clicking (i) itself does not accidentally toggle the setting.
			UiRect infoHit{ rl.infoRect.x - 4.0f, rl.infoRect.y - 4.0f, rl.infoRect.w + 8.0f, rl.infoRect.h + 8.0f };
			if (rl.infoRect.w > 0.0f && infoHit.Contains(mx, my)) {
				PublishState();
				return true;
			}

			if (d.kind == ControlKind::Keybind) {
				if (rl.toggleRect.Contains(mx, my))
					g_st.bindingKey = !wasBinding;
			} else if (d.kind == ControlKind::Toggle) {
				ApplySettingToggle(i, true);
			} else if (d.kind == ControlKind::SliderInt) {
				if (rl.trackHitRect.Contains(mx, my)) {
					g_st.dragRow = i;
					SetCapture(hwnd);
					ApplySliderAtX(i, lo, mx, false);
				}
			} else if (d.kind == ControlKind::Segment3) {
				constexpr int32_t cnt = 3;
				int32_t picked = -1;
				for (int32_t k = 0; k < cnt; ++k) {
					if (rl.segRect[k].Contains(mx, my)) { picked = k; break; }
				}
				if (picked < 0)
					picked = (GetSettingSegmentIndex(i) + 1) % cnt;
				ApplySettingSegment(i, picked, true);
			} else if (d.kind == ControlKind::ActionReset && rl.actionRect.Contains(mx, my)) {
				const ULONGLONG now = GetTickCount64();
				if (g_st.resetConfirmUntilMs > now) {
					g_st.resetConfirmUntilMs = 0u;
					ResetConfigDefaults();
					UiSetHudVisible(g_cfg.hudEnabled);
					LogInfo("OverlayMenu: settings reset to defaults");
				} else {
					g_st.resetConfirmUntilMs = now + 5000u;
				}
			}
			PublishState();
			return true;
		}
		PublishState();
		return true;
	}

	if (msg == WM_LBUTTONUP) {
		if (g_st.dragRow >= 0) {
			const int32_t row = g_st.dragRow;
			g_st.dragRow = -1;
			if (GetCapture() == hwnd) ReleaseCapture();
			ApplySliderAtX(row, lo, mx, true);
			PublishState();
		}
		return true;
	}

	if (msg == WM_MOUSEWHEEL) {
		UpdateHoverAt(lo, mx, my);
		const int16_t delta = GET_WHEEL_DELTA_WPARAM(wp);
		const int32_t steps = (delta > 0) ? 1 : ((delta < 0) ? -1 : 0);
		if (steps != 0 && g_st.hoverRow >= 0 && GetSettingDesc(g_st.hoverRow).kind == ControlKind::SliderInt) {
			if (g_st.editRow == g_st.hoverRow) CancelActiveEdit();
			StepSettingWheel(g_st.hoverRow, steps, true);
			PublishState();
		}
		return true;
	}

	return true;
}

bool HandleMenuKeyMsg(UINT msg, WPARAM wp, LPARAM lp)
{
	const bool open = UiIsMenuOpen();
	const bool editingAnyField = open && g_st.editRow >= 0;
	const bool editingCommand = editingAnyField && g_st.editRow == static_cast<int32_t>(SettingId::ChatCommand);
	const ULONGLONG now = GetTickCount64();

	if (g_swallowEscUntilMs > now && wp == VK_ESCAPE &&
	    (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYUP || msg == WM_CHAR)) {
		return true;
	}

	if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
		if (open && g_st.bindingKey) {
			const uint32_t rawVk = static_cast<uint32_t>(wp);
			if (rawVk == VK_ESCAPE && g_bindChordCount == 0u) {
				CancelBindChord();
				g_swallowEscUntilMs = now + 220u;
				PublishState();
			} else {
				const uint32_t vk = NormalizeComboVk(rawVk);
				if (IsBindableMenuVk(vk) && !ComboContainsVk(g_bindChord, g_bindChordCount, vk) &&
				    g_bindChordCount < Config::kMaxHudToggleKeys) {
					g_bindChord[g_bindChordCount++] = vk;
					if (g_bindChordCount >= Config::kMaxHudToggleKeys) {
						CommitBindChord(now);
					} else {
						char tmp[40]{};
						FormatVkComboName(g_bindChord, g_bindChordCount, tmp, sizeof(tmp));
						_snprintf_s(g_st.bindPreview, sizeof(g_st.bindPreview), _TRUNCATE, "%s+...", tmp);
						PublishState();
					}
				}
			}
			return true;
		}
		uint32_t comboVks[Config::kMaxHudToggleKeys]{};
		const uint8_t comboCnt = ResolveActiveToggleCombo(comboVks);
		const uint32_t normVk = NormalizeComboVk(static_cast<uint32_t>(wp));
		if (!editingAnyField && comboCnt > 0u && ComboContainsVk(comboVks, comboCnt, normVk) &&
		    IsComboActiveNow(comboVks, comboCnt, normVk, (lp & (1 << 29)) != 0, true) &&
		    !IsTypingToggleCombo(comboVks, comboCnt)) {
			// The game gets the key-up only if it saw the key-down.
			g_swallowComboUpVk = (comboCnt >= 2u && IsModifierVk(normVk)) ? 0u : normVk;
			if (!(lp & (1 << 30)) && (now - g_lastToggleMs) >= 180u) {
				SetMenuOpen(!open);
				g_f12PollWasDown = true;
			}
			return true;
		}
		if (!open) return false;

		if (wp == VK_ESCAPE) {
			if (g_st.editRow >= 0) {
				CancelActiveEdit();
				g_swallowEscUntilMs = now + 220u;
				PublishState();
			} else {
				g_swallowEscUntilMs = now + 250u;
				if (!(lp & (1 << 30))) SetMenuOpen(false);
			}
			return true;
		}

		if (g_st.editRow >= 0) {
			g_st.editCaretTickMs = now;
			if (wp == VK_RETURN) {
				CommitActiveEdit(true);
				PublishState();
				return true;
			}
			if (wp == VK_BACK) {
				if (g_st.editSelectAll) {
					g_st.editBuf[0] = '\0';
					g_st.editLen = 0;
					g_st.editSelectAll = false;
				} else if (g_st.editLen > 0) {
					g_st.editBuf[--g_st.editLen] = '\0';
				}
				PublishState();
				return true;
			}
			if (wp == VK_DELETE) {
				g_st.editBuf[0] = '\0';
				g_st.editLen = 0;
				g_st.editSelectAll = false;
				PublishState();
				return true;
			}
			if (wp == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
				g_st.editSelectAll = true;
				PublishState();
				return true;
			}
			char typed = 0;
			BYTE keys[256]{};
			wchar_t text[4]{};
			// This hook consumes the key before TranslateMessage can generate WM_CHAR.
			if (GetKeyboardState(keys) &&
			    ToUnicodeEx(static_cast<UINT>(wp), (static_cast<UINT>(lp) >> 16u) & 0xFFu,
			                keys, text, _countof(text), 4u, GetKeyboardLayout(0)) == 1) {
				if (!editingCommand) {
					typed = NumericEditChar(text[0], g_st.editSelectAll ? 0 : g_st.editLen);
				} else if (text[0] <= L'~') {
					const char keyText[] = {static_cast<char>(text[0]), '\0'};
					if (IsValidSampCommandName(keyText)) typed = keyText[0];
				}
			}
			if (typed != 0) {
				if (g_st.editSelectAll) {
					g_st.editLen = 0;
					g_st.editSelectAll = false;
				}
				if (g_st.editLen < (editingCommand ? static_cast<int32_t>(sizeof(g_st.editBuf) - 1u) : 6)) {
					g_st.editBuf[g_st.editLen++] = typed;
					g_st.editBuf[g_st.editLen]   = '\0';
				}
				PublishState();
			}
			return true;
		}
		// Swallow all key-downs while drawer is open so GTA/SA-MP/CEF shortcuts don't trigger behind the panel.
		return true;
	}

	if (msg == WM_CHAR) {
		return open;
	}

	if (msg == WM_KEYUP || msg == WM_SYSKEYUP) {
		if (open && g_st.bindingKey) {
			if (g_bindChordCount > 0u)
				CommitBindChord(now);
			return true;
		}
		const uint32_t normVk = NormalizeComboVk(static_cast<uint32_t>(wp));
		if (g_swallowComboUpVk != 0u && normVk == g_swallowComboUpVk) {
			g_swallowComboUpVk = 0u;
			return true;
		}
		// Always pass other key-ups through so held movement keys (WASD) never stick!
		return false;
	}

	return false;
}

bool FilterQueuedInputMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg >= WM_KEYFIRST && msg <= WM_KEYLAST)
		return HandleMenuKeyMsg(msg, wp, lp);

	if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) {
		if (UiIsMenuOpen())
			return HandleMenuMouseMsg(hwnd, msg, wp, lp);
		if (msg == WM_LBUTTONDOWN) {
			if (UiIsHudVisible() &&
			    HitTestHudTg(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) && IsCursorVisibleNow()) {
				TryOpenTgUrl();
				return true;
			}
		}
	}
	return false;
}

std::atomic<bool> g_cachedCursorVisForHook{ false };
uint64_t          g_lastMouseMovePassUs = 0u;
uintptr_t         g_lastMouseMoveWParam = 0u;
int64_t           g_hookQpcFreq         = 0;

using PeekMessageAFn = BOOL (WINAPI *)(LPMSG, HWND, UINT, UINT, UINT);
static constexpr uint8_t kWinMainPeekExpect[6] = { 0xFFu, 0x15u, 0xBCu, 0x82u, 0x85u, 0x00u };
bool             g_winMainPeekPatched  = false;
uint8_t          g_winMainPeekPatch[6] = {};
WinMainPumpState g_winMainPumpState{};

uint64_t HookNowUs() noexcept
{
	if (g_hookQpcFreq <= 0) {
		LARGE_INTEGER f{};
		QueryPerformanceFrequency(&f);
		g_hookQpcFreq = (f.QuadPart > 0) ? f.QuadPart : 1;
	}
	LARGE_INTEGER li{};
	QueryPerformanceCounter(&li);
	if (li.QuadPart <= 0) return 0u;
	const uint64_t q = static_cast<uint64_t>(li.QuadPart);
	const uint64_t f = static_cast<uint64_t>(g_hookQpcFreq);
	return (q / f) * 1000000ull + ((q % f) * 1000000ull) / f;
}

BOOL WINAPI HkWinMainPeekMessageA(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg)
{
	const bool canYield = (hWnd == nullptr && wMsgFilterMin == 0u && wMsgFilterMax == 0u &&
	                       (wRemoveMsg & PM_REMOVE) != 0u);
	if (canYield && g_winMainPumpState.mouseOrNullCount > 0u) {
		constexpr UINT kHighPriorityQs = QS_KEY | QS_MOUSEBUTTON | QS_POSTMESSAGE |
		                                 QS_ALLPOSTMESSAGE | QS_SENDMESSAGE | QS_HOTKEY;
		const bool highPrio = (HIWORD(GetQueueStatus(kHighPriorityQs)) != 0u);
		const uint64_t nowUs = highPrio ? HookNowUs() : 0u;
		if (ShouldYieldWinMainPump(g_winMainPumpState, nowUs, highPrio)) {
			g_winMainPumpState = WinMainPumpState{};
			return FALSE;
		}
	}

	PeekMessageAFn origFn = nullptr;
	if (!FastReadGtaBytes(reinterpret_cast<const void *>(gta::kIatPeekMessageA), &origFn, sizeof(origFn)) || !origFn)
		origFn = &::PeekMessageA;
	const BOOL res = origFn(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
	if (canYield) {
		const uint32_t msg = (res && lpMsg) ? static_cast<uint32_t>(lpMsg->message) : 0u;
		const uint64_t nowUs = (res && g_winMainPumpState.pumpStartUs == 0u)
			? HookNowUs()
			: g_winMainPumpState.pumpStartUs;
		UpdateWinMainPumpState(g_winMainPumpState, res != FALSE, msg, nowUs);
	}
	return res;
}

void InstallWinMainPeekGuard()
{
	if (g_winMainPeekPatched || !IsGta10US()) return;
	uint8_t patch[6]{};
	patch[0] = 0xE8u;
	const int32_t rel = static_cast<int32_t>(
		reinterpret_cast<intptr_t>(&HkWinMainPeekMessageA) -
		static_cast<intptr_t>(gta::kWinMainPeekMessageCall + 5u));
	memcpy(patch + 1, &rel, sizeof(rel));
	patch[5] = 0x90u;
	if (PatchBytes(gta::kWinMainPeekMessageCall, kWinMainPeekExpect, patch, sizeof(patch))) {
		memcpy(g_winMainPeekPatch, patch, sizeof(patch));
		g_winMainPeekPatched = true;
		g_winMainPumpState = WinMainPumpState{};
		LogInfo("WinMainPeekGuard: installed at 0x%08X", static_cast<unsigned>(gta::kWinMainPeekMessageCall));
	}
}

void ShutdownWinMainPeekGuard()
{
	if (!g_winMainPeekPatched) return;
	PatchBytes(gta::kWinMainPeekMessageCall, g_winMainPeekPatch, kWinMainPeekExpect, sizeof(kWinMainPeekExpect));
	g_winMainPeekPatched = false;
	g_winMainPumpState = WinMainPumpState{};
}

LRESULT CALLBACK MenuGetMsgHook(int code, WPARAM wp, LPARAM lp)
{
	if (code == HC_ACTION && wp == PM_REMOVE && lp && g_gameHwnd) {
		auto *msg = reinterpret_cast<MSG *>(lp);
		const UINT m = msg->message;
		const bool menuOpen = UiIsMenuOpen();
		if (!menuOpen) {
			if (m == WM_MOUSEMOVE) {
				if (msg->hwnd == g_gameHwnd || IsChild(g_gameHwnd, msg->hwnd)) {
					const uint64_t nowUs = HookNowUs();
					if (ShouldCoalesceQueuedMouseMove(false, g_cachedCursorVisForHook.load(std::memory_order_relaxed),
					                                  nowUs, g_lastMouseMovePassUs,
					                                  static_cast<uintptr_t>(msg->wParam), g_lastMouseMoveWParam)) {
						msg->message = WM_NULL;
					} else {
						g_lastMouseMovePassUs = nowUs;
						g_lastMouseMoveWParam = static_cast<uintptr_t>(msg->wParam);
					}
				}
				return CallNextHookEx(g_getMsgHook, code, wp, lp);
			}
			if (m >= WM_LBUTTONDOWN && m <= WM_XBUTTONDBLCLK)
				g_lastMouseMovePassUs = 0u;
			if (m != WM_SYSCHAR && m != WM_SYSDEADCHAR && m != WM_LBUTTONDOWN &&
			    (m < WM_KEYFIRST || m > WM_KEYLAST)) {
				return CallNextHookEx(g_getMsgHook, code, wp, lp);
			}
		}
		if (msg->hwnd == g_gameHwnd || IsChild(g_gameHwnd, msg->hwnd)) {
			// Swallow WM_SYSCHAR/WM_SYSDEADCHAR above all GWLP_WNDPROC subclasses (SAMPFUNCS/samp) so Alt+WASD never triggers MessageBeep.
			if (m == WM_SYSCHAR || m == WM_SYSDEADCHAR ||
			    FilterQueuedInputMessage(msg->hwnd, m, msg->wParam, msg->lParam)) {
				msg->message = WM_NULL;
			}
		}
	}
	return CallNextHookEx(g_getMsgHook, code, wp, lp);
}

} // namespace

void ToggleOverlayMenu()
{
	SetMenuOpen(!UiIsMenuOpen());
}

void InitOverlayController()
{
	g_st          = DrawerRenderState{};
	g_cmdRegDone  = false;
	g_welcomeSent = false;
	g_spawnedAtMs = 0;
	g_lastToggleMs = 0;
	g_swallowEscUntilMs = 0;
	g_lastMouseMovePassUs = 0u;
	g_lastMouseMoveWParam = 0u;
	g_cachedCursorVisForHook.store(false, std::memory_order_relaxed);
	g_winMainPumpState = WinMainPumpState{};
	InstallWinMainPeekGuard();
	UiSetHudVisible(g_cfg.hudEnabled);
	UiSetMenuOpen(false);
	PublishState();
}

void SetOverlayCursorContext(HWND hwnd, bool (*extD3dCursorVisFn)())
{
	g_gameHwnd          = hwnd;
	g_extD3dCursorVisFn = extD3dCursorVisFn;
}

void TickOverlayController()
{
	if (!g_getMsgHook && g_gameHwnd && IsWindow(g_gameHwnd)) {
		const DWORD tid = GetCurrentThreadId();
		g_getMsgHook = IsWindowUnicode(g_gameHwnd)
			? SetWindowsHookExW(WH_GETMESSAGE, &MenuGetMsgHook, nullptr, tid)
			: SetWindowsHookExA(WH_GETMESSAGE, &MenuGetMsgHook, nullptr, tid);
	}

	if (!g_cmdRegDone) {
		if (TryRegisterMcCommand())
			g_cmdRegDone = true;
	} else {
		static uint32_t s_cmdCheckTick = 0;
		if ((++s_cmdCheckTick & 63u) == 0u) {
			EnsureSampCommandsRegistered();
			TryRegisterMcCommand();
		}
		if (!g_welcomeSent) {
			if (IsLocalPlayerSpawned()) {
				const ULONGLONG now = GetTickCount64();
				if (g_spawnedAtMs == 0) g_spawnedAtMs = now;
				if (now - g_spawnedAtMs >= 1000u) {
					g_welcomeSent = true;
					char wmsg[256]{};
					char commandHint[38]{};
					if (IsMcCommandRegistered())
						_snprintf_s(commandHint, sizeof(commandHint), _TRUNCATE, " | /%s", g_cfg.chatCommandName);
					_snprintf_s(wmsg, sizeof(wmsg), _TRUNCATE,
					            "{FF6EC7}<" MC_VERSION_TITLE "> {FFFFFF}by {FF6EC7}Softik Inquisitor {FFFFFF}loaded! %s%s | tg: @softik_inquisitor",
					            g_cfg.hudToggleKeyName, commandHint);
					SendSampChatInfo(wmsg);
				}
			} else {
				g_spawnedAtMs = 0;
			}
		}
	}

	IssueReportPollChatStatus();
	DebugSessionPollTick();

	// Throttled (~60 Hz) rising-edge fallback for Menu key (F12) in case a 3rd-party hook eats WM_KEYDOWN.
	static DWORD s_lastKeyPollMs = 0;
	const DWORD nowKeyMs = GetTickCount();
	if ((nowKeyMs - s_lastKeyPollMs) >= 16u) {
		s_lastKeyPollMs = nowKeyMs;
		const bool fgOk = IsOwnForeground();
		uint32_t comboVks[Config::kMaxHudToggleKeys]{};
		const uint8_t comboCnt = ResolveActiveToggleCombo(comboVks);
		const bool nowF12 = IsComboActiveNow(comboVks, comboCnt, 0u, false, false);

		if (nowF12 && !g_f12PollWasDown && fgOk && !IsTypingToggleCombo(comboVks, comboCnt) && !g_st.bindingKey && g_st.editRow < 0) {
			const ULONGLONG now64 = GetTickCount64();
			if ((now64 - g_lastToggleMs) >= 180u) {
				SetMenuOpen(!UiIsMenuOpen());
			}
		}
		g_f12PollWasDown = nowF12;

		// Poll HUD Telegram link hover & click while menu is closed.
		// Use GetKeyState (not GetAsyncKeyState) so we never clear Windows' 0x0001 async pressed bit for 3rd-party mods.
		if (!UiIsMenuOpen()) {
			static bool s_lbtnDown = false;
			const HWND hwnd = (g_gameHwnd && IsWindow(g_gameHwnd)) ? g_gameHwnd : GetForegroundWindow();
			bool tgHov = false;
			const bool cursorVis = fgOk && hwnd && IsCursorVisibleNow();
			g_cachedCursorVisForHook.store(cursorVis, std::memory_order_relaxed);
			if (cursorVis) {
				POINT pt{};
				if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt))
					tgHov = HitTestHudTg(hwnd, pt.x, pt.y);
			}
			g_hudTgHovered.store(tgHov, std::memory_order_relaxed);
			if (cursorVis) {
				const int primBtn = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
				const bool nowLbtn = (GetKeyState(primBtn) & 0x8000) != 0;
				if (tgHov && nowLbtn && !s_lbtnDown)
					TryOpenTgUrl();
				s_lbtnDown = nowLbtn;
			} else {
				s_lbtnDown = false;
			}
		}
	}

	ApplyMenuCursorLock(UiIsMenuOpen());
}

void ShutdownOverlayController()
{
	ShutdownWinMainPeekGuard();
	if (g_getMsgHook) {
		UnhookWindowsHookEx(g_getMsgHook);
		g_getMsgHook = nullptr;
	}
	ApplyMenuCursorLock(false);
	g_gameHwnd          = nullptr;
	g_extD3dCursorVisFn = nullptr;
	g_hudTgHovered.store(false, std::memory_order_relaxed);
	g_st = DrawerRenderState{};
	UiSetMenuOpen(false);
	UiSetHudVisible(false);
	PublishState();
}

bool HandleOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (msg == WM_ACTIVATEAPP && wParam == FALSE) {
		input::RawInputThread::Instance().ResetAbsoluteInput();
		if (g_st.dragRow >= 0) {
			g_st.dragRow = -1;
			if (GetCapture() == hwnd) ReleaseCapture();
			SaveConfig();
		}
		if (g_st.editRow >= 0) CommitActiveEdit(true);
		CancelBindChord();
		PublishState();
		return false;
	}
	if (msg == WM_CAPTURECHANGED && g_st.dragRow >= 0) {
		g_st.dragRow = -1;
		SaveConfig();
		PublishState();
		return false;
	}

	if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
		if (UiIsMenuOpen()) {
			SetCursor(PickMenuCursor());
			return true;
		}
		if (g_hideCursorFrames > 0 && !IsExternalUiActive()) {
			SetCursor(nullptr);
			return true;
		}
		if (g_hudTgHovered.load(std::memory_order_relaxed) && IsCursorVisibleNow()) {
			static HCURSOR s_hand = LoadCursorA(nullptr, IDC_HAND);
			SetCursor(s_hand);
			return true;
		}
		return false;
	}

	// Fallback path if a message bypassed WH_GETMESSAGE (e.g. SendMessage).
	if (msg == WM_MOUSEMOVE && !UiIsMenuOpen())
		return false;
	if ((msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST)) {
		return FilterQueuedInputMessage(hwnd, msg, wParam, lParam);
	}
	return false;
}

void SetHudTgLinkRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t sw, int32_t sh)
{
	g_hudTgX0.store(x0, std::memory_order_relaxed);
	g_hudTgY0.store(y0, std::memory_order_relaxed);
	g_hudTgX1.store(x1, std::memory_order_relaxed);
	g_hudTgY1.store(y1, std::memory_order_relaxed);
	g_hudTgSw.store(sw, std::memory_order_relaxed);
	g_hudTgSh.store(sh, std::memory_order_relaxed);
}

bool IsHudTgLinkHovered()
{
	return g_hudTgHovered.load(std::memory_order_relaxed);
}

} // namespace mc::ui
