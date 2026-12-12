// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "overlay_controller.h"
#include "../core/auto_updater.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/debug_session.h"
#include "../core/issue_reporter.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/samp_detect.h"
#include "../core/telemetry.h"
#include "../input/camera_1000hz.h"
#include "../sim/arizona_api_cache.h"

#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windowsx.h>

namespace mc::ui {

namespace {

int32_t g_selectedRow   = 0;
int32_t g_hoverRow      = -1;
int32_t g_mouseX        = 0;
int32_t g_mouseY        = 0;
bool      g_cmdRegDone  = false;
bool      g_welcomeSent = false;
ULONGLONG g_spawnedAtMs = 0;

// Menu cursor & camera lock state (exact ModernDisplay mechanism: real Windows cursor, zero camera drift).
bool    g_cursorLocked     = false;
bool    g_cursorOrigSaved  = false;
int     g_hideCursorFrames = 0;
uint8_t g_orig541DF5[5]    = {};
uint8_t g_orig53F417[5]    = {};
uint8_t g_orig53F41F[4]    = {};
uint8_t g_orig6194A0[1]    = {};

const char *Tr(const char *ru, const char *en)
{
	return g_cfg.english ? en : ru;
}

void SetDiMouseAcquired(bool acquire)
{
	__try {
		auto *psGlobal = *reinterpret_cast<uint8_t *const *>(0x00C17054u);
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

void EnsureSystemCursor(bool visible)
{
	if (visible) {
		g_hideCursorFrames = 0;
		for (int i = 0; i < 16; ++i) {
			if (ShowCursor(TRUE) >= 0) break;
		}
		static HCURSOR s_arrow = LoadCursorA(nullptr, IDC_ARROW);
		SetCursor(s_arrow);
	} else {
		for (int i = 0; i < 16; ++i) {
			if (ShowCursor(FALSE) < 0) break;
		}
		SetCursor(nullptr);
		g_hideCursorFrames = 6;
	}
}

void ApplyMenuCursorLock(bool lock)
{
	if (lock == g_cursorLocked) {
		if (lock) {
			ClipCursor(nullptr);
			static HCURSOR s_arrow = LoadCursorA(nullptr, IDC_ARROW);
			SetCursor(s_arrow);
		} else if (g_hideCursorFrames > 0) {
			--g_hideCursorFrames;
			SetCursor(nullptr);
		}
		return;
	}
	if (IsGta10US()) {
		if (lock) {
			if (!g_cursorOrigSaved) {
				if (SafeReadBytes(reinterpret_cast<const void *>(0x00541DF5u), g_orig541DF5, 5) &&
				    SafeReadBytes(reinterpret_cast<const void *>(0x0053F417u), g_orig53F417, 5) &&
				    SafeReadBytes(reinterpret_cast<const void *>(0x0053F41Fu), g_orig53F41F, 4) &&
				    SafeReadBytes(reinterpret_cast<const void *>(0x006194A0u), g_orig6194A0, 1)) {
					g_cursorOrigSaved = true;
				}
			}
			if (g_cursorOrigSaved) {
				static constexpr uint8_t kNop5[5]  = { 0x90, 0x90, 0x90, 0x90, 0x90 };
				static constexpr uint8_t kSkip4[4] = { 0x33, 0xC0, 0x0F, 0x84 };
				static constexpr uint8_t kRet1[1]  = { 0xC3 };
				PatchBytes(0x00541DF5u, nullptr, kNop5, 5);
				PatchBytes(0x0053F417u, nullptr, kNop5, 5);
				PatchBytes(0x0053F41Fu, nullptr, kSkip4, 4);
				PatchBytes(0x006194A0u, nullptr, kRet1, 1);
			}
			__try {
				*reinterpret_cast<uint32_t *>(0x00B73424u) = 0;
				*reinterpret_cast<uint32_t *>(0x00B73428u) = 0;
				reinterpret_cast<void(__cdecl *)()>(0x00541BD0u)(); // CPad::ClearMouseHistory
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			SetDiMouseAcquired(false);
			ClipCursor(nullptr);
			EnsureSystemCursor(true);
		} else {
			if (g_cursorOrigSaved) {
				PatchBytes(0x00541DF5u, nullptr, g_orig541DF5, 5);
				PatchBytes(0x0053F417u, nullptr, g_orig53F417, 5);
				PatchBytes(0x0053F41Fu, nullptr, g_orig53F41F, 4);
				PatchBytes(0x006194A0u, nullptr, g_orig6194A0, 1);
			}
			__try {
				*reinterpret_cast<uint32_t *>(0x00B73424u) = 0;
				*reinterpret_cast<uint32_t *>(0x00B73428u) = 0;
				reinterpret_cast<void(__cdecl *)()>(0x00541BD0u)();
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
			SetDiMouseAcquired(true);
			EnsureSystemCursor(false);
		}
	} else {
		EnsureSystemCursor(lock);
	}
	g_cursorLocked = lock;
}

bool IsLocalPlayerSpawned()
{
	if (!IsGta10US()) return true;
	__try {
		if (*reinterpret_cast<const int *>(0x00C8D4C0u) != 9 || *reinterpret_cast<const uint8_t *>(0x00BA67A4u) != 0) return false;
		const auto *ped = *reinterpret_cast<const uint8_t *const *>(0x00B7CD98u);
		if (!ped || *reinterpret_cast<const float *>(ped + 0x540u) <= 0.0f) return false;
		const auto *cObj = reinterpret_cast<const uint8_t *>(0x00B6F028u);
		if (cObj[0x03Du] != 0) return false; // m_bWideScreenOn
		const uint8_t *cam = cObj + 0x174u + static_cast<size_t>((cObj[0x059u] < 3u) ? cObj[0x059u] : 0u) * 0x238u;
		const int16_t mode = *reinterpret_cast<const int16_t *>(cam + 0x00Cu);
		return mode != 0 && mode != 15 && *reinterpret_cast<const void *const *>(cam + 0x21Cu) != nullptr;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static constexpr const char kTgUrl[] = "https://t.me/softik_inquisitor";

using D3DCursorVisFn = bool (*)();
HWND                   g_gameHwnd       = nullptr;
D3DCursorVisFn         g_d3dCursorVisFn = nullptr;
std::atomic<int32_t>   g_hudTgX0{ 0 }, g_hudTgY0{ 0 }, g_hudTgX1{ 0 }, g_hudTgY1{ 0 }, g_hudTgSw{ 0 }, g_hudTgSh{ 0 };
std::atomic<bool>      g_hudTgHovered{ false };
std::atomic<ULONGLONG> g_lastTgOpenMs{ 0 };

bool IsCursorVisibleNow()
{
	if (UiIsMenuOpen()) return true;
	if (g_d3dCursorVisFn && g_d3dCursorVisFn()) return true;
	if (SampIsUiActive()) return true;
	CURSORINFO ci{};
	ci.cbSize = sizeof(ci);
	return GetCursorInfo(&ci) && ((ci.flags & CURSOR_SHOWING) != 0) && (ci.hCursor != nullptr);
}

bool HitTestHudTg(HWND hwnd, int32_t cx, int32_t cy)
{
	if (!UiIsHudVisible() && !UiIsDebugHud()) return false;
	const int32_t x0 = g_hudTgX0.load(std::memory_order_relaxed);
	const int32_t y0 = g_hudTgY0.load(std::memory_order_relaxed);
	const int32_t x1 = g_hudTgX1.load(std::memory_order_relaxed);
	const int32_t y1 = g_hudTgY1.load(std::memory_order_relaxed);
	const int32_t sw = g_hudTgSw.load(std::memory_order_relaxed);
	const int32_t sh = g_hudTgSh.load(std::memory_order_relaxed);
	if (x1 <= x0 || y1 <= y0 || sw <= 0 || sh <= 0) return false;
	int32_t mx = cx;
	int32_t my = cy;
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

void TryOpenTgUrl()
{
	const ULONGLONG now  = GetTickCount64();
	const ULONGLONG prev = g_lastTgOpenMs.load(std::memory_order_relaxed);
	if (prev != 0u && (now - prev) < 600u) return;
	g_lastTgOpenMs.store(now, std::memory_order_relaxed);
	ShellExecuteA(nullptr, "open", kTgUrl, nullptr, nullptr, SW_SHOWNORMAL);
}
static constexpr uint32_t kFpsPresets[] = { 0u, 100u, 130u, 144u, 200u, 240u, 360u, 500u, 1000u };
static constexpr int      kNumFpsPresets = static_cast<int>(sizeof(kFpsPresets) / sizeof(kFpsPresets[0]));
static constexpr uint32_t kSimPresets[] = { 60u, 90u, 100u, 120u, 144u, 200u, 300u, 500u, 0u };
static constexpr int      kNumSimPresets = static_cast<int>(sizeof(kSimPresets) / sizeof(kSimPresets[0]));

void SyncSelection()
{
	UiSetMenuSelection(g_selectedRow, g_hoverRow, g_mouseX, g_mouseY);
}

void ActivateMenuRow(int32_t row, int dir)
{
	if (row < 0 || row >= kMenuRowCount) return;
	switch (row) {
	case 0: // Telemetry HUD
		g_cfg.hudEnabled = !g_cfg.hudEnabled;
		UiSetHudVisible(g_cfg.hudEnabled);
		SaveConfig();
		break;
	case 1: { // Max FPS Cap
		const uint32_t cur = GetMaxFps();
		int idx = 0;
		for (int i = 0; i < kNumFpsPresets; ++i) {
			if (kFpsPresets[i] == cur) { idx = i; break; }
		}
		idx = (idx + dir + kNumFpsPresets) % kNumFpsPresets;
		SetMaxFps(kFpsPresets[idx], true);
		break;
	}
	case 2: { // Sim Tick Rate
		int idx = 0;
		for (int i = 0; i < kNumSimPresets; ++i) {
			if (kSimPresets[i] == g_cfg.simHz) { idx = i; break; }
		}
		idx = (idx + dir + kNumSimPresets) % kNumSimPresets;
		g_cfg.simHz = kSimPresets[idx];
		SaveConfig();
		break;
	}
	case 3: // Native D3D11 HBAO+ Ambient Occlusion (0=OFF, 1=MED, 2=HIGH)
		g_cfg.ambientOcclusion = (g_cfg.ambientOcclusion + static_cast<uint32_t>(dir + 3)) % 3u;
		SaveConfig();
		break;
	case 4: // Camera Interpolation (OFF = 0ms vanilla aim)
		g_cfg.cameraInterp = !g_cfg.cameraInterp;
		SaveConfig();
		break;
	case 5: // Borderless Window
		g_cfg.borderless = !g_cfg.borderless;
		SaveConfig();
		break;
	case 6: // Language (Russian / English)
		g_cfg.english = !g_cfg.english;
		SaveConfig();
		break;
	case 7: // Reset to Defaults
		ResetConfigDefaults();
		UiSetHudVisible(g_cfg.hudEnabled);
		LogInfo("Overlay: settings reset to defaults");
		break;
	default:
		break;
	}
}

int32_t HitTestRow(HWND hwnd, int32_t mx, int32_t my)
{
	RECT rc{};
	if (!GetClientRect(hwnd, &rc)) return -1;
	const int32_t cw = rc.right - rc.left;
	const int32_t ch = rc.bottom - rc.top;
	const int32_t px = cw - kPanelWidth;
	if (mx < px || mx >= cw || my < 0 || my >= ch) return -1;

	// Check footer Telegram button hit box.
	const int32_t footTop = ch - kFooterHeight;
	const int32_t btnH    = 34;
	const int32_t btnY    = footTop + (kFooterHeight - btnH) / 2;
	const int32_t btnX    = px + kPanelPadX;
	const int32_t btnW    = 224;
	if (mx >= btnX && mx < btnX + btnW && my >= btnY && my < btnY + btnH)
		return kTgBtnHitId;

	for (int32_t r = 0; r < kMenuRowCount; ++r) {
		const int32_t ry = GetMenuRowTopY(r);
		if (my >= ry && my < ry + kRowHeight)
			return r;
	}
	return -1;
}

void SendMcCommandList()
{
	char line[256]{};
	if (g_cfg.english) {
		SendSampChatInfo("{FF6EC7}=== ModernCore 1.0 beta Commands {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
		SendSampChatInfo("{FF6EC7}/mc fps {FFFFFF}<0|10-10000> {CCCCCC}- FPS limit (0 = unlimited)");
		SendSampChatInfo("{FF6EC7}/mc tick {FFFFFF}<0|20-1000> {CCCCCC}- Sim tickrate (100 default, 60-100 recommended for PvP)");
		SendSampChatInfo("{FF6EC7}/mc cbug {FFFFFF}<0|100-1000> {CCCCCC}- High-Hz +C ticks with weapon (0 = off)");
		SendSampChatInfo("{FF6EC7}/mc ao {FFFFFF}<0|1|2> {CCCCCC}- Ambient Occlusion GTAO (0=off, 1=med, 2=high)");
		SendSampChatInfo("{FF6EC7}/mc cam {FFFFFF}[0|1] {CCCCCC}- 0ms RawInput camera + GPU motion interp | {FF6EC7}/mc fse {FFFFFF}[0|1] {CCCCCC}- Exclusive Fullscreen");
		_snprintf_s(line, sizeof(line), _TRUNCATE, "{FF6EC7}/mc hud {CCCCCC}| {FF6EC7}%s {CCCCCC}- toggle HUD | {FF6EC7}/mc lang {FFFFFF}[ru|en] {CCCCCC}| {FF6EC7}/mc reset", g_cfg.hudToggleKeyName);
		SendSampChatInfo(line);
		SendSampChatInfo("{FF6EC7}/mc debug {FFFFFF}[sec] [note] {CCCCCC}- deep debug + upload to server (e.g. /mc debug 30) | {FF6EC7}/mc update");
		SendSampChatInfo("{FF6EC7}=== ModernCore 1.0 beta Commands {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
	} else {
		SendSampChatInfo("{FF6EC7}=== Команды ModernCore 1.0 beta {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
		SendSampChatInfo("{FF6EC7}/mc fps {FFFFFF}<0|10-10000> {CCCCCC}- лимит FPS (0 = без лимита)");
		SendSampChatInfo("{FF6EC7}/mc tick {FFFFFF}<0|20-1000> {CCCCCC}- тики мира (100 дефолт, 60-100 для PvP/каптов)");
		SendSampChatInfo("{FF6EC7}/mc cbug {FFFFFF}<0|100-1000> {CCCCCC}- тики +С пешком с оружием (0 = выкл)");
		SendSampChatInfo("{FF6EC7}/mc ao {FFFFFF}<0|1|2> {CCCCCC}- Ambient Occlusion GTAO (0=выкл, 1=средний, 2=высокий)");
		SendSampChatInfo("{FF6EC7}/mc cam {FFFFFF}[0|1] {CCCCCC}- 0ms камера + GPU интерполяция | {FF6EC7}/mc fse {FFFFFF}[0|1] {CCCCCC}- Exclusive Fullscreen");
		_snprintf_s(line, sizeof(line), _TRUNCATE, "{FF6EC7}/mc hud {CCCCCC}| {FF6EC7}%s {CCCCCC}- HUD | {FF6EC7}/mc lang {FFFFFF}[ru|en] {CCCCCC}| {FF6EC7}/mc reset", g_cfg.hudToggleKeyName);
		SendSampChatInfo(line);
		SendSampChatInfo("{FF6EC7}/mc debug {FFFFFF}[сек] [описание] {CCCCCC}- полный дебаг + отправка на сервер (напр. /mc debug 30) | {FF6EC7}/mc update");
		SendSampChatInfo("{FF6EC7}=== Команды ModernCore 1.0 beta {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
	}
}

void __cdecl hkCmdMc(const char *arg)
{
	if (arg) {
		while (*arg == ' ' || *arg == '\t') ++arg;
	}
	LogInfo("SampCmd: /mc '%s'", arg ? arg : "");
	if (!arg || arg[0] == '\0' || _stricmp(arg, "help") == 0) {
		SendMcCommandList();
		return;
	}
	if ((_strnicmp(arg, "ao", 2) == 0 && (arg[2] == '\0' || arg[2] == ' ' || arg[2] == '\t')) ||
	    (_strnicmp(arg, "ambient", 7) == 0 && (arg[7] == '\0' || arg[7] == ' ' || arg[7] == '\t'))) {
		const char *sub = (_strnicmp(arg, "ambient", 7) == 0) ? (arg + 7) : (arg + 2);
		while (*sub == ' ' || *sub == '\t') ++sub;
		auto aoLabel = [](uint32_t v) -> const char * {
			if (g_cfg.english) return (v == 0u) ? "OFF (0)" : ((v == 1u) ? "MEDIUM (1)" : "HIGH / NVIDIA HQ (2)");
			return (v == 0u) ? "ВЫКЛ (0)" : ((v == 1u) ? "СРЕДНИЙ (1)" : "ВЫСОКИЙ / NVIDIA HQ (2)");
		};
		char msg[208]{};
		if (*sub == '\0') {
			_snprintf_s(msg, sizeof(msg), _TRUNCATE,
			            "{FF6EC7}<ModernCore> {FFFFFF}Ambient Occlusion: {A8FFB0}%s {CCCCCC}(/mc ao <0 | 1 | 2>)",
			            aoLabel(g_cfg.ambientOcclusion));
			SendSampChatInfo(msg);
			return;
		}
		uint32_t nextAo = 99u;
		if (_stricmp(sub, "0") == 0 || _stricmp(sub, "off") == 0)                                     nextAo = 0u;
		else if (_stricmp(sub, "1") == 0 || _stricmp(sub, "med") == 0 || _stricmp(sub, "medium") == 0) nextAo = 1u;
		else if (_stricmp(sub, "2") == 0 || _stricmp(sub, "high") == 0 || _stricmp(sub, "hq") == 0)    nextAo = 2u;
		if (nextAo > 2u) {
			SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc ao <0 (off) | 1 (medium) | 2 (high)>");
			return;
		}
		g_cfg.ambientOcclusion = nextAo;
		SaveConfig();
		_snprintf_s(msg, sizeof(msg), _TRUNCATE,
		            "{FF6EC7}<ModernCore> {FFFFFF}Ambient Occlusion: {A8FFB0}%s",
		            aoLabel(g_cfg.ambientOcclusion));
		SendSampChatInfo(msg);
		LogInfo("Overlay: user set AmbientOcclusion=%u via /mc ao", g_cfg.ambientOcclusion);
		return;
	}
	if (_strnicmp(arg, "fse", 3) == 0 && (arg[3] == '\0' || arg[3] == ' ' || arg[3] == '\t')) {
		const char *p = arg + 3;
		while (*p == ' ' || *p == '\t') ++p;
		if (*p == '0')      g_cfg.exclusiveFullscreen = false;
		else if (*p == '1') g_cfg.exclusiveFullscreen = true;
		else                g_cfg.exclusiveFullscreen = !g_cfg.exclusiveFullscreen;
		if (g_cfg.exclusiveFullscreen) g_cfg.borderless = false;
		SaveConfig();
		char msg[180]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}True Exclusive Fullscreen: {A8FFB0}%s {CCCCCC}(/mc fse)", g_cfg.exclusiveFullscreen ? "ON" : "OFF");
		SendSampChatInfo(msg);
		LogInfo("Overlay: user set ExclusiveFullscreen=%d via /mc fse", g_cfg.exclusiveFullscreen ? 1 : 0);
		return;
	}
	if (_strnicmp(arg, "cam", 3) == 0 && (arg[3] == '\0' || arg[3] == ' ' || arg[3] == '\t')) {
		const char *p = arg + 3;
		while (*p == ' ' || *p == '\t') ++p;
		if (*p == '0')      g_cfg.cameraInterp = false;
		else if (*p == '1') g_cfg.cameraInterp = true;
		else                g_cfg.cameraInterp = !g_cfg.cameraInterp;
		SaveConfig();
		char msg[180]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE,
		            "{FF6EC7}<ModernCore> {FFFFFF}0ms Camera + Sub-Tick Motion: {A8FFB0}%s {CCCCCC}(/mc cam)",
		            g_cfg.cameraInterp ? "ON" : "OFF");
		SendSampChatInfo(msg);
		LogInfo("Overlay: user set CameraInterp=%d via /mc cam", g_cfg.cameraInterp ? 1 : 0);
		return;
	}
	if (_stricmp(arg, "hud") == 0) {
		g_cfg.hudEnabled = !g_cfg.hudEnabled;
		UiSetHudVisible(g_cfg.hudEnabled);
		SaveConfig();
		char msg[160]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE,
		            "{FF6EC7}<ModernCore> {FFFFFF}Telemetry HUD: {A8FFB0}%s {CCCCCC}(%s)",
		            g_cfg.hudEnabled ? "ON" : "OFF", g_cfg.hudToggleKeyName);
		SendSampChatInfo(msg);
		return;
	}
	if (_stricmp(arg, "reset") == 0) {
		ResetConfigDefaults();
		UiSetHudVisible(g_cfg.hudEnabled);
		SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Settings reset to defaults.");
		return;
	}
	if ((_strnicmp(arg, "debug", 5) == 0 && (arg[5] == '\0' || arg[5] == ' ' || arg[5] == '\t')) ||
	    (_strnicmp(arg, "report", 6) == 0 && (arg[6] == '\0' || arg[6] == ' ' || arg[6] == '\t')) ||
	    (_strnicmp(arg, "dump", 4) == 0 && (arg[4] == '\0' || arg[4] == ' ' || arg[4] == '\t'))) {
		const char *sub = (_strnicmp(arg, "report", 6) == 0) ? (arg + 6) : ((_strnicmp(arg, "dump", 4) == 0) ? (arg + 4) : (arg + 5));
		while (*sub == ' ' || *sub == '\t') ++sub;
		if (_stricmp(sub, "stop") == 0) {
			DebugSessionStopNow();
			return;
		}
		uint32_t sec = 15u;
		const char *note = sub;
		if (*sub != '\0') {
			char *end = nullptr;
			const unsigned long val = strtoul(sub, &end, 10);
			if (end != sub && (*end == '\0' || *end == ' ' || *end == '\t') && val >= 3ul && val <= 120ul) {
				sec = static_cast<uint32_t>(val);
				note = end;
				while (*note == ' ' || *note == '\t') ++note;
			}
		}
		DebugSessionStart(sec, note);
		return;
	}
	if (_strnicmp(arg, "tick", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0')) {
		const char *sub = arg + 4;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[192]{};
		if (*sub == '\0') {
			if (g_cfg.simHz == 0u)
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}Uncapped (0) {CCCCCC}(/mc tick <0 | 20-1000>)");
			else
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}%u Hz {CCCCCC}(/mc tick <0 | 20-1000>)", g_cfg.simHz);
			SendSampChatInfo(msg);
			return;
		}
		char *end = nullptr;
		const unsigned long val = strtoul(sub, &end, 10);
		if (end == sub || (*end != '\0' && *end != ' ' && *end != '\t') ||
		    (val != 0ul && (val < 20ul || val > 1000ul))) {
			SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc tick <0 (uncapped) | 20-1000>");
			return;
		}
		g_cfg.simHz = static_cast<uint32_t>(val);
		SaveConfig();
		if (g_cfg.simHz == 0u)
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}Uncapped (0)");
		else
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, g_cfg.simHz < 60u ? "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {FFCC66}%u Hz {CCCCCC}(<60 Hz slows enemy anims; 60-100 Hz for PvP)" : "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}%u Hz", g_cfg.simHz);
		SendSampChatInfo(msg);
		LogInfo("Overlay: user set SimHz=%u via /mc tick", g_cfg.simHz);
		return;
	}
	if (_strnicmp(arg, "cbug", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0')) {
		const char *sub = arg + 4;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[208]{};
		if (*sub == '\0') {
			if (g_cfg.cbugTicks == 0u)
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Cbug ticks: {A8FFB0}OFF (0) {CCCCCC}(/mc cbug <0 | 100-1000>)");
			else
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Cbug ticks: {A8FFB0}%u Hz {CCCCCC}(Sim: %u Hz | /mc cbug <0 | 100-1000>)",
				            g_cfg.cbugTicks, g_cfg.simHz);
			SendSampChatInfo(msg);
			return;
		}
		char *end = nullptr;
		const unsigned long val = strtoul(sub, &end, 10);
		if (end == sub || (*end != '\0' && *end != ' ' && *end != '\t') ||
		    (val != 0ul && (val < 100ul || val > 1000ul))) {
			SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc cbug <0 (off) | 100-1000>");
			return;
		}
		g_cfg.cbugTicks = static_cast<uint32_t>(val);
		SaveConfig();
		if (g_cfg.cbugTicks == 0u)
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Cbug ticks: {A8FFB0}OFF (0)");
		else
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Cbug ticks: {A8FFB0}%u Hz {CCCCCC}(active on foot with weapon)",
			            g_cfg.cbugTicks);
		SendSampChatInfo(msg);
		LogInfo("Overlay: user set CbugTicks=%u via /mc cbug (SimHz=%u)", g_cfg.cbugTicks, g_cfg.simHz);
		return;
	}
	if (_strnicmp(arg, "fps", 3) == 0 && (arg[3] == ' ' || arg[3] == '\t' || arg[3] == '\0')) {
		const char *sub = arg + 3;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[192]{};
		if (*sub == '\0') {
			const uint32_t cur = GetMaxFps();
			if (cur == 0u)
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}Unlimited (0) {CCCCCC}(/mc fps <0 | 10-10000>)");
			else
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}%u {CCCCCC}(/mc fps <0 | 10-10000>)", cur);
			SendSampChatInfo(msg);
			return;
		}
		char *end = nullptr;
		const unsigned long val = strtoul(sub, &end, 10);
		if (end == sub || (*end != '\0' && *end != ' ' && *end != '\t') ||
		    (val != 0ul && (val < 10ul || val > 10000ul))) {
			SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc fps <0 (unlimited) | 10-10000>");
			return;
		}
		SetMaxFps(static_cast<uint32_t>(val), true);
		if (val == 0ul)
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}Unlimited {CCCCCC}(Sim: %u Hz)", g_cfg.simHz);
		else
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}%lu {CCCCCC}(Sim: %u Hz)", val, g_cfg.simHz);
		SendSampChatInfo(msg);
		LogInfo("Overlay: user set MaxFps=%lu via /mc fps (SimHz=%u)", val, g_cfg.simHz);
		return;
	}
	if (_strnicmp(arg, "ab", 2) == 0 && (arg[2] == ' ' || arg[2] == '\t' || arg[2] == '\0')) {
		const char *sub = arg + 2;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[160]{};
		if (_stricmp(sub, "font") == 0) {
			g_cfg.fontAtlas = !g_cfg.fontAtlas;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B fontAtlas = %s (live)", g_cfg.fontAtlas ? "ON" : "OFF");
		} else if (_stricmp(sub, "replay") == 0) {
			g_cfg.decoupledTick = !g_cfg.decoupledTick;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B decoupledReplay = %s (live)", g_cfg.decoupledTick ? "ON" : "OFF");
		} else if (_stricmp(sub, "cam") == 0) {
			g_cfg.cameraInterp = !g_cfg.cameraInterp;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B cameraInterp = %s (live)", g_cfg.cameraInterp ? "ON" : "OFF");
		} else if (_stricmp(sub, "ret") == 0) {
			const bool next = !(g_cfg.retainedStatic || g_cfg.retainedDynamic || g_cfg.retainedIm3D);
			g_cfg.retainedStatic  = next;
			g_cfg.retainedDynamic = next;
			g_cfg.retainedIm3D    = next;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B retained(Static/Dyn/Im3D) = %s (live)", next ? "ON" : "OFF");
		} else if (_stricmp(sub, "hiz") == 0) {
			g_cfg.hiZCulling = !g_cfg.hiZCulling;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B hiZCulling = %s (live)", g_cfg.hiZCulling ? "ON" : "OFF");
		} else if (_stricmp(sub, "wt") == 0) {
			g_cfg.worldTextGpu = !g_cfg.worldTextGpu;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B worldTextGpu = %s (live)", g_cfg.worldTextGpu ? "ON" : "OFF");
		} else {
			_snprintf_s(msg, sizeof(msg), _TRUNCATE,
			            "-> MC A/B: font=%d replay=%d cam=%d ret=%d hiz=%d wt=%d | /mc ab <font|replay|cam|ret|hiz|wt>",
			            g_cfg.fontAtlas ? 1 : 0, g_cfg.decoupledTick ? 1 : 0, g_cfg.cameraInterp ? 1 : 0,
			            g_cfg.retainedStatic ? 1 : 0, g_cfg.hiZCulling ? 1 : 0, g_cfg.worldTextGpu ? 1 : 0);
		}
		SendSampChatInfo(msg);
		LogInfo("%s", msg);
		return;
	}
	if (_strnicmp(arg, "lang", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0')) {
		const char *sub = arg + 4;
		while (*sub == ' ' || *sub == '\t') ++sub;
		if (_stricmp(sub, "en") == 0 || _stricmp(sub, "english") == 0) g_cfg.english = true;
		else if (_stricmp(sub, "ru") == 0 || _stricmp(sub, "russian") == 0) g_cfg.english = false;
		else g_cfg.english = !g_cfg.english;
		SaveConfig();
		SendSampChatInfo(g_cfg.english
			? "{FF6EC7}<ModernCore> {FFFFFF}Language: {A8FFB0}English {CCCCCC}(ModernCore.ini updated)"
			: "{FF6EC7}<ModernCore> {FFFFFF}Язык: {A8FFB0}Русский {CCCCCC}(ModernCore.ini обновлён)");
		return;
	}
	if (_stricmp(arg, "update") == 0) {
		AutoUpdaterCheckNow();
		return;
	}
	SendMcCommandList();
}

} // namespace

void InitOverlayController()
{
	g_selectedRow = 0;
	g_hoverRow    = -1;
	g_cmdRegDone  = false;
	g_welcomeSent = false;
	g_spawnedAtMs = 0;
	UiSetHudVisible(g_cfg.hudEnabled);
	UiSetMenuOpen(false);
	SyncSelection();
}

void SetOverlayCursorContext(HWND hwnd, bool (*d3dCursorVisFn)())
{
	g_gameHwnd       = hwnd;
	g_d3dCursorVisFn = d3dCursorVisFn;
}

void TickOverlayController()
{
	if (!g_cmdRegDone) {
		if (RegisterSampCommand("mc", &hkCmdMc))
			g_cmdRegDone = true;
	} else {
		static uint32_t s_cmdCheckTick = 0;
		if ((++s_cmdCheckTick & 63u) == 0u)
			EnsureSampCommandsRegistered();
		if (!g_welcomeSent) {
			// Wait 1.0s after actual in-world spawn (past login/class-select MODE_FIXED camera) and send once.
			if (IsLocalPlayerSpawned()) {
				const ULONGLONG now = GetTickCount64();
				if (g_spawnedAtMs == 0) g_spawnedAtMs = now;
				if (now - g_spawnedAtMs >= 1000u) {
					g_welcomeSent = true;
					char wmsg[256]{};
					_snprintf_s(wmsg, sizeof(wmsg), _TRUNCATE,
					            "{FF6EC7}<ModernCore 1.0 beta> {FFFFFF}by {FF6EC7}Softik Inquisitor {FFFFFF}loaded! %s | /mc | tg: @softik_inquisitor",
					            g_cfg.hudToggleKeyName);
					SendSampChatInfo(wmsg);
				}
			} else {
				g_spawnedAtMs = 0;
			}
		}
	}
	IssueReportPollChatStatus();
	AutoUpdaterPollChatStatus();
	DebugSessionPollTick();
	// Edge-triggered F9 / HudToggleKey fallback (throttled to ~60 Hz instead of every 350+ Hz Sim tick).
	static DWORD s_lastKeyPollMs = 0;
	static bool  s_f9Down        = false;
	static bool  s_hudDown       = false;
	const DWORD nowKeyMs = GetTickCount();
	if ((nowKeyMs - s_lastKeyPollMs) >= 16u) {
		s_lastKeyPollMs = nowKeyMs;
		const bool nowF9  = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
		const bool nowHud = (g_cfg.hudToggleVk != 0u) && ((GetAsyncKeyState(static_cast<int>(g_cfg.hudToggleVk)) & 0x8000) != 0);
		auto isOwnForeground = []() -> bool {
			HWND fg = GetForegroundWindow();
			DWORD fgPid = 0;
			if (fg) GetWindowThreadProcessId(fg, &fgPid);
			return fgPid == GetCurrentProcessId();
		};
		const bool fgOk = isOwnForeground();
		if (nowF9 && !s_f9Down && fgOk) {
			RequestFrameDump();
			SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}1-frame dump armed {CCCCCC}(F9 -> ModernCore_dump.log)");
		}
		if (nowHud && !s_hudDown && fgOk) {
			g_cfg.hudEnabled = !g_cfg.hudEnabled;
			UiSetHudVisible(g_cfg.hudEnabled);
			SaveConfig();
			LogInfo("Overlay: HUD toggled (%s) -> %d", g_cfg.hudToggleKeyName, g_cfg.hudEnabled ? 1 : 0);
		}
		s_f9Down  = nowF9;
		s_hudDown = nowHud;

		// Poll HUD Telegram link hover & click so it works even when SA-MP/CEF/ImGui swallows WndProc mouse events.
		static bool s_lbtnDown = false;
		const int primBtn = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
		const bool nowLbtn = (GetAsyncKeyState(primBtn) & 0x8000) != 0;
		const HWND hwnd = (g_gameHwnd && IsWindow(g_gameHwnd)) ? g_gameHwnd : GetForegroundWindow();
		bool tgHov = false;
		if (fgOk && hwnd && IsCursorVisibleNow()) {
			POINT pt{};
			if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt))
				tgHov = HitTestHudTg(hwnd, pt.x, pt.y);
		}
		g_hudTgHovered.store(tgHov, std::memory_order_relaxed);
		if (tgHov && nowLbtn && !s_lbtnDown)
			TryOpenTgUrl();
		s_lbtnDown = nowLbtn;
	}
	ApplyMenuCursorLock(false);
}

