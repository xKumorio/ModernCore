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
#include <cstdio>
#include <cstring>

using namespace mc::gfx;

template<class Tag, auto member> struct Access {
	Access() { Tag::value = member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag, member> Access<Tag, member>::inst{};
struct Presenter { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct Gpu { inline static ID3D11Device *D3D11Presenter::*value{}; };
struct Cur { inline static FrameCmdBuffer *ProxyD3D11Device9::*value{}; };
template struct Access<Presenter, &ProxyD3D11Device9::m_presenter>;
template struct Access<Gpu, &D3D11Presenter::m_dev>;
template struct Access<Cur, &ProxyD3D11Device9::m_curCmd>;

static int failures;
static void Check(bool ok, const char *what, D3DFORMAT fmt = D3DFMT_UNKNOWN)
{
	if (ok) return;
	++failures;
	std::printf("FAIL %s (format %u)\n", what, static_cast<unsigned>(fmt));
}

static uint32_t Pixel(IDirect3DSurface9 *s, int x, int y, uint32_t bytes)
{
	D3DLOCKED_RECT lr{};
	uint32_t v = 0;
	if (FAILED(s->LockRect(&lr, nullptr, D3DLOCK_READONLY))) return 0xdeadbeefu;
	memcpy(&v, static_cast<const uint8_t *>(lr.pBits) + y * lr.Pitch + x * bytes, bytes);
	s->UnlockRect();
	return v;
}

int main()
{
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto plain = [&](UINT w, D3DFORMAT fmt, D3DPOOL pool) {
		IDirect3DSurface9 *s = nullptr;
		Check(SUCCEEDED(dev->CreateOffscreenPlainSurface(w, 16, fmt, pool, &s, nullptr)), "create", fmt);
		return s;
	};

	const struct { D3DFORMAT fmt; uint32_t bytes, red, green; } formats[] = {
		{ D3DFMT_X8R8G8B8, 4, 0xffff0000u, 0xff00ff00u }, { D3DFMT_X8B8G8R8, 4, 0xff0000ffu, 0xff00ff00u },
		{ D3DFMT_R5G6B5, 2, 0xf800u, 0x07e0u }, { D3DFMT_R8G8B8, 3, 0xff0000u, 0x00ff00u },
	};
	for (const auto &f : formats) {
		auto *s = plain(16, f.fmt, D3DPOOL_DEFAULT);
		const RECT all{ 0, 0, 16, 16 }, box{ 4, 4, 8, 8 };
		Check(SUCCEEDED(dev->ColorFill(s, &all, D3DCOLOR_XRGB(255, 0, 0))), "ColorFill", f.fmt);
		Check(Pixel(s, 0, 0, f.bytes) == f.red && Pixel(s, 15, 15, f.bytes) == f.red, "ColorFill pixels", f.fmt);
		HDC dc = nullptr;
		Check(SUCCEEDED(s->GetDC(&dc)) && dc, "GetDC", f.fmt);
		Check(GetPixel(dc, 1, 1) == RGB(255, 0, 0), "GDI sees the existing pixels", f.fmt);
		HBRUSH green = CreateSolidBrush(RGB(0, 255, 0));
		FillRect(dc, &box, green);
		DeleteObject(green);
		Check(SUCCEEDED(s->ReleaseDC(dc)), "ReleaseDC", f.fmt);
		Check(Pixel(s, 5, 5, f.bytes) == f.green, "GDI drawing is kept", f.fmt);
		Check(Pixel(s, 8, 8, f.bytes) == f.red, "pixels around the drawing are kept", f.fmt);
		s->Release();
	}

	auto *sys = plain(16, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM);
	auto *a = plain(16, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT);
	auto *b = plain(32, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT);
	const RECT right{ 16, 0, 32, 16 };
	Check(dev->ColorFill(sys, nullptr, 0) == D3DERR_INVALIDCALL, "ColorFill of system memory is refused");
	dev->ColorFill(a, nullptr, D3DCOLOR_XRGB(1, 2, 3));
	dev->ColorFill(b, nullptr, D3DCOLOR_XRGB(9, 9, 9));
	Check(SUCCEEDED(dev->StretchRect(a, nullptr, b, &right, D3DTEXF_NONE)), "copy between plain surfaces");
	Check(Pixel(b, 16, 0, 4) == 0xff010203u && Pixel(b, 15, 0, 4) == 0xff090909u, "only the target rect changes");
	Check(dev->StretchRect(sys, nullptr, b, &right, D3DTEXF_NONE) == D3DERR_INVALIDCALL, "system memory source is refused");

	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 2;
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	dev->*Cur::value = cmd;
	(dev->*Presenter::value).*Gpu::value = warp;
	IDirect3DSurface9 *rt = nullptr;
	Check(SUCCEEDED(dev->CreateRenderTarget(64, 64, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)), "render target");
	Check(rt && SUCCEEDED(dev->StretchRect(a, nullptr, rt, nullptr, D3DTEXF_LINEAR)), "stretch a plain surface to a render target");
	const RECT invalid{ -1, 0, 15, 16 };
	Check(rt && dev->StretchRect(a, &invalid, rt, nullptr, D3DTEXF_LINEAR) == D3DERR_INVALIDCALL,
	      "reject an invalid source rectangle before recording a GPU stretch");
	std::printf("plain_surfaces failures=%d\n", failures);
	std::fflush(stdout);
	ExitProcess(failures != 0);
}
