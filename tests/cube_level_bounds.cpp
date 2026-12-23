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
	auto *cube = new D11CubeTexture9(dev, nullptr, nullptr, 8u, 2u, 0u, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, false, false);
	constexpr auto kFirst = D3DCUBEMAP_FACE_POSITIVE_X, kLast = D3DCUBEMAP_FACE_NEGATIVE_Z;

	IDirect3DSurface9 *surf = nullptr;
	Check(cube->GetCubeMapSurface(kFirst, 2u, &surf) == D3DERR_INVALIDCALL && !surf, "GetCubeMapSurface past the last level");
	if (surf) surf->Release();
	D3DLOCKED_RECT lr{};
	const HRESULT past = cube->LockRect(kFirst, 2u, &lr, nullptr, 0u);
	Check(past == D3DERR_INVALIDCALL && !lr.pBits, "LockRect past the last level");
	if (SUCCEEDED(past)) cube->UnlockRect(static_cast<D3DCUBEMAP_FACES>(1), 0u);
	Check(cube->UnlockRect(kFirst, 2u) == D3DERR_INVALIDCALL, "UnlockRect past the last level");
	surf = nullptr;
	Check(cube->GetCubeMapSurface(static_cast<D3DCUBEMAP_FACES>(6), 0u, &surf) == D3DERR_INVALIDCALL && !surf, "a seventh face");

	D3DSURFACE_DESC desc{};
	surf = nullptr;
	Check(SUCCEEDED(cube->GetCubeMapSurface(kLast, 1u, &surf)) && surf && SUCCEEDED(surf->GetDesc(&desc)) && desc.Width == 4u,
	      "the last valid level still works");
	if (surf) surf->Release();
	cube->Release();
	dev->Release();
	return failures != 0;
}
