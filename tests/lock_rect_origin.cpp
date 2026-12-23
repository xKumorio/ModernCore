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
#include "gfx/d3d11_device9.h"
#include "gfx/d3d11_resources.h"

#include <cstdio>

using namespace mc::gfx;

static int failures;

static void Accept(D11Surface9 *s, const uint8_t *base, const RECT &r, ptrdiff_t offset, const char *what)
{
	D3DLOCKED_RECT lr{};
	const HRESULT hr = s->LockRect(&lr, &r, 0);
	if (FAILED(hr) || static_cast<const uint8_t *>(lr.pBits) - base != offset) {
		++failures;
		std::printf("FAIL %s: hr=0x%08lX\n", what, static_cast<unsigned long>(hr));
	}
	if (SUCCEEDED(hr)) s->UnlockRect();
}

static void Reject(D11Surface9 *s, const RECT &r, const char *what)
{
	int dummy = 0;
	D3DLOCKED_RECT lr{ 123, &dummy };
	const HRESULT hr = s->LockRect(&lr, &r, 0);
	if (hr != D3DERR_INVALIDCALL || lr.pBits) {
		++failures;
		std::printf("FAIL %s: hr=0x%08lX\n", what, static_cast<unsigned long>(hr));
	}
	if (SUCCEEDED(hr)) s->UnlockRect();
}

static void Run(D3DFORMAT format, ptrdiff_t inner)
{
	const D3DSURFACE_DESC desc{ format, D3DRTYPE_SURFACE, 0u, D3DPOOL_SYSTEMMEM, D3DMULTISAMPLE_NONE, 0u, 128u, 128u };
	auto *s = new D11Surface9(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0u, desc, false);
	D3DLOCKED_RECT full{};
	if (FAILED(s->LockRect(&full, nullptr, 0)) || !full.pBits) {
		++failures;
		std::puts("FAIL full lock");
		s->Release();
		return;
	}
	const auto *base = static_cast<const uint8_t *>(full.pBits);
	s->UnlockRect();

	Accept(s, base, { 0, 0, 128, 128 }, 0, "whole surface");
	Accept(s, base, { 60, 60, 68, 68 }, inner, "inner rect");
	Accept(s, base, { 60, 60, 136, 136 }, inner, "oversized rect");
	Accept(s, base, { 60, 60, 60, 60 }, inner, "empty rect");
	Reject(s, { -8, 60, 8, 68 }, "left < 0");
	Reject(s, { 60, -8, 68, 8 }, "top < 0");
	Reject(s, { 128, 0, 136, 8 }, "left at the edge");
	Reject(s, { 0, 128, 8, 136 }, "top at the edge");
	Reject(s, { 60, 100000, 68, 100008 }, "top far outside");
	// A refused lock must not leave the surface locked or change the next one.
	Accept(s, base, { 60, 60, 68, 68 }, inner, "inner rect after refusals");
	s->Release();
}

int main()
{
	Run(D3DFMT_A8R8G8B8, 60 * 128 * 4 + 60 * 4);
	Run(D3DFMT_DXT1, 15 * 32 * 8 + 15 * 8);
	std::printf("lock_rect_origin failures=%d\n", failures);
	return failures != 0;
}
