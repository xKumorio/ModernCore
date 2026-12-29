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
#include "core/config.h"
#include <cstdio>
#include <string>
#include <windows.h>

static unsigned failures;
static void Check(bool ok, const char *what)
{
	if (!ok) { ++failures; std::printf("FAIL %s\n", what); }
}

static std::string Read(const std::wstring &path)
{
	std::string text;
	HANDLE hf = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                        nullptr, OPEN_EXISTING, 0, nullptr);
	if (hf == INVALID_HANDLE_VALUE) return text;
	char buf[1024];
	DWORD got = 0;
	while (ReadFile(hf, buf, sizeof(buf), &got, nullptr) && got) text.append(buf, got);
	CloseHandle(hf);
	return text;
}

static bool Save(uint32_t fps, const std::wstring &ini)
{
	mc::SetMaxFps(fps, true);
	return Read(ini).find("\r\nMaxFps=" + std::to_string(fps) + "\r\n") != std::string::npos;
}

int main()
{
	// InitPaths puts the INI next to the module, so load one from a private folder.
	wchar_t temp[MAX_PATH]{}, system[MAX_PATH]{};
	GetTempPathW(MAX_PATH, temp);
	GetSystemDirectoryW(system, MAX_PATH);
	const std::wstring dir = std::wstring(temp) + L"mc_ini_save_" + std::to_wstring(GetCurrentProcessId());
	const std::wstring dll = dir + L"\\plugin.dll", ini = dir + L"\\ModernCore.ini";
	const std::wstring old = dir + L"\\old.ini";
	CreateDirectoryW(dir.c_str(), nullptr);
	CopyFileW((std::wstring(system) + L"\\version.dll").c_str(), dll.c_str(), FALSE);
	HMODULE mod = LoadLibraryExW(dll.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
	if (!mod) return 2;
	mc::InitPaths(mod);

	Check(Save(111, ini), "first save creates the INI");
	const std::string before = Read(ini);

	// A second name for the same file shows whether a save touches the old contents.
	Check(CreateHardLinkW(old.c_str(), ini.c_str(), nullptr) != 0, "hard link");
	Check(Save(122, ini), "second save");
	Check(!before.empty() && Read(old) == before, "the previous INI is replaced, not truncated");

	HANDLE editor = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
	const auto beforeLockedSave = Read(ini);
	Check(editor != INVALID_HANDLE_VALUE && !Save(133, ini) && Read(ini) == beforeLockedSave,
	      "an editor denying replacement must not cause an in-place write");
	if (editor != INVALID_HANDLE_VALUE) CloseHandle(editor);
	Check(Save(133, ini), "save after the editor releases the file");

	SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_READONLY);
	Check(!Save(144, ini) && Read(ini).find("\r\nMaxFps=133\r\n") != std::string::npos, "read-only INI stays as it was");
	SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_NORMAL);
	WIN32_FIND_DATAW found{};
	HANDLE files = FindFirstFileW((ini + L"*.tmp").c_str(), &found);
	Check(files == INVALID_HANDLE_VALUE, "no temporary file left behind");
	if (files != INVALID_HANDLE_VALUE) FindClose(files);

	// The Russian INI template is the longest (~8 KB) and must never silently overflow the writer buffer
	// even with a long ChatCommand, 3-key MenuKey combo, and AutoDumpFrame enabled.
	mc::g_cfg.language = 0u;
	strcpy_s(mc::g_cfg.chatCommandName, sizeof(mc::g_cfg.chatCommandName), "moderncore_long_cmd_test");
	const uint32_t combo[3] = { VK_CONTROL, VK_SHIFT, VK_F12 };
	mc::SetHudToggleCombo(combo, 3u);
	mc::g_cfg.autoDumpFrame = 123456u;
	mc::SaveConfig();
	const std::string ruIni = Read(ini);
	Check(ruIni.find("\r\nLanguage=0\r\n") != std::string::npos &&
	      ruIni.find("\r\nAutoDumpFrame=123456\r\n") != std::string::npos,
	      "Russian INI with long command + 3-key combo + AutoDumpFrame saves cleanly");

	FreeLibrary(mod);
	for (const auto &f : { dll, ini, old }) DeleteFileW(f.c_str());
	RemoveDirectoryW(dir.c_str());
	if (!failures) std::puts("PASS a failed save cannot wipe the INI");
	return failures ? 1 : 0;
}
