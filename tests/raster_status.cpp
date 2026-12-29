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
#include <cstdio>

namespace {
using namespace mc::gfx;
int failures;
void Check(bool ok, const char *msg)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", msg);
	if (!ok) ++failures;
}

// A display whose beam is moved by hand: 1080 visible lines and 45 of VBlank.
UINT g_beam;
bool g_openOk = true, g_readOk = true;
int  g_opens, g_closes;
const ScanlineApi kFake{
	[](HMONITOR, ScanlineOutput &out) { ++g_opens; out = { 7u, 1u }; return g_openOk; },
	[](const ScanlineOutput &o, D3DRASTER_STATUS &st) {
		if (!g_readOk || o.adapter != 7u || o.source != 1u) return false;
		st.InVBlank = g_beam >= 1080u;
		st.ScanLine = st.InVBlank ? 0u : g_beam;
		return true;
	},
	[](const ScanlineOutput &) { ++g_closes; },
};

bool Is(ScanlineReader &reader, HRESULT want, BOOL vblank, UINT line)
{
	D3DRASTER_STATUS st{ FALSE, 12345u };
	return reader.Read(nullptr, st) == want && st.InVBlank == vblank && st.ScanLine == line;
}
}

int main()
{
	{
		ScanlineReader a(kFake), b(kFake);
		bool same = true;
		g_beam = 500u;
		for (int i = 0; i < 5; ++i) same &= Is(a, D3D_OK, FALSE, 500u) && Is(b, D3D_OK, FALSE, 500u);
		Check(same, "polling neither moves the beam nor disturbs another device");
		g_beam = 1100u;
		same = true;
		for (int i = 0; i < 5; ++i) same &= Is(a, D3D_OK, TRUE, 0u) && Is(b, D3D_OK, TRUE, 0u);
		Check(same, "VBlank lasts until the beam leaves it");
		g_beam = 3u;
		Check(Is(a, D3D_OK, FALSE, 3u) && Is(b, D3D_OK, FALSE, 3u), "the next frame begins");
		Check(g_opens == 2, "the output is opened once per device");

		g_readOk = false;
		Check(Is(a, D3DERR_INVALIDCALL, TRUE, 0u), "a lost output is reported");
		const int opens = g_opens;
		for (int i = 0; i < 5; ++i) Is(a, D3DERR_INVALIDCALL, TRUE, 0u);
		Check(g_opens == opens, "and not opened on every poll");
		g_readOk = true;
		a.Reset();
		Check(Is(a, D3D_OK, FALSE, 3u), "a device reset tries again");
	}
	Check(g_opens == g_closes, "every output is closed");
	{
		g_openOk = false;
		ScanlineReader none(kFake);
		Check(Is(none, D3DERR_INVALIDCALL, TRUE, 0u), "an output without the query is refused");
	}
	{
		// Compile-time constant table: must never depend on TLS _Init_thread_epoch (#510924).
		constexpr ScanlineApi kSys = mc::gfx::detail::kSystemScanlineApi;
		Check(kSys.open != nullptr && kSys.read != nullptr && kSys.close != nullptr,
		      "system scanline API table is compile-time initialized with non-null entries");
		Check(&SystemScanlineApi() == &mc::gfx::detail::kSystemScanlineApi,
		      "SystemScanlineApi returns the static constexpr table directly");
		const ScanlineApi nullApi{ nullptr, nullptr, nullptr };
		ScanlineReader empty(nullApi);
		Check(Is(empty, D3DERR_INVALIDCALL, TRUE, 0u),
		      "a null callback table fails cleanly without calling address 0");
	}

	// The real device: the caps bit must say what GetRasterStatus does on this machine.
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	D3DCAPS9 caps{};
	D3DRASTER_STATUS st{ FALSE, 12345u };
	const HRESULT hr = dev->GetRasterStatus(0u, &st);
	const bool cap = SUCCEEDED(dev->GetDeviceCaps(&caps)) && (caps.Caps & D3DCAPS_READ_SCANLINE) != 0u;
	std::printf("system query: hr=0x%08lX caps=%d vblank=%d line=%u\n", static_cast<unsigned long>(hr), cap ? 1 : 0, st.InVBlank, st.ScanLine);
	Check(cap == SUCCEEDED(hr) && (hr == D3D_OK || (hr == D3DERR_INVALIDCALL && st.InVBlank && st.ScanLine == 0u)), "caps match the result");
	Check(dev->GetRasterStatus(1u, &st) == D3DERR_INVALIDCALL && dev->GetRasterStatus(0u, nullptr) == D3DERR_INVALIDCALL, "bad arguments");
	if (hr == D3D_OK) {
		// Both phases must come from time alone, within a generous half second.
		bool in = false, out = false;
		for (const ULONGLONG end = GetTickCount64() + 500u; GetTickCount64() < end && !(in && out);) {
			dev->GetRasterStatus(0u, &st);
			(st.InVBlank ? in : out) = true;
		}
		std::printf("phases seen: vblank=%d visible=%d\n", in ? 1 : 0, out ? 1 : 0);
	}
	dev->Release();
	return failures != 0;
}
