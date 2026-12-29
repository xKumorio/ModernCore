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
#include "gfx/d3d11_device9.h"
#include "gfx/device_loss_policy.h"
#include <cstdio>

namespace {
int g_failures = 0;
void Check(bool ok, const char *msg)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", msg);
	if (!ok) ++g_failures;
}

HWND CreatePopupWindow()
{
	WNDCLASSA wc{};
	wc.lpfnWndProc   = DefWindowProcA;
	wc.hInstance     = GetModuleHandleA(nullptr);
	wc.lpszClassName = "McIntelUhdRestoreTestWnd";
	RegisterClassA(&wc);
	// Match SanitizeBorderlessWindowStyle: WS_POPUP | WS_MINIMIZEBOX (no WS_SYSMENU / WS_CAPTION).
	return CreateWindowA(wc.lpszClassName, "test", WS_POPUP | WS_MINIMIZEBOX | WS_CLIPSIBLINGS,
	                     0, 0, 160, 120, nullptr, nullptr, wc.hInstance, nullptr);
}
} // namespace

int main()
{
	using namespace mc::gfx;

	// 1. Intel UHD iGPU classification (#239): low-EU UHD SKUs must return false; Iris Xe / Arc must return true.
	Check(!IsModernIntelGen12Plus(0xA7A8u, L"Intel(R) UHD Graphics"), "Raptor Lake-U UHD 0xA7A8 classified as low-end iGPU");
	Check(!IsModernIntelGen12Plus(0xA7A8u, nullptr), "0xA7A8 excluded even without adapter description");
	Check(!IsModernIntelGen12Plus(0x46D1u, L"Intel(R) UHD Graphics"), "Alder Lake-N N100 0x46D1 classified as low-end iGPU");
	Check(!IsModernIntelGen12Plus(0x4680u, L"Intel(R) UHD Graphics 770"), "Alder Lake desktop UHD 770 classified as low-end iGPU");
	Check(!IsModernIntelGen12Plus(0xA780u, L"Intel(R) UHD Graphics 770"), "Raptor Lake desktop UHD 770 classified as low-end iGPU");
	Check(!IsModernIntelGen12Plus(0x9A78u, L"Intel(R) UHD Graphics"), "Tiger Lake UHD 0x9A78 classified as low-end iGPU");
	Check(!IsModernIntelGen12Plus(0xA7FFu, L"Intel(R) UHD Graphics"), "unknown DID with UHD description classified as low-end iGPU");
	Check(IsModernIntelGen12Plus(0xA7A0u, L"Intel(R) Iris(R) Xe Graphics"), "Raptor Lake Iris Xe 0xA7A0 stays modern");
	Check(IsModernIntelGen12Plus(0x46A6u, L"Intel(R) Iris(R) Xe Graphics"), "Alder Lake Iris Xe 0x46A6 stays modern");
	Check(IsModernIntelGen12Plus(0x9A49u, L"Intel(R) Iris(R) Xe Graphics"), "Tiger Lake Iris Xe 0x9A49 stays modern");
	Check(IsModernIntelGen12Plus(0x7D55u, L"Intel(R) Arc(TM) Graphics"), "Meteor Lake Arc iGPU stays modern");
	Check(IsModernIntelGen12Plus(0x56A0u, L"Intel(R) Arc(TM) A770 Graphics"), "Discrete Intel Arc A770 stays modern");

	// 2. Borderless non-FSE iconic window MUST restore on OnWindowRestored (#239).
	mc::g_cfg.exclusiveFullscreen = false;
	mc::g_cfg.borderless          = false;
	HWND hwnd = CreatePopupWindow();
	Check(hwnd != nullptr, "created borderless popup test window");
	if (hwnd) {
		D3DPRESENT_PARAMETERS pp{};
		pp.BackBufferWidth  = 160;
		pp.BackBufferHeight = 120;
		pp.BackBufferFormat = D3DFMT_X8R8G8B8;
		pp.BackBufferCount  = 1;
		pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
		pp.hDeviceWindow    = hwnd;
		pp.Windowed         = TRUE;
		auto *dev = new ProxyD3D11Device9(nullptr, hwnd, pp, 0, D3DDEVTYPE_HAL, 0);
		if (dev->Initialize(pp)) {
			ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
			Check(IsIconic(hwnd) != FALSE, "window minimized to iconic state");
			dev->OnWindowDeactivated();
			const uint32_t actSeq = dev->OnWindowActivated();
			dev->OnWindowRestored(actSeq);
			Check(IsIconic(hwnd) == FALSE, "OnWindowRestored unminimizes borderless non-FSE iconic window");
		} else {
			Check(false, "ProxyD3D11Device9::Initialize succeeded");
		}
		dev->Release();
		DestroyWindow(hwnd);
	}

	std::printf("intel_uhd_and_restore: %d failures\n", g_failures);
	return g_failures != 0;
}
