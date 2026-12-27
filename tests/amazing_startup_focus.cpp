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
#include "gfx/d3d11_device9.h"
#include "core/sentinel.h"
#include <cstdio>

namespace {
int minimizes = 0;
int lowers = 0;
int styleQueries = 0;
[[maybe_unused]] LONG WINAPI UnavailableStyle(HWND, int)
{
	++styleQueries;
	SetLastError(ERROR_INVALID_WINDOW_HANDLE);
	return 0;
}
bool testVisible = true;
BOOL WINAPI CountShow(HWND, int cmd)
{
	if (cmd == SW_MINIMIZE) ++minimizes;
	return TRUE;
}
BOOL WINAPI CountSetPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT fl)
{
	if (after == HWND_BOTTOM) ++lowers;
	return ::SetWindowPos(h, after, x, y, cx, cy, fl);
}
BOOL WINAPI TestVisible(HWND) { return testVisible; }
BOOL WINAPI IgnoreClip(const RECT *) { return TRUE; }
}

#define ShowWindow CountShow
#define SetWindowPos CountSetPos
#define IsWindowVisible TestVisible
#define ClipCursor IgnoreClip
#define GetWindowLongA UnavailableStyle
#include "gfx/d3d9_bridge.cpp"
#undef GetWindowLongA
#undef ClipCursor
#undef IsWindowVisible
#undef SetWindowPos
#undef ShowWindow

namespace {
using Device = mc::gfx::ProxyD3D11Device9;
struct Fixture {
	friend void Configure(Fixture, Device &, bool, uint64_t);
};
template<auto Emulated, auto Frame>
struct Access {
	friend void Configure(Fixture, Device &dev, bool fs, uint64_t frame)
	{
		dev.*Emulated = fs;
		(dev.*Frame).store(frame);
	}
};
template struct Access<&Device::m_fullscreenEmulated, &Device::m_frameId>;
}

int main()
{
	using namespace mc::gfx;
	// A message-only HWND and a recorded ShowWindow call keep the test off the desktop.
	HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0,
	                            HWND_MESSAGE, nullptr, nullptr, nullptr);
	if (!hwnd) return 1;
	auto *dev = new Device(nullptr, hwnd, {}, 0, D3DDEVTYPE_HAL, 0);
	g_mainDevice.store(dev);
	g_hookedHwnd = hwnd;
	g_prevWndProc = DefWindowProcW;
	g_wndProcUnicode = true;
	auto &env = const_cast<mc::EnvInfo &>(mc::SentinelEnv());
	int errors = 0;
	auto run = [&](bool amazing, uint64_t frame, bool fullscreen, bool restore, bool shown, bool expMin, bool expLower) {
		env.hasAmazing = amazing;
		Configure(Fixture{}, *dev, fullscreen, frame);
		const auto seq = dev->OnWindowDeactivated();
		if (restore) dev->OnWindowActivated();
		testVisible = shown;
		minimizes = 0;
		lowers = 0;
		hkGameWndProc(hwnd, kMsgDeferMinimize, seq, 0);
		if (minimizes != int(expMin) || lowers != int(expLower) || dev->IsAppActive() != restore) {
			printf("FAIL: Amazing=%d frame=%llu fs=%d restored=%d testVisible=%d minimized=%d lowered=%d\n",
			       amazing, frame, fullscreen, restore, shown, minimizes, lowers);
			++errors;
		}
	};
	run(true, 1, true, false, true, false, false);
	run(true, 2, true, false, true, false, true);
	run(false, 1, true, false, true, true, false);
	run(true, 2, true, true, true, false, false);
	run(true, 2, true, false, false, false, false);
	run(true, 2, false, false, true, false, false);
	// #170 log 7: deactivation was posted before Present but dispatched after it.
	auto delayed = [&](bool amazing, uint64_t firstFrame, bool reactivate, bool expMin, bool expLower) {
		env.hasAmazing = amazing;
		testVisible = true;
		minimizes = 0;
		lowers = 0;
		Configure(Fixture{}, *dev, true, firstFrame);
		dev->OnWindowActivated();
		hkGameWndProc(hwnd, WM_ACTIVATEAPP, FALSE, 0);
		MSG pending{};
		if (!PeekMessageW(&pending, hwnd, kMsgDeferMinimize, kMsgDeferMinimize, PM_REMOVE)) {
			puts("FAIL: missing deferred fullscreen deactivation");
			++errors;
			return;
		}
		Configure(Fixture{}, *dev, true, firstFrame + 1);
		if (reactivate) dev->OnWindowActivated();
		hkGameWndProc(hwnd, pending.message, pending.wParam, pending.lParam);
		if (minimizes != int(expMin) || lowers != int(expLower) || dev->IsAppActive() != reactivate) {
			printf("FAIL: delayed Amazing=%d frame=%llu restored=%d minimized=%d lowered=%d\n",
			       amazing, firstFrame, reactivate, minimizes, lowers);
			++errors;
		}
	};
	delayed(true, 1, false, false, false);
	delayed(true, 2, false, false, true);
	delayed(false, 1, false, true, false);
	delayed(true, 1, true, false, false);
	// An unavailable legacy style query must not turn a captioned window into fullscreen.
	SetWindowLongW(hwnd, GWL_STYLE, WS_POPUP | WS_CAPTION);
	dev->OnWindowActivated();
	hkGameWndProc(hwnd, WM_ACTIVATEAPP, FALSE, 0);
	MSG pending{};
	if (PeekMessageW(&pending, hwnd, kMsgDeferMinimize, kMsgDeferMinimize, PM_REMOVE)) {
		puts("FAIL: captioned window scheduled for minimization");
		++errors;
	}
	printf("Legacy focus style queries=%d\n", styleQueries);
	if (styleQueries) ++errors;
	g_mainDevice.store(nullptr);
	g_hookedHwnd = nullptr;
	g_prevWndProc = nullptr;
	dev->Release();
	DestroyWindow(hwnd);
	if (!ShouldSuppressAmazingStartupDeactivation(true, true, false, false, 1u, false) ||
	    !ShouldSuppressAmazingStartupDeactivation(true, true, false, true, 5u, false) ||
	    !ShouldSuppressAmazingStartupDeactivation(true, true, false, false, 20u, true) ||
	    !ShouldSuppressAmazingStartupDeactivation(true, true, true, false, 20u, true) ||
	    !ShouldSuppressAmazingStartupDeactivation(true, true, true, false, 200u, false, true) ||
	    ShouldSuppressAmazingStartupDeactivation(true, true, false, false, 2u, false) ||
	    ShouldSuppressAmazingStartupDeactivation(true, true, false, false, 80u, true) ||
	    ShouldSuppressAmazingStartupDeactivation(false, true, false, false, 1u, true, true) ||
	    ShouldMinimizeOnFullscreenDeactivation(true) ||
	    !ShouldMinimizeOnFullscreenDeactivation(false)) {
		puts("FAIL: Amazing focus policy mismatch");
		++errors;
	}
	printf("Amazing startup focus: %d failures\n", errors);
	return errors != 0;
}
