// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for TDR recovery of standalone CreateRenderTarget / CreateDepthStencilSurface surfaces,
// m_liveShadowSurfs dangling-pointer UAF on repeated TDR, and read-only DSV restoration in ResetDeviceViews.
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

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d9.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>

#include "gfx/d3d11_device9.h"
#include "gfx/d3d11_resources.h"

namespace {

int g_fails = 0;

void Check(bool cond, const char *msg)
{
	if (!cond) {
		++g_fails;
		std::fprintf(stderr, "[FAIL] %s\n", msg);
	}
}

template<auto member> struct PresAccess {
	friend mc::gfx::D3D11Presenter &GetPresenter(mc::gfx::ProxyD3D11Device9 &dev) { return dev.*member; }
};
mc::gfx::D3D11Presenter &GetPresenter(mc::gfx::ProxyD3D11Device9 &);
template struct PresAccess<&mc::gfx::ProxyD3D11Device9::m_presenter>;

template<auto member> struct PresDevAccess {
	friend ID3D11Device *&GetPresDev(mc::gfx::D3D11Presenter &p) { return p.*member; }
};
ID3D11Device *&GetPresDev(mc::gfx::D3D11Presenter &);
template struct PresDevAccess<&mc::gfx::D3D11Presenter::m_dev>;

template<auto member> struct LiveSurfsAccess {
	friend const std::unordered_set<mc::gfx::D11Surface9 *> &GetLiveSurfs(mc::gfx::ProxyD3D11Device9 &dev) { return dev.*member; }
};
const std::unordered_set<mc::gfx::D11Surface9 *> &GetLiveSurfs(mc::gfx::ProxyD3D11Device9 &);
template struct LiveSurfsAccess<&mc::gfx::ProxyD3D11Device9::m_liveSurfs>;

template<auto member> struct LiveShadowAccess {
	friend const std::unordered_set<mc::gfx::D11Surface9 *> &GetLiveShadows(mc::gfx::ProxyD3D11Device9 &dev) { return dev.*member; }
};
const std::unordered_set<mc::gfx::D11Surface9 *> &GetLiveShadows(mc::gfx::ProxyD3D11Device9 &);
template struct LiveShadowAccess<&mc::gfx::ProxyD3D11Device9::m_liveShadowSurfs>;

template<auto fn> struct ReleaseLiveAccess {
	friend void CallReleaseLive(mc::gfx::ProxyD3D11Device9 &dev) { (dev.*fn)(); }
};
void CallReleaseLive(mc::gfx::ProxyD3D11Device9 &);
template struct ReleaseLiveAccess<&mc::gfx::ProxyD3D11Device9::ReleaseLiveGpuResourcesForDeviceLoss>;

template<auto fn> struct RebuildLiveAccess {
	friend void CallRebuildLive(mc::gfx::ProxyD3D11Device9 &dev) { (dev.*fn)(); }
};
void CallRebuildLive(mc::gfx::ProxyD3D11Device9 &);
template struct RebuildLiveAccess<&mc::gfx::ProxyD3D11Device9::RebuildLiveResourcesAfterDeviceLoss>;

template<auto fn> struct CreateMainAccess {
	friend bool CallCreateMainTargets(mc::gfx::ProxyD3D11Device9 &dev, UINT w, UINT h) { return (dev.*fn)(w, h); }
};
bool CallCreateMainTargets(mc::gfx::ProxyD3D11Device9 &, UINT, UINT);
template struct CreateMainAccess<&mc::gfx::ProxyD3D11Device9::CreateMainTargets>;

template<auto fn> struct ResetLockedAccess {
	friend HRESULT CallResetLocked(mc::gfx::ProxyD3D11Device9 &dev, D3DPRESENT_PARAMETERS *pp) { return (dev.*fn)(pp); }
};
HRESULT CallResetLocked(mc::gfx::ProxyD3D11Device9 &, D3DPRESENT_PARAMETERS *);
template struct ResetLockedAccess<&mc::gfx::ProxyD3D11Device9::ResetLocked>;

template<auto member> struct DevRemovedAccess {
	friend std::atomic<bool> &GetDevRemoved(mc::gfx::D3D11Presenter &p) { return p.*member; }
};
std::atomic<bool> &GetDevRemoved(mc::gfx::D3D11Presenter &);
template struct DevRemovedAccess<&mc::gfx::D3D11Presenter::m_deviceRemoved>;

ID3D11Device *TexOwnerDevice(ID3D11Texture2D *tex)
{
	if (!tex) return nullptr;
	ID3D11Device *owner = nullptr;
	tex->GetDevice(&owner);
	if (owner) owner->Release();
	return owner;
}

} // namespace

