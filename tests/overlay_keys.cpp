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
#include "core/telemetry.h"
#include "ui/overlay_controller.h"
#include <cstdio>
#include <initializer_list>

int main()
{
	int failures = 0;
	auto check = [&](UINT msg, WPARAM key, LPARAM flags, bool expected) {
		const bool consumed = mc::ui::HandleOverlayWndProc(nullptr, msg, key, flags);
		if (consumed != expected) {
			std::printf("FAIL hotkey=%u key=%u msg=%u consumed=%d\n",
			            mc::g_cfg.hudToggleVk, static_cast<unsigned>(key), msg, consumed);
			++failures;
		}
	};
	mc::UiSetMenuOpen(false);
	constexpr LPARAM alt = 1 << 29;
	constexpr LPARAM repeat = 1 << 30;
	for (unsigned toggle : { 0u, static_cast<unsigned>(VK_F12) }) {
		mc::g_cfg.hudToggleVk = toggle;
		for (unsigned key : { VK_F9, int('W'), int('A'), int('S'), int('D') }) {
			check(WM_KEYDOWN, key, 0, false);
			check(WM_KEYUP, key, 0, false);
			check(WM_SYSKEYDOWN, key, alt, false);
			check(WM_SYSKEYUP, key, alt, false);
		}
	}
	for (unsigned toggle : { VK_F9, VK_F12 }) {
		mc::g_cfg.hudToggleVk = toggle;
		// Repeat messages exercise binding ownership without opening a real menu or taking the system cursor.
		check(WM_KEYDOWN, toggle, repeat, true);
		check(WM_KEYUP, toggle, 0, true);
		check(WM_SYSKEYDOWN, toggle, alt, false);
		check(WM_SYSKEYUP, toggle, alt, false);
	}
	// Multi-key combo: pressing only one key must not consume it when partner keys are not held.
	{
		const uint32_t combo[3] = { VK_CONTROL, VK_SHIFT, VK_F12 };
		mc::SetHudToggleCombo(combo, 3u);
		check(WM_KEYDOWN, VK_F12, repeat, false);
		check(WM_KEYUP, VK_F12, 0, false);
		check(WM_KEYDOWN, VK_CONTROL, repeat, false);
		check(WM_KEYUP, VK_CONTROL, 0, false);
	}
	// High-polling WM_MOUSEMOVE coalescing (#472): prevents PeekMessageA livelock on 1000-8000 Hz mice
	// without dropping clicks, button-state transitions, or F12 menu moves.
	{
		using mc::ui::ShouldCoalesceQueuedMouseMove;
		if (ShouldCoalesceQueuedMouseMove(true, true, 100500ull, 100000ull, 0u, 0u)) {
			std::printf("FAIL menu open must never coalesce WM_MOUSEMOVE\n");
			++failures;
		}
		if (ShouldCoalesceQueuedMouseMove(false, false, 100500ull, 0ull, 0u, 0u)) {
			std::printf("FAIL first WM_MOUSEMOVE must pass\n");
			++failures;
		}
		if (!ShouldCoalesceQueuedMouseMove(false, false, 101000ull, 100000ull, 0u, 0u)) {
			std::printf("FAIL 1000 Hz gameplay WM_MOUSEMOVE within 16ms must coalesce\n");
			++failures;
		}
		if (ShouldCoalesceQueuedMouseMove(false, false, 116000ull, 100000ull, 0u, 0u)) {
			std::printf("FAIL gameplay WM_MOUSEMOVE after 16ms must pass\n");
			++failures;
		}
		if (!ShouldCoalesceQueuedMouseMove(false, true, 101000ull, 100000ull, 0u, 0u)) {
			std::printf("FAIL 1000 Hz cursor-visible WM_MOUSEMOVE within 4ms must coalesce\n");
			++failures;
		}
		if (ShouldCoalesceQueuedMouseMove(false, true, 104000ull, 100000ull, 0u, 0u)) {
			std::printf("FAIL cursor-visible WM_MOUSEMOVE after 4ms must pass\n");
			++failures;
		}
		if (ShouldCoalesceQueuedMouseMove(false, true, 100500ull, 100000ull, MK_LBUTTON, 0u)) {
			std::printf("FAIL button-state change on WM_MOUSEMOVE must never coalesce\n");
			++failures;
		}
		// Closed menu WndProc fallback must pass WM_MOUSEMOVE through untouched.
		check(WM_MOUSEMOVE, 0, MAKELPARAM(100, 100), false);
	}
	// WinMain PeekMessageA pump livelock guard (#472): breaks unbounded mouse/null loops
	// while never delaying keys, clicks, posted/sent messages, or WM_QUIT.
	{
		using mc::ui::ShouldYieldWinMainPump;
		using mc::ui::UpdateWinMainPumpState;
		using mc::ui::WinMainPumpState;

		WinMainPumpState st{};
		if (ShouldYieldWinMainPump(st, 1000ull, false)) {
			std::printf("FAIL fresh pump must never yield before first PeekMessageA\n");
			++failures;
		}
		// Keys / clicks never trigger mouse-yield on their own.
		UpdateWinMainPumpState(st, true, WM_KEYDOWN, 1000ull);
		UpdateWinMainPumpState(st, true, WM_CHAR, 1100ull);
		if (ShouldYieldWinMainPump(st, 5000ull, false)) {
			std::printf("FAIL non-mouse messages must not trigger mouse yield\n");
			++failures;
		}
		// After 1 WM_MOUSEMOVE or coalesced WM_NULL, yield immediately when no high-prio queue bits exist.
		UpdateWinMainPumpState(st, true, WM_NULL, 1200ull);
		if (!ShouldYieldWinMainPump(st, 1300ull, false)) {
			std::printf("FAIL pump must yield after 1 WM_NULL when only QS_MOUSEMOVE remains\n");
			++failures;
		}
		// If high-priority input (key/click/posted) is pending, keep pumping within the 2 ms budget.
		if (ShouldYieldWinMainPump(st, 1300ull, true)) {
			std::printf("FAIL pump must drain high-priority messages after 1 WM_NULL\n");
			++failures;
		}
		// Posted WM_MOUSEMOVE storm: after >=2 mouse/null messages and >=2 ms, yield to advance frame.
		UpdateWinMainPumpState(st, true, WM_MOUSEMOVE, 2000ull);
		if (ShouldYieldWinMainPump(st, 2999ull, true)) {
			std::printf("FAIL posted mouse storm should not yield before 2ms budget\n");
			++failures;
		}
		if (!ShouldYieldWinMainPump(st, 3000ull, true)) {
			std::printf("FAIL posted mouse storm must yield at 2ms budget\n");
			++failures;
		}
		// WM_QUIT and FALSE reset pump state cleanly.
		UpdateWinMainPumpState(st, true, WM_QUIT, 3100ull);
		if (st.mouseOrNullCount != 0u || st.pumpStartUs != 0u) {
			std::printf("FAIL WM_QUIT must reset WinMain pump state\n");
			++failures;
		}
		UpdateWinMainPumpState(st, true, WM_NCMOUSEMOVE, 4000ull);
		if (!ShouldYieldWinMainPump(st, 4100ull, false)) {
			std::printf("FAIL WM_NCMOUSEMOVE must also count toward pump yield\n");
			++failures;
		}
		UpdateWinMainPumpState(st, false, 0u, 4200ull);
		if (st.mouseOrNullCount != 0u || st.pumpStartUs != 0u) {
			std::printf("FAIL PeekMessageA FALSE must reset WinMain pump state\n");
			++failures;
		}
	}
	std::printf("Overlay key ownership: %d failures\n", failures);
	return failures != 0;
}
