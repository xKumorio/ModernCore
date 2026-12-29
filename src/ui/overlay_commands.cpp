// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "overlay_controller.h"
#include "../core/version.h"
#include "overlay_model.h"
#include "../core/wine_env.h"
#include "../sim/arizona_graphics.h"
#include "../sim/subtick_policy.h"
#include "../core/config.h"
#include "../core/debug_session.h"
#include "../core/full_log.h"
#include "../core/log.h"
#include "../core/samp_detect.h"
#include "../core/telemetry.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace mc::ui {

namespace {

bool g_mcCommandRegistered = false;

void SendMcChatInfo(const char *text)
{
	char expanded[512]{};
	FormatMcCommandText(expanded, sizeof(expanded), text, g_cfg.chatCommandName);
	SendSampChatInfo(expanded);
}

void SendMcCommandList()
{
	char line[256]{};
	if (g_cfg.language != 0u) {
		SendSampChatInfo("{FF6EC7}=== " MC_VERSION_TITLE " Commands {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
		_snprintf_s(line, sizeof(line), _TRUNCATE, "{FF6EC7}%s {CCCCCC}- open settings menu | {FF6EC7}/mc hud {CCCCCC}- toggle HUD | {FF6EC7}/mc lang {FFFFFF}[ru|en|zh] {CCCCCC}| {FF6EC7}/mc reset", g_cfg.hudToggleKeyName);
		SendMcChatInfo(line);
		SendMcChatInfo("{FF6EC7}/mc fps {FFFFFF}<0|10-10000> {CCCCCC}- FPS limit (0 = unlimited)");
		SendMcChatInfo("{FF6EC7}/mc tick {FFFFFF}<0|20-1000> {CCCCCC}- Sim tickrate (100 default, 60-100 recommended for PvP)");
		SendMcChatInfo("{FF6EC7}/mc pedtick {FFFFFF}<0|20-1000> {CCCCCC}- Local player & car physics tickrate (100 default, 0 = off; alias: /mc cbug)");
		SendMcChatInfo("{FF6EC7}/mc ao {FFFFFF}<0|1|2> {CCCCCC}- Ambient Occlusion HBAO+ (0=off, 1=med, 2=high)");
		SendMcChatInfo("{FF6EC7}/mc cam {FFFFFF}[0|1] {CCCCCC}- 0ms RawInput camera + GPU motion interp | {FF6EC7}/mc fse {FFFFFF}[0|1] {CCCCCC}- Exclusive Fullscreen");
		SendMcChatInfo("{FF6EC7}/mc shadows {FFFFFF}<on|off>{CCCCCC}, {FF6EC7}/mc hdr {FFFFFF}<on|off> {CCCCCC}- Arizona effects; both off = fast buildings");
		SendMcChatInfo("{FF6EC7}/mc keep {FFFFFF}<on|off> {CCCCCC}- do not redraw finished shadows and reflections between ticks");
		SendMcChatInfo("{FF6EC7}/mc rescue {FFFFFF}<on|off|auto> {CCCCCC}- extra player & car tick after a slow one (auto = off under Wine)");
		SendMcChatInfo("{FF6EC7}/mc debug {FFFFFF}[rage] [sec] [note] {CCCCCC}- save a report in ModernCore.log, rage adds frame history");
		SendMcChatInfo("{FF6EC7}/mc log {FFFFFF}[0|1] {CCCCCC}- append full tick/frame/resource trace to ModernCore.log (session only)");
		SendSampChatInfo("{FF6EC7}=== " MC_VERSION_TITLE " Commands {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
	} else {
		SendSampChatInfo("{FF6EC7}=== Команды " MC_VERSION_TITLE " {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
		_snprintf_s(line, sizeof(line), _TRUNCATE, "{FF6EC7}%s {CCCCCC}- меню настроек | {FF6EC7}/mc hud {CCCCCC}- скрыть/показать HUD | {FF6EC7}/mc lang {FFFFFF}[ru|en|zh] {CCCCCC}| {FF6EC7}/mc reset", g_cfg.hudToggleKeyName);
		SendMcChatInfo(line);
		SendMcChatInfo("{FF6EC7}/mc fps {FFFFFF}<0|10-10000> {CCCCCC}- лимит FPS (0 = без лимита)");
		SendMcChatInfo("{FF6EC7}/mc tick {FFFFFF}<0|20-1000> {CCCCCC}- тики мира (100 дефолт, 60-100 для PvP/каптов)");
		SendMcChatInfo("{FF6EC7}/mc pedtick {FFFFFF}<0|20-1000> {CCCCCC}- тики физики персонажа/авто/стрельбы (100 дефолт, 0 = выкл; алиас: /mc cbug)");
		SendMcChatInfo("{FF6EC7}/mc ao {FFFFFF}<0|1|2> {CCCCCC}- Ambient Occlusion HBAO+ (0=выкл, 1=средний, 2=высокий)");
		SendMcChatInfo("{FF6EC7}/mc cam {FFFFFF}[0|1] {CCCCCC}- 0ms камера + GPU интерполяция | {FF6EC7}/mc fse {FFFFFF}[0|1] {CCCCCC}- Exclusive Fullscreen");
		SendMcChatInfo("{FF6EC7}/mc shadows {FFFFFF}<on|off>{CCCCCC}, {FF6EC7}/mc hdr {FFFFFF}<on|off> {CCCCCC}- эффекты Arizona; оба off = быстрые здания");
		SendMcChatInfo("{FF6EC7}/mc keep {FFFFFF}<on|off> {CCCCCC}- не рисовать готовые тени и отражения заново между тиками");
		SendMcChatInfo("{FF6EC7}/mc rescue {FFFFFF}<on|off|auto> {CCCCCC}- лишний такт персонажа/авто после медленного (auto = выкл в Wine)");
		SendMcChatInfo("{FF6EC7}/mc debug {FFFFFF}[rage] [сек] [описание] {CCCCCC}- сохранить отчёт в ModernCore.log, rage добавит кадры");
		SendMcChatInfo("{FF6EC7}/mc log {FFFFFF}[0|1] {CCCCCC}- писать подробный лог тиков/кадров/ресурсов в ModernCore.log (на эту сессию)");
		SendSampChatInfo("{FF6EC7}=== Команды " MC_VERSION_TITLE " {CCCCCC}(tg @softik_inquisitor) {FF6EC7}===");
	}
}

bool ParseToggle(const char *arg, bool &value)
{
	if (!*arg) {
		value = !value;
		return true;
	}
	unsigned long numeric = 0;
	if (!ParseRate(arg, 0, 1, numeric)) return false;
	value = numeric != 0;
	return true;
}

void __cdecl hkCmdMc(const char *arg)
{
	if (arg) {
		while (*arg == ' ' || *arg == '\t') ++arg;
	}
	// The commands below compare whole words, so a trailing space must not make them unknown.
	char trimmed[256]{};
	size_t len = arg ? strlen(arg) : 0u;
	if (len < sizeof(trimmed)) {
		while (len > 0u && (arg[len - 1u] == ' ' || arg[len - 1u] == '\t')) --len;
		if (len > 0u) memcpy(trimmed, arg, len);
		arg = trimmed;
	}
	LogInfo("SampCmd: /%s '%s'", g_cfg.chatCommandName, arg);
	if (arg[0] == '\0' || _stricmp(arg, "help") == 0) {
		SendMcCommandList();
		return;
	}
	if (_stricmp(arg, "menu") == 0) {
		ToggleOverlayMenu();
		return;
	}
	if ((_strnicmp(arg, "ao", 2) == 0 && (arg[2] == '\0' || arg[2] == ' ' || arg[2] == '\t')) ||
	    (_strnicmp(arg, "ambient", 7) == 0 && (arg[7] == '\0' || arg[7] == ' ' || arg[7] == '\t'))) {
		const char *sub = (_strnicmp(arg, "ambient", 7) == 0) ? (arg + 7) : (arg + 2);
		while (*sub == ' ' || *sub == '\t') ++sub;
		auto aoLabel = [](uint32_t v) -> const char * {
			if (g_cfg.language != 0u) return (v == 0u) ? "OFF (0)" : ((v == 1u) ? "MEDIUM (1)" : "HIGH / NVIDIA HQ (2)");
			return (v == 0u) ? "ВЫКЛ (0)" : ((v == 1u) ? "СРЕДНИЙ (1)" : "ВЫСОКИЙ / NVIDIA HQ (2)");
		};
		char msg[208]{};
		if (*sub == '\0') {
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Ambient Occlusion: {A8FFB0}%s {CCCCCC}(/mc ao <0 | 1 | 2>)", aoLabel(g_cfg.ambientOcclusion));
			SendMcChatInfo(msg);
			return;
		}
		uint32_t nextAo = 99u;
		if (_stricmp(sub, "0") == 0 || _stricmp(sub, "off") == 0)                                     nextAo = 0u;
		else if (_stricmp(sub, "1") == 0 || _stricmp(sub, "med") == 0 || _stricmp(sub, "medium") == 0) nextAo = 1u;
		else if (_stricmp(sub, "2") == 0 || _stricmp(sub, "high") == 0 || _stricmp(sub, "hq") == 0)    nextAo = 2u;
		if (nextAo > 2u) {
			SendMcChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc ao <0 (off) | 1 (medium) | 2 (high)>");
			return;
		}
		g_cfg.ambientOcclusion = nextAo;
		SaveConfig();
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Ambient Occlusion: {A8FFB0}%s", aoLabel(g_cfg.ambientOcclusion));
		SendMcChatInfo(msg);
		LogInfo("Overlay: user set AmbientOcclusion=%u via /mc ao", g_cfg.ambientOcclusion);
		return;
	}
	if (_strnicmp(arg, "fse", 3) == 0 && (arg[3] == '\0' || arg[3] == ' ' || arg[3] == '\t')) {
		const char *p = arg + 3;
		while (*p == ' ' || *p == '\t') ++p;
		if (!ParseToggle(p, g_cfg.exclusiveFullscreen)) {
			SendMcChatInfo("-> ModernCore /mc fse [0|1]");
			return;
		}
		if (g_cfg.exclusiveFullscreen) g_cfg.borderless = false;
		SaveConfig();
		char msg[180]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}True Exclusive Fullscreen: {A8FFB0}%s {CCCCCC}(/mc fse)", g_cfg.exclusiveFullscreen ? "ON" : "OFF");
		SendMcChatInfo(msg);
		LogInfo("Overlay: user set ExclusiveFullscreen=%d via /mc fse", g_cfg.exclusiveFullscreen ? 1 : 0);
		return;
	}
	if (_strnicmp(arg, "cam", 3) == 0 && (arg[3] == '\0' || arg[3] == ' ' || arg[3] == '\t')) {
		const char *p = arg + 3;
		while (*p == ' ' || *p == '\t') ++p;
		if (!ParseToggle(p, g_cfg.cameraInterp)) {
			SendMcChatInfo("-> ModernCore /mc cam [0|1]");
			return;
		}
		KeepSessionSetting(&Config::cameraInterp);
		SaveConfig();
		char msg[180]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}0ms Camera + Sub-Tick Motion: {A8FFB0}%s {CCCCCC}(/mc cam)", g_cfg.cameraInterp ? "ON" : "OFF");
		SendMcChatInfo(msg);
		LogInfo("Overlay: user set CameraInterp=%d via /mc cam", g_cfg.cameraInterp ? 1 : 0);
		return;
	}
	if (_strnicmp(arg, "log", 3) == 0 && (arg[3] == '\0' || arg[3] == ' ' || arg[3] == '\t')) {
		const char *p = arg + 3;
		while (*p == ' ' || *p == '\t') ++p;
		if (!ParseToggle(p, g_cfg.fullLog)) {
			SendMcChatInfo("-> ModernCore /mc log [0|1]");
			return;
		}
		SyncFullLog();
		char msg[200]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Full log: {A8FFB0}%s {CCCCCC}(ModernCore.log, /mc log)", g_cfg.fullLog ? "ON" : "OFF");
		SendMcChatInfo(msg);
		return;
	}
	if (_stricmp(arg, "hud") == 0) {
		g_cfg.hudEnabled = !g_cfg.hudEnabled;
		UiSetHudVisible(g_cfg.hudEnabled);
		SaveConfig();
		char msg[160]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Telemetry HUD: {A8FFB0}%s {CCCCCC}(%s)", g_cfg.hudEnabled ? "ON" : "OFF", g_cfg.hudToggleKeyName);
		SendMcChatInfo(msg);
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
		DebugSessionCommand(sub);
		return;
	}
	if (_strnicmp(arg, "tick", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0')) {
		const char *sub = arg + 4;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[192]{};
		if (*sub == '\0') {
			if (g_cfg.simHz == 0u) _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}Uncapped (0) {CCCCCC}(/mc tick <0 | 20-1000>)");
			else                   _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}%u Hz {CCCCCC}(/mc tick <0 | 20-1000>)", g_cfg.simHz);
			SendMcChatInfo(msg);
			return;
		}
		unsigned long val = 0;
		if (!ParseRate(sub, 20, 1000, val)) {
			SendMcChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc tick <0 (uncapped) | 20-1000>");
			return;
		}
		g_cfg.simHz = static_cast<uint32_t>(val);
		SaveConfig();
		if (g_cfg.simHz == 0u) _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}Uncapped (0)");
		else _snprintf_s(msg, sizeof(msg), _TRUNCATE, g_cfg.simHz < 60u ? "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {FFCC66}%u Hz {CCCCCC}(<60 Hz slows enemy anims; 60-100 Hz for PvP)" : "{FF6EC7}<ModernCore> {FFFFFF}Sim tick: {A8FFB0}%u Hz", g_cfg.simHz);
		SendMcChatInfo(msg);
		LogInfo("Overlay: user set SimHz=%u via /mc tick", g_cfg.simHz);
		return;
	}
	if (_strnicmp(arg, "rescue", 6) == 0 && (arg[6] == ' ' || arg[6] == '\t' || arg[6] == '\0')) {
		const char *sub = arg + 6;
		while (*sub == ' ' || *sub == '\t') ++sub;
		if (_stricmp(sub, "on") == 0 || strcmp(sub, "1") == 0) g_cfg.pedTickRescue = 1;
		else if (_stricmp(sub, "off") == 0 || strcmp(sub, "0") == 0) g_cfg.pedTickRescue = 0;
		else if (_stricmp(sub, "auto") == 0) g_cfg.pedTickRescue = -1;
		else if (*sub) {
			SendMcChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc rescue <on | off | auto>");
			return;
		}
		const bool on = sim::PedTickRescueEnabled(g_cfg.pedTickRescue, IsRunningUnderWine());
		if (*sub) {
			SaveConfig();
			LogInfo("Overlay: user set PedTickRescue=%d via /mc rescue (now %s)", g_cfg.pedTickRescue, on ? "on" : "off");
		}
		char msg[224]{};
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Extra tick after a slow one: {A8FFB0}%s%s {CCCCCC}(/mc rescue <on | off | auto>)",
		            on ? "ON" : "OFF", g_cfg.pedTickRescue < 0 ? " (auto)" : "");
		SendMcChatInfo(msg);
		return;
	}
	const bool isAzShadows = _strnicmp(arg, "shadows", 7) == 0 && (arg[7] == ' ' || arg[7] == '\t' || arg[7] == '\0');
	const bool isAzHdr     = _strnicmp(arg, "hdr", 3) == 0 && (arg[3] == ' ' || arg[3] == '\t' || arg[3] == '\0');
	const bool isKeep      = _strnicmp(arg, "keep", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0');
	if (isAzShadows || isAzHdr || isKeep) {
		const char *name = isAzShadows ? "shadows" : isAzHdr ? "hdr" : "keep";
		const char *sub  = arg + strlen(name);
		while (*sub == ' ' || *sub == '\t') ++sub;
		bool &setting = isAzShadows ? g_cfg.arizonaShadows : isAzHdr ? g_cfg.arizonaHdr : g_cfg.replayKeepTargets;
		const bool turnOn = _stricmp(sub, "on") == 0 || strcmp(sub, "1") == 0;
		char msg[224]{};
		if (*sub && !turnOn && _stricmp(sub, "off") != 0 && strcmp(sub, "0") != 0) {
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc %s <on | off>", name);
			SendMcChatInfo(msg);
			return;
		}
		if (*sub) {
			setting = turnOn;
			SaveConfig();
			sim::RequestArizonaGraphicsUpdate();
			LogInfo("Overlay: user set %s=%d via /mc %s", isAzShadows ? "ArizonaShadows" : isAzHdr ? "ArizonaHdr" : "ReplayKeepTargets", turnOn ? 1 : 0, name);
		}
		if (isKeep) {
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Keep shadows and reflections between ticks: {A8FFB0}%s", setting ? "ON" : "OFF");
			SendMcChatInfo(msg);
			return;
		}
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Arizona %s: {A8FFB0}%s%s", name,
		            setting ? "as set in the game" : "OFF",
		            sim::GetArizonaGraphicsState().present ? "" : " {FFCC66}(arizona.asi graphics not found)");
		SendMcChatInfo(msg);
		return;
	}
	const bool isPedTickCmd = (_strnicmp(arg, "pedtick", 7) == 0 && (arg[7] == ' ' || arg[7] == '\t' || arg[7] == '\0'));
	const bool isCbugAlias  = (_strnicmp(arg, "cbug", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0'));
	if (isPedTickCmd || isCbugAlias) {
		const char *sub = arg + (isPedTickCmd ? 7 : 4);
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[224]{};
		if (*sub == '\0') {
			if (g_cfg.pedTickHz == 0u) _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Ped tick: {A8FFB0}OFF (0) {CCCCCC}(/mc pedtick <0 | 20-1000>)");
			else                       _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Ped tick: {A8FFB0}%u Hz {CCCCCC}(Sim: %u Hz | /mc pedtick <0 | 20-1000>)", g_cfg.pedTickHz, g_cfg.simHz);
			SendMcChatInfo(msg);
			return;
		}
		unsigned long val = 0;
		if (!ParseRate(sub, 20, 1000, val)) {
			SendMcChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc pedtick <0 (off) | 20-1000>");
			return;
		}
		g_cfg.pedTickHz = static_cast<uint32_t>(val);
		SaveConfig();
		if (g_cfg.pedTickHz == 0u) _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Ped tick: {A8FFB0}OFF (0) {CCCCCC}(local player uses world SimHz)");
		else                       _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}Ped tick: {A8FFB0}%u Hz {CCCCCC}(local ped, +C & car physics)", g_cfg.pedTickHz);
		SendMcChatInfo(msg);
		LogInfo("Overlay: user set PedTick=%u via /mc %s (SimHz=%u)", g_cfg.pedTickHz, isPedTickCmd ? "pedtick" : "cbug", g_cfg.simHz);
		return;
	}
	if (_strnicmp(arg, "fps", 3) == 0 && (arg[3] == ' ' || arg[3] == '\t' || arg[3] == '\0')) {
		const char *sub = arg + 3;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[192]{};
		if (*sub == '\0') {
			const uint32_t cur = GetMaxFps();
			if (cur == 0u) _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}Unlimited (0) {CCCCCC}(/mc fps <0 | 10-10000>)");
			else           _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}%u {CCCCCC}(/mc fps <0 | 10-10000>)", cur);
			SendMcChatInfo(msg);
			return;
		}
		unsigned long val = 0;
		if (!ParseRate(sub, 10, 10000, val)) {
			SendMcChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Usage: {CCCCCC}/mc fps <0 (unlimited) | 10-10000>");
			return;
		}
		SetMaxFps(static_cast<uint32_t>(val), true);
		if (val == 0ul) _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}Unlimited {CCCCCC}(Sim: %u Hz)", g_cfg.simHz);
		else            _snprintf_s(msg, sizeof(msg), _TRUNCATE, "{FF6EC7}<ModernCore> {FFFFFF}FPS limit: {A8FFB0}%lu {CCCCCC}(Sim: %u Hz)", val, g_cfg.simHz);
		SendMcChatInfo(msg);
		LogInfo("Overlay: user set MaxFps=%lu via /mc fps (SimHz=%u)", val, g_cfg.simHz);
		return;
	}
	if (_strnicmp(arg, "ab", 2) == 0 && (arg[2] == ' ' || arg[2] == '\t' || arg[2] == '\0')) {
		const char *sub = arg + 2;
		while (*sub == ' ' || *sub == '\t') ++sub;
		char msg[160]{};
		if (_stricmp(sub, "font") == 0) {
			SetForSession(&Config::fontAtlas, !g_cfg.fontAtlas);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B fontAtlas = %s (live)", g_cfg.fontAtlas ? "ON" : "OFF");
		} else if (_stricmp(sub, "replay") == 0) {
			SetForSession(&Config::decoupledTick, !g_cfg.decoupledTick);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B decoupledReplay = %s (live)", g_cfg.decoupledTick ? "ON" : "OFF");
		} else if (_stricmp(sub, "cam") == 0) {
			SetForSession(&Config::cameraInterp, !g_cfg.cameraInterp);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B cameraInterp = %s (live)", g_cfg.cameraInterp ? "ON" : "OFF");
		} else if (_stricmp(sub, "ret") == 0) {
			const bool next = !(g_cfg.retainedStatic || g_cfg.retainedDynamic || g_cfg.retainedIm3D);
			for (auto field : { &Config::retainedStatic, &Config::retainedDynamic, &Config::retainedIm3D }) SetForSession(field, next);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B retained(Static/Dyn/Im3D) = %s (live)", next ? "ON" : "OFF");
		} else if (_stricmp(sub, "skin") == 0) {
			SetForSession(&Config::retainedSkins, !g_cfg.retainedSkins);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B characters drawn by = %s (live)", g_cfg.retainedSkins ? "ModernCore" : "the game");
		} else if (_stricmp(sub, "hiz") == 0) {
			SetForSession(&Config::hiZCulling, !g_cfg.hiZCulling);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B hiZCulling = %s (live)", g_cfg.hiZCulling ? "ON" : "OFF");
		} else if (_stricmp(sub, "delay") == 0) {
			// Like worldMips, this has no INI entry and needs no slot for a saved value.
			g_cfg.cameraPoseDelay = !g_cfg.cameraPoseDelay;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B cameraPoseDelay = %s (live, no interpolation lag when OFF)", g_cfg.cameraPoseDelay ? "ON" : "OFF");
		} else if (_stricmp(sub, "mip") == 0) {
			g_cfg.worldMips = !g_cfg.worldMips;
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B worldMips = %s (live)", g_cfg.worldMips ? "ON" : "OFF");
		} else if (_stricmp(sub, "wt") == 0) {
			SetForSession(&Config::worldTextGpu, !g_cfg.worldTextGpu);
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> MC A/B worldTextGpu = %s (live)", g_cfg.worldTextGpu ? "ON" : "OFF");
		} else {
			_snprintf_s(msg, sizeof(msg), _TRUNCATE,
			            "-> MC A/B: font=%d replay=%d cam=%d ret=%d hiz=%d wt=%d mip=%d delay=%d | /mc ab <font|replay|cam|ret|skin|hiz|wt|mip|delay>",
			            g_cfg.fontAtlas ? 1 : 0, g_cfg.decoupledTick ? 1 : 0, g_cfg.cameraInterp ? 1 : 0,
			            g_cfg.retainedStatic ? 1 : 0, g_cfg.hiZCulling ? 1 : 0, g_cfg.worldTextGpu ? 1 : 0, g_cfg.worldMips ? 1 : 0,
			            g_cfg.cameraPoseDelay ? 1 : 0);
		}
		SendMcChatInfo(msg);
		LogInfo("%s", msg);
		return;
	}
	if (_strnicmp(arg, "lang", 4) == 0 && (arg[4] == ' ' || arg[4] == '\t' || arg[4] == '\0')) {
		const char *sub = arg + 4;
		while (*sub == ' ' || *sub == '\t') ++sub;
		if (_stricmp(sub, "en") == 0 || _stricmp(sub, "english") == 0) g_cfg.language = 1u;
		else if (_stricmp(sub, "ru") == 0 || _stricmp(sub, "russian") == 0) g_cfg.language = 0u;
		else if (_stricmp(sub, "zh") == 0 || _stricmp(sub, "cn") == 0 || _stricmp(sub, "chinese") == 0) g_cfg.language = 2u;
		else if (!*sub) g_cfg.language = static_cast<uint8_t>((g_cfg.language + 1u) % 3u);
		else {
			SendMcChatInfo("-> ModernCore /mc lang [ru|en|zh]");
			return;
		}
		SaveConfig();
		SendSampChatInfo(g_cfg.language == 2u
			? "{FF6EC7}<ModernCore> {FFFFFF}Language: {A8FFB0}Chinese (ZH) {CCCCCC}(ModernCore.ini updated)"
			: (g_cfg.language == 1u
				? "{FF6EC7}<ModernCore> {FFFFFF}Language: {A8FFB0}English {CCCCCC}(ModernCore.ini updated)"
				: "{FF6EC7}<ModernCore> {FFFFFF}Язык: {A8FFB0}Русский {CCCCCC}(ModernCore.ini обновлён)"));
		return;
	}
	SendMcCommandList();
}

} // namespace

bool TryRegisterMcCommand()
{
	const auto result = SetSampCommandName(g_cfg.chatCommandName, &hkCmdMc);
	if (result == SampCommandEditResult::Unsupported && !ScanSampModule().hasNativeCommandTable &&
	    _stricmp(g_cfg.chatCommandName, "mc") == 0) {
		g_mcCommandRegistered = RegisterSampCommand("mc", &hkCmdMc);
		return g_mcCommandRegistered;
	}
	g_mcCommandRegistered = result == SampCommandEditResult::Applied;
	return result != SampCommandEditResult::WaitingForInput;
}

bool IsMcCommandRegistered() { return g_mcCommandRegistered; }

SampCommandEditResult ApplyMcCommandName(const char *name)
{
	const auto result = SetSampCommandName(name, &hkCmdMc);
	if (result == SampCommandEditResult::Applied) {
		strcpy_s(g_cfg.chatCommandName, name);
		g_mcCommandRegistered = true;
	}
	return result;
}

} // namespace mc::ui
