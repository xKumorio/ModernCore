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
#define SampIsUiActive TestChatOpen
#define IsGtaInputLocked TestInputLocked
#include "ui/overlay_controller.cpp"
#undef IsGtaInputLocked
#undef SampIsUiActive
#include <cstdio>

static bool chatOpen;
static bool inputLocked;
static bool extCursorOn;
namespace mc {
bool TestChatOpen() { return chatOpen; }
bool TestInputLocked() { return inputLocked; }
}
static bool TestExtCursor() { return extCursorOn; }

static int failures;
static void Check(bool ok, const char *what)
{
	if (ok) return;
	++failures;
	std::printf("FAIL %s\n", what);
}

int main()
{
	using namespace mc;
	using namespace mc::ui;
	InitOverlayController();
	SetOverlayCursorContext(nullptr, &TestExtCursor);
	auto press = [](uint32_t vk) { g_lastToggleMs = 0; return HandleMenuKeyMsg(WM_KEYDOWN, vk, 1); };
	auto release = [](uint32_t vk) { return HandleMenuKeyMsg(WM_KEYUP, vk, static_cast<LPARAM>(0xC0000001u)); };
	auto bind = [](uint32_t vk) { SetHudToggleCombo(&vk, 1); };

	bind('M');
	chatOpen = true;
	Check(!press('M') && !UiIsMenuOpen(), "typing the letter must not open the menu");
	Check(!release('M'), "the key-up belongs to the chat too");

	chatOpen = false;
	Check(press('M') && UiIsMenuOpen(), "the letter opens the menu without chat");
	Check(release('M'), "the key-up of a swallowed key-down is swallowed");
	Check(!release('M'), "a key-up without our key-down reaches the game");
	chatOpen = true;
	Check(press('M') && !UiIsMenuOpen(), "the letter closes an open menu");
	release('M');

	// #327: DEL / navigation keys must not open the menu while chat, Arizona _chat/CEF cursor, or input lock is active.
	bind(VK_DELETE);
	chatOpen = true;
	Check(!press(VK_DELETE) && !UiIsMenuOpen(), "DEL must not open menu while SA-MP chat is open");
	release(VK_DELETE);
	chatOpen = false;
	extCursorOn = true;
	Check(!press(VK_DELETE) && !UiIsMenuOpen(), "DEL must not open menu while external/CEF cursor is visible");
	release(VK_DELETE);
	extCursorOn = false;
	inputLocked = true;
	Check(!press(VK_DELETE) && !UiIsMenuOpen(), "DEL must not open menu while GTA input is locked");
	release(VK_DELETE);
	inputLocked = false;
	Check(press(VK_DELETE) && UiIsMenuOpen(), "DEL opens menu when no chat/cursor/lock is active");
	release(VK_DELETE);
	chatOpen = true;
	Check(press(VK_DELETE) && !UiIsMenuOpen(), "DEL still closes an already-open menu");
	release(VK_DELETE);

	bind(VK_F12);
	Check(press(VK_F12) && UiIsMenuOpen(), "F12 opens the menu over the chat");
	release(VK_F12);
	std::printf("menu_key_in_chat failures=%d\n", failures);
	std::fflush(stdout);
	ExitProcess(failures != 0);
}
