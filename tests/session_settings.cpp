// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "core/config.cpp"
#include "ui/overlay_commands.cpp"

static int failures;
static void Check(bool ok, const char *message)
{
	if (ok) return;
	++failures;
	printf("FAIL %s\n", message);
}

int main()
{
	using namespace mc;
	char tmp[MAX_PATH]{};
	if (!GetTempPathA(MAX_PATH, tmp) || !GetTempFileNameA(tmp, "mcs", 0, g_iniPath)) return 2;
	struct Cleanup { ~Cleanup() { DeleteFileA(g_iniPath); } } cleanup;
	ResetConfigDefaults();
	LoadConfig();

	for (const char *name : { "font", "replay", "cam", "ret", "hiz", "wt" }) {
		char cmd[16]{};
		snprintf(cmd, sizeof(cmd), "ab %s", name);
		ui::hkCmdMc(cmd);
	}
	Check(!g_cfg.fontAtlas && !g_cfg.decoupledTick && !g_cfg.cameraInterp && !g_cfg.retainedStatic &&
	      !g_cfg.retainedDynamic && !g_cfg.retainedIm3D && !g_cfg.hiZCulling && !g_cfg.worldTextGpu, "ab works right away");
	ui::hkCmdMc("fps 144");
	Check(!g_cfg.fontAtlas && !g_cfg.cameraInterp, "saving ends the comparison");
	LoadConfig();
	Check(g_cfg.fontAtlas && g_cfg.decoupledTick && g_cfg.cameraInterp && g_cfg.retainedStatic &&
	      g_cfg.retainedDynamic && g_cfg.retainedIm3D && g_cfg.hiZCulling && g_cfg.worldTextGpu, "ab reached the INI");
	Check(GetMaxFps() == 144u, "the real change was not saved");

	// An explicit choice after the comparison is a normal setting, even if the value is the same.
	ui::hkCmdMc("ab cam");
	ui::hkCmdMc("cam 0");
	LoadConfig();
	Check(!g_cfg.cameraInterp, "explicit cam 0 after ab cam");
	ui::hkCmdMc("ab cam");
	ui::hkCmdMc("fps 100");
	LoadConfig();
	Check(!g_cfg.cameraInterp, "ab cam changed a saved 0");
	ui::hkCmdMc("ab cam");
	ui::hkCmdMc("cam");
	ui::hkCmdMc("cam");
	LoadConfig();
	Check(g_cfg.cameraInterp, "two switches after ab cam");
	ui::hkCmdMc("ab font");
	ui::hkCmdMc("reset");
	LoadConfig();
	Check(g_cfg.fontAtlas, "reset after ab font");
	printf("session_settings failures=%d\n", failures);
	return failures != 0;
}
