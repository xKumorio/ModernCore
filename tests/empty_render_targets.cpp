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
}

int main()
{
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	D3DSURFACE_DESC sd{};
	sd.Format = D3DFMT_A8R8G8B8;
	sd.Width = sd.Height = 8u;
	D11Surface9 surf(nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, sd, false);
	for (DWORD i = 1u; i < 4u; ++i) {
		IDirect3DSurface9 *got = &surf;
		Check(dev->GetRenderTarget(i, &got) == D3DERR_NOTFOUND && !got, "an empty slot reports NOTFOUND and clears the pointer");
		Check(dev->SetRenderTarget(i, nullptr) == D3D_OK, "clearing an empty slot succeeds");
		Check(dev->SetRenderTarget(i, &surf) == D3DERR_INVALIDCALL, "a second target is still refused");
	}
	IDirect3DSurface9 *got = nullptr;
	Check(dev->SetRenderTarget(4u, nullptr) == D3DERR_INVALIDCALL, "SetRenderTarget past the last slot");
	Check(dev->GetRenderTarget(4u, &got) == D3DERR_INVALIDCALL, "GetRenderTarget past the last slot");
	dev->Release();
	return failures != 0;
}