void ShutdownOverlayController()
{
	ApplyMenuCursorLock(false);
	g_gameHwnd       = nullptr;
	g_d3dCursorVisFn = nullptr;
	g_hudTgHovered.store(false, std::memory_order_relaxed);
	UiSetMenuOpen(false);
	UiSetHudVisible(false);
}

bool HandleOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (msg == WM_KEYDOWN || msg == WM_KEYUP || msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP)
		mc::sim::NotifyArizonaApiKeyEvent();
	if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
		if (wParam == VK_F9 || (g_cfg.hudToggleVk != 0u && wParam == static_cast<WPARAM>(g_cfg.hudToggleVk)))
			return true; // Handled uniformly via edge-triggered GetAsyncKeyState in TickOverlayController (zero double-toggle).
		if (UiIsMenuOpen()) {
			if (wParam == VK_ESCAPE) { UiSetMenuOpen(false); SyncSelection(); return true; }
			if (wParam == VK_UP)     { g_selectedRow = (g_selectedRow + kMenuRowCount - 1) % kMenuRowCount; SyncSelection(); return true; }
			if (wParam == VK_DOWN)   { g_selectedRow = (g_selectedRow + 1) % kMenuRowCount; SyncSelection(); return true; }
			if (wParam == VK_LEFT)   { ActivateMenuRow(g_selectedRow, -1); return true; }
			if (wParam == VK_RIGHT || wParam == VK_RETURN || wParam == VK_SPACE) { ActivateMenuRow(g_selectedRow, 1); return true; }
		}
	}

	if (!UiIsMenuOpen()) {
		if (msg == WM_MOUSEMOVE) {
			const int32_t mx = GET_X_LPARAM(lParam);
			const int32_t my = GET_Y_LPARAM(lParam);
			g_hudTgHovered.store(IsCursorVisibleNow() && HitTestHudTg(hwnd, mx, my), std::memory_order_relaxed);
			return false;
		}
		if (msg == WM_LBUTTONDOWN) {
			const int32_t mx = GET_X_LPARAM(lParam);
			const int32_t my = GET_Y_LPARAM(lParam);
			if (IsCursorVisibleNow() && HitTestHudTg(hwnd, mx, my)) {
				TryOpenTgUrl();
				return true;
			}
			return false;
		}
		if (msg == WM_SETCURSOR) {
			if (g_hideCursorFrames > 0) {
				SetCursor(nullptr);
				return true;
			}
			if (IsCursorVisibleNow() && g_hudTgHovered.load(std::memory_order_relaxed)) {
				static HCURSOR s_hand = LoadCursorA(nullptr, IDC_HAND);
				SetCursor(s_hand);
				return true;
			}
		}
		return false;
	}

	if (msg == WM_SETCURSOR) {
		static HCURSOR s_arrow = LoadCursorA(nullptr, IDC_ARROW);
		static HCURSOR s_hand  = LoadCursorA(nullptr, IDC_HAND);
		SetCursor(g_hudTgHovered.load(std::memory_order_relaxed) ? s_hand : s_arrow);
		return true;
	}

	if (msg == WM_MOUSEMOVE) {
		g_mouseX   = GET_X_LPARAM(lParam);
		g_mouseY   = GET_Y_LPARAM(lParam);
		g_hudTgHovered.store(HitTestHudTg(hwnd, g_mouseX, g_mouseY), std::memory_order_relaxed);
		g_hoverRow = HitTestRow(hwnd, g_mouseX, g_mouseY);
		if (g_hoverRow >= 0 && g_hoverRow < kMenuRowCount) g_selectedRow = g_hoverRow;
		SyncSelection();
		return true;
	}
	if (msg == WM_LBUTTONDOWN) {
		g_mouseX = GET_X_LPARAM(lParam);
		g_mouseY = GET_Y_LPARAM(lParam);
		if (HitTestHudTg(hwnd, g_mouseX, g_mouseY)) {
			TryOpenTgUrl();
			return true;
		}
		const int32_t hit = HitTestRow(hwnd, g_mouseX, g_mouseY);
		if (hit == kTgBtnHitId) {
			ShellExecuteA(nullptr, "open", kTgUrl, nullptr, nullptr, SW_SHOWNORMAL);
		} else if (hit >= 0 && hit < kMenuRowCount) {
			g_selectedRow = hit;
			g_hoverRow    = hit;
			// Clicking left half of value stepper decrements; right half increments.
			int dir = 1;
			RECT rc{};
			if ((hit == 1 || hit == 2 || hit == 3 || hit == 6) && GetClientRect(hwnd, &rc)) {
				const int32_t px = (rc.right - rc.left) - kPanelWidth;
				const int32_t valMid = px + kPanelWidth - kPanelPadX - 68;
				if (g_mouseX < valMid && g_mouseX > px + kPanelWidth - 200)
					dir = -1;
			}
			ActivateMenuRow(hit, dir);
			SyncSelection();
		} else {
			// Click outside right-docked drawer closes cleanly.
			RECT rc{};
			if (GetClientRect(hwnd, &rc)) {
				const int32_t px = (rc.right - rc.left) - kPanelWidth;
				if (g_mouseX < px) {
					UiSetMenuOpen(false);
					SyncSelection();
				}
			}
		}
		return true;
	}
	if (msg == WM_LBUTTONUP || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP)
		return true;

	return false;
}

