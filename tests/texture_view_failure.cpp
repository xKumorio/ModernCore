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
using Device = ProxyD3D11Device9;
struct Fixture {
	friend void Attach(Fixture, Device &, ID3D11Device *);
};
template<auto Presenter, auto Device11>
struct Access {
	friend void Attach(Fixture, Device &dev, ID3D11Device *warp) { (dev.*Presenter).*Device11 = warp; }
};
template struct Access<&Device::m_presenter, &D3D11Presenter::m_dev>;

constexpr size_t kCreateSrv = 7; // ID3D11Device vtable slot
unsigned g_calls = 0;

HRESULT STDMETHODCALLTYPE OutOfMemorySrv(ID3D11Device *, ID3D11Resource *, const D3D11_SHADER_RESOURCE_VIEW_DESC *,
                                         ID3D11ShaderResourceView **out)
{
	++g_calls;
	if (out) *out = nullptr;
	return E_OUTOFMEMORY;
}

void *SwapSlot(void **slot, void *fn)
{
	DWORD prot = 0;
	if (!VirtualProtect(slot, sizeof(*slot), PAGE_EXECUTE_READWRITE, &prot)) return nullptr;
	void *old = *slot;
	*slot = fn;
	VirtualProtect(slot, sizeof(*slot), prot, &prot);
	return old;
}
}

int main()
{
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 2;
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	Attach(Fixture{}, *dev, warp);

	void **slot = *reinterpret_cast<void ***>(warp) + kCreateSrv;
	void *const original = SwapSlot(slot, reinterpret_cast<void *>(&OutOfMemorySrv));
	if (!original) return 2;

	IDirect3DTexture9 *tex = nullptr;
	const HRESULT failed = dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
	SwapSlot(slot, original);
	const bool ok = g_calls == 1 && failed == D3DERR_OUTOFVIDEOMEMORY && !tex;
	std::printf("%s texture without a shader view: hr=0x%08X tex=%d\n", ok ? "PASS" : "FAIL",
	            static_cast<unsigned>(failed), tex != nullptr);
	if (tex) tex->Release();

	tex = nullptr;
	const bool retry = SUCCEEDED(dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) && tex;
	std::printf("%s next allocation\n", retry ? "PASS" : "FAIL");
	if (tex) tex->Release();
	Attach(Fixture{}, *dev, nullptr);
	dev->Release();
	warp->Release();
	return ok && retry ? 0 : 1;
}