int main()
{
	using Microsoft::WRL::ComPtr;
	using namespace mc::gfx;

	ComPtr<ID3D11Device> devA, devB;
	ComPtr<ID3D11DeviceContext> ctxA, ctxB;
	Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                                  D3D11_SDK_VERSION, &devA, nullptr, &ctxA)),
	      "Create WARP device A");
	Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                                  D3D11_SDK_VERSION, &devB, nullptr, &ctxB)),
	      "Create WARP device B");
	if (!devA || !devB || !ctxA || !ctxB) return 1;

	auto *proxy = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	GetPresDev(GetPresenter(*proxy)) = devA.Get();

	IDirect3DSurface9 *rtIf = nullptr, *dsIf = nullptr, *plainIf = nullptr;
	Check(SUCCEEDED(proxy->CreateRenderTarget(64u, 64u, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0u, FALSE, &rtIf, nullptr)) && rtIf,
	      "Create standalone RT on device A");
	Check(SUCCEEDED(proxy->CreateDepthStencilSurface(64u, 64u, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0u, FALSE, &dsIf, nullptr)) && dsIf,
	      "Create standalone DS on device A");
	Check(SUCCEEDED(proxy->CreateOffscreenPlainSurface(16u, 16u, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &plainIf, nullptr)) && plainIf,
	      "Create offscreen plain surface");

	auto *rt = static_cast<D11Surface9 *>(rtIf);
	auto *ds = static_cast<D11Surface9 *>(dsIf);
	auto *plain = static_cast<D11Surface9 *>(plainIf);
	Check(GetLiveSurfs(*proxy).size() == 2u, "Both standalone RT and DS are registered in m_liveSurfs");
	Check(TexOwnerDevice(rt->D3DTex()) == devA.Get(), "Standalone RT initially owned by device A");
	Check(TexOwnerDevice(ds->D3DTex()) == devA.Get(), "Standalone DS initially owned by device A");

	// Attach a GPU shadow texture to the plain surface so it registers in m_liveShadowSurfs.
	D3D11_TEXTURE2D_DESC shTd{ 16u, 16u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u },
	                           D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
	ComPtr<ID3D11Texture2D> shTex;
	ComPtr<ID3D11ShaderResourceView> shSrv;
	Check(SUCCEEDED(devA->CreateTexture2D(&shTd, nullptr, &shTex)) && shTex, "Create shadow tex on device A");
	Check(SUCCEEDED(devA->CreateShaderResourceView(shTex.Get(), nullptr, &shSrv)) && shSrv, "Create shadow SRV on device A");
	plain->AttachGpuShadowTex(shTex.Get(), shSrv.Get(), false, DXGI_FORMAT_B8G8R8A8_UNORM);
	Check(GetLiveShadows(*proxy).size() == 1u, "Shadow surface registered in m_liveShadowSurfs");

	// Phase 1: TDR cleanup must release ALL old-device refs from standalone RT/DS and shadow surfaces,
	// AND remove cleared shadow surfaces from m_liveShadowSurfs before they are later destroyed.
	CallReleaseLive(*proxy);
	Check(rt->D3DTex() == nullptr && rt->Rtv() == nullptr && rt->Srv() == nullptr,
	      "ReleaseLiveGpuResourcesForDeviceLoss clears standalone RT GPU views");
	Check(ds->D3DTex() == nullptr && ds->Dsv() == nullptr,
	      "ReleaseLiveGpuResourcesForDeviceLoss clears standalone DS GPU views");
	Check(plain->D3DTex() == nullptr && plain->Srv() == nullptr,
	      "ReleaseLiveGpuResourcesForDeviceLoss clears shadow surface GPU views");
	Check(GetLiveShadows(*proxy).empty(),
	      "ResetDeviceViews(nullptr) unregisters shadow surface from m_liveShadowSurfs");

	// Destroy the plain surface and run a second TDR cleanup pass: must not touch freed memory.
	plainIf->Release();
	plainIf = nullptr;
	plain = nullptr;
	CallReleaseLive(*proxy);
	Check(GetLiveShadows(*proxy).empty(), "Second TDR cleanup after shadow surface destruction stays clean");

	// Phase 2: Switch to replacement device B and rebuild live resources.
	GetPresDev(GetPresenter(*proxy)) = devB.Get();
	CallRebuildLive(*proxy);
	Check(rt->D3DTex() != nullptr && rt->Rtv() != nullptr && rt->Srv() != nullptr,
	      "Standalone RT rebuilt with fresh texture, RTV, and SRV on device B");
	Check(ds->D3DTex() != nullptr && ds->Dsv() != nullptr,
	      "Standalone DS rebuilt with fresh texture and DSV on device B");
	Check(TexOwnerDevice(rt->D3DTex()) == devB.Get(), "Rebuilt standalone RT belongs to device B (no cross-device poisoning)");
	Check(TexOwnerDevice(ds->D3DTex()) == devB.Get(), "Rebuilt standalone DS belongs to device B (no cross-device poisoning)");

	// Exercise the rebuilt standalone RT directly on device B's context (Clear + CopyResource + Map).
	const float magenta[4] = { 1.0f, 0.0f, 1.0f, 1.0f };
	ctxB->ClearRenderTargetView(rt->Rtv(), magenta);
	D3D11_TEXTURE2D_DESC stgTd{ 64u, 64u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u },
	                            D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u };
	ComPtr<ID3D11Texture2D> stg;
	Check(SUCCEEDED(devB->CreateTexture2D(&stgTd, nullptr, &stg)) && stg, "Create staging texture on device B");
	if (stg) {
		ctxB->CopyResource(stg.Get(), rt->D3DTex());
		D3D11_MAPPED_SUBRESOURCE map{};
		Check(SUCCEEDED(ctxB->Map(stg.Get(), 0u, D3D11_MAP_READ, 0u, &map)) && map.pData, "Map staging texture on device B");
		if (map.pData) {
			const uint32_t px = *static_cast<const uint32_t *>(map.pData);
			Check(px == 0xFFFF00FFu, "Rebuilt standalone RT renders and reads back exact pixel on device B");
			ctxB->Unmap(stg.Get(), 0u);
		}
	}

	// Phase 3: ResetDeviceViews with depth + SRV must restore m_roDsv (e.g. INTZ depth textures after TDR).
	D3D11_TEXTURE2D_DESC intzTd{ 32u, 32u, 1u, 1u, DXGI_FORMAT_R32G8X24_TYPELESS, { 1u, 0u },
	                             D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
	ComPtr<ID3D11Texture2D> intzTex;
	ComPtr<ID3D11DepthStencilView> intzDsv;
	ComPtr<ID3D11ShaderResourceView> intzSrv;
	D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
	dsvd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
	dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
	D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
	srvd.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
	srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srvd.Texture2D.MipLevels = 1u;
	Check(SUCCEEDED(devB->CreateTexture2D(&intzTd, nullptr, &intzTex)) &&
	      SUCCEEDED(devB->CreateDepthStencilView(intzTex.Get(), &dsvd, &intzDsv)) &&
	      SUCCEEDED(devB->CreateShaderResourceView(intzTex.Get(), &srvd, &intzSrv)),
	      "Create INTZ-like depth+SRV views on device B");
	ds->ResetDeviceViews(intzTex.Get(), nullptr, intzDsv.Get(), intzSrv.Get());
	Check(ds->RoDsv() != nullptr, "ResetDeviceViews restores read-only DSV when depth + SRV are bound");

	rtIf->Release();
	dsIf->Release();
	Check(GetLiveSurfs(*proxy).empty(), "Standalone RT and DS unregister cleanly from m_liveSurfs on Release");

	// Phase 4: Failed TDR recovery ResetLocked() must keep main RT/DS proxy surfaces bound (with null GPU views)
	// so GTA:SA's unchecked GetRenderTarget(0)->Release() / GetDepthStencilSurface()->Release() at 0x007F9B69 never crashes.
	Check(CallCreateMainTargets(*proxy, 64u, 64u), "CreateMainTargets on device B");
	GetDevRemoved(GetPresenter(*proxy)).store(true, std::memory_order_release);
	D3DPRESENT_PARAMETERS failPp{};
	failPp.BackBufferWidth = 64u; failPp.BackBufferHeight = 64u; failPp.Windowed = TRUE;
	failPp.EnableAutoDepthStencil = TRUE; failPp.AutoDepthStencilFormat = D3DFMT_D24S8;
	Check(CallResetLocked(*proxy, &failPp) == D3DERR_DEVICELOST, "Failed TDR ResetLocked returns D3DERR_DEVICELOST");
	IDirect3DSurface9 *postRt = nullptr, *postDs = nullptr;
	Check(SUCCEEDED(proxy->GetRenderTarget(0u, &postRt)) && postRt != nullptr,
	      "GetRenderTarget(0) stays non-null after failed TDR ResetLocked (0x007F9B69 guard)");
	Check(SUCCEEDED(proxy->GetDepthStencilSurface(&postDs)) && postDs != nullptr,
	      "GetDepthStencilSurface stays non-null after failed TDR ResetLocked (0x007F9B87 guard)");
	if (postRt) {
		Check(static_cast<D11Surface9 *>(postRt)->D3DTex() == nullptr, "Main RT GPU views cleared on failed TDR Reset");
		postRt->Release();
	}
	if (postDs) {
		Check(static_cast<D11Surface9 *>(postDs)->D3DTex() == nullptr, "Main DS GPU views cleared on failed TDR Reset");
		postDs->Release();
	}

	GetPresDev(GetPresenter(*proxy)) = nullptr;
	proxy->Release();

	std::printf("device_loss_surfaces: failures=%d\n", g_fails);
	return g_fails ? 1 : 0;
}