const char *GetMenuSectionBeforeRow(int32_t row)
{
	switch (row) {
	case 0: return Tr("ПРОИЗВОДИТЕЛЬНОСТЬ И FPS", "PERFORMANCE & PACING");
	case 3: return Tr("ГРАФИКА И КАМЕРА", "VISUALS & CAMERA");
	case 6: return Tr("СИСТЕМА", "SYSTEM");
	default: return nullptr;
	}
}

int32_t GetMenuRowTopY(int32_t row)
{
	int32_t y = kHeaderHeight + 10;
	for (int32_t i = 0; i <= row; ++i) {
		if (GetMenuSectionBeforeRow(i) != nullptr)
			y += kSectionHeight + (i > 0 ? 8 : 0);
		if (i < row)
			y += kRowHeight;
	}
	return y;
}

const char *GetMenuRowLabel(int32_t row)
{
	static constexpr const char *kRu[kMenuRowCount] = {
		"HUD телеметрии (F12)",
		"Лимит FPS",
		"Частота тиков (Sim Hz)",
		"Ambient Occlusion (HBAO+)",
		"3D репроекция (0ms камера)",
		"Окно без рамок",
		"Язык / Language",
		"Сбросить настройки"
	};
	static constexpr const char *kEn[kMenuRowCount] = {
		"Telemetry HUD (F12)",
		"Max FPS Cap",
		"Sim Tick Rate",
		"Ambient Occlusion (HBAO+)",
		"True-3D Reprojection (0ms)",
		"Borderless Window",
		"Language / Язык",
		"Reset to Defaults"
	};
	if (row < 0 || row >= kMenuRowCount) return "";
	return g_cfg.english ? kEn[row] : kRu[row];
}

const char *GetMenuRowDesc1(int32_t row)
{
	static constexpr const char *kRu[kMenuRowCount] = {
		"Минималистичный счётчик FPS, ms, Sim Hz и GPU ms снизу экрана.",
		"Ограничитель визуального FPS (0 = Без лимита). Также /mc fps.",
		"Частота физики игры. По умолчанию 100 Гц; если выше лимита FPS",
		"Мягкие контактные тени HBAO+ (как NVIDIA Inspector AO) на D3D11.",
		"Честный 3D-рендер между тиками Sim (0ms камера + движение машин/педов).",
		"Оконный режим без рамок (применяется после перезапуска игры).",
		"Переключает язык меню и автоматически обновляет ModernCore.ini.",
		"Возвращает все параметры ModernCore к рекомендуемым значениям."
	};
	static constexpr const char *kEn[kMenuRowCount] = {
		"Minimal bottom-center FPS, frametime, Sim Hz and GPU ms counter.",
		"Caps visual frame rate (0 = Unlimited). Also changeable via /mc fps.",
		"Game physics tick rate. Default 100 Hz; set higher than Max FPS",
		"Native D3D11 HBAO+ contact shadows (NVIDIA Inspector AO look).",
		"Real 3D GPU re-render between Sim ticks (0ms camera + smooth vehicles/peds).",
		"Forces borderless fullscreen window (takes effect after restart).",
		"Switches menu language and auto-rewrites ModernCore.ini comments.",
		"Restores all ModernCore settings to recommended defaults."
	};
	if (row < 0 || row >= kMenuRowCount) return "";
	return g_cfg.english ? kEn[row] : kRu[row];
}

const char *GetMenuRowDesc2(int32_t row)
{
	static constexpr const char *kRu[kMenuRowCount] = {
		"Переключается в любой момент по F12 (HudToggleKey) или /mc hud.",
		"В паре с высоким Sim Hz включает сабтик для плавного +C.",
		"(напр. 300-500 Гц при 130 FPS) — включается сабтик для +C.",
		"Применяется на лету, не темнит HUD и небо. По умолчанию ВЫКЛ.",
		"ВКЛ = 400-1000 честных 3D FPS при Sim=100 Гц (ВЫКЛ = 1:1 SimHz).",
		"Мгновенный Alt-Tab без сброса D3D-устройства.",
		"По умолчанию — Русский. Также /mc lang ru | en.",
		"Сразу сохраняет чистый ModernCore.ini."
	};
	static constexpr const char *kEn[kMenuRowCount] = {
		"Toggle anytime with F12 (HudToggleKey) or /mc hud.",
		"Pair with a higher Sim Tick Rate for smooth subtick +C on laptops.",
		"(e.g. 300-500 Hz @ 130 FPS) to enable built-in Subtick for +C.",
		"Applies live without darkening HUD or sky. Default OFF.",
		"ON = 400-1000 true 3D FPS at 100 Hz Sim (OFF = 1:1 SimHz).",
		"Instant Alt-Tab without D3D device resets.",
		"Default is Russian. Also changeable via /mc lang ru | en.",
		"Writes clean ModernCore.ini immediately."
	};
	if (row < 0 || row >= kMenuRowCount) return "";
	return g_cfg.english ? kEn[row] : kRu[row];
}

void FormatMenuRowValue(int32_t row, char *outBuf, size_t outCap, bool &outIsAccent, bool &outIsStepper)
{
	outIsAccent  = false;
	outIsStepper = false;
	auto fmtBool = [&](bool v) {
		_snprintf_s(outBuf, outCap, _TRUNCATE, "%s", v ? Tr("ВКЛ", "ON") : Tr("ВЫКЛ", "OFF"));
		outIsAccent = v;
	};
	switch (row) {
	case 0: fmtBool(UiIsHudVisible()); break;
	case 1: {
		const uint32_t fps = GetMaxFps();
		if (fps == 0u) _snprintf_s(outBuf, outCap, _TRUNCATE, "%s", Tr("БЕЗ ЛИМИТА", "UNLIMITED"));
		else           _snprintf_s(outBuf, outCap, _TRUNCATE, "%u FPS", fps);
		outIsAccent  = (fps == 0u);
		outIsStepper = true;
		break;
	}
	case 2:
		if (g_cfg.simHz == 0u) _snprintf_s(outBuf, outCap, _TRUNCATE, "%s", Tr("1:1 FPS", "UNCAPPED"));
		else                   _snprintf_s(outBuf, outCap, _TRUNCATE, "%u HZ", g_cfg.simHz);
		outIsAccent  = true;
		outIsStepper = true;
		break;
	case 3: {
		const char *aoStr = (g_cfg.ambientOcclusion == 0u) ? Tr("ВЫКЛ", "OFF")
		                  : (g_cfg.ambientOcclusion == 1u) ? Tr("СРЕДНИЙ", "MEDIUM")
		                                                   : Tr("ВЫСОКИЙ", "HIGH");
		_snprintf_s(outBuf, outCap, _TRUNCATE, "%s", aoStr);
		outIsAccent  = (g_cfg.ambientOcclusion > 0u);
		outIsStepper = true;
		break;
	}
	case 4: fmtBool(g_cfg.cameraInterp); break;
	case 5: fmtBool(g_cfg.borderless); break;
	case 6:
		_snprintf_s(outBuf, outCap, _TRUNCATE, "%s", g_cfg.english ? "ENGLISH" : "РУССКИЙ");
		outIsAccent  = true;
		outIsStepper = true;
		break;
	case 7:
		_snprintf_s(outBuf, outCap, _TRUNCATE, "%s", Tr("СБРОС", "RESET"));
		outIsAccent = false;
		break;
	default:
		outBuf[0] = '\0';
		break;
	}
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
