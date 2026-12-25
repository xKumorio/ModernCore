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
#include "core/debug_cpu_profiler.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"
#include "gfx/world2d_reproj.h"
#include <algorithm>
#include <new>
#include <cstdio>
#include <wrl/client.h>
#include "gfx/d3d11_device9.h"
using namespace mc::gfx;

// Inspect private CPU state using an explicit instantiation, without changing production headers.
template<class Tag, auto member> struct Access {
	Access() { Tag::value=member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag,member> Access<Tag,member>::inst{};
struct Cur { inline static FrameCmdBuffer *ProxyD3D11Device9::*value{}; };
struct MainColor { inline static D11Surface9 *ProxyD3D11Device9::*value{}; };
#pragma comment(lib, "winhttp.lib")
struct Presenter { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct Device { inline static ID3D11Device *D3D11Presenter::*value{}; };
struct Dirty { inline static bool ProxyD3D11Device9::*value{}; };
struct Off { inline static FrameCmdBuffer ProxyD3D11Device9::*value{}; };
struct Pending { inline static bool ProxyD3D11Device9::*value{}; };
template struct Access<Off, &ProxyD3D11Device9::m_offscreenCmd>;
template struct Access<Pending, &ProxyD3D11Device9::m_offscreenDirty>;
struct CheckDraw { inline static void (ProxyD3D11Device9::*value)(bool, bool){}; };
template struct Access<Cur, &ProxyD3D11Device9::m_curCmd>;
template struct Access<MainColor, &ProxyD3D11Device9::m_mainColor>;
template struct Access<Presenter, &ProxyD3D11Device9::m_presenter>;
template struct Access<Device, &D3D11Presenter::m_dev>;
template struct Access<Dirty, &ProxyD3D11Device9::m_mainColorDirtyThisFrame>;
template struct Access<CheckDraw, &ProxyD3D11Device9::CheckOffscreenDrawHazard>;

// Execute only the isolated work, just as the render thread does before servicing LockRect(READONLY).
static bool CheckPixels(ID3D11Device *warp, FrameCmdBuffer &cmd, ID3D11Texture2D *tex)
{
	using Microsoft::WRL::ComPtr;
	ComPtr<ID3D11DeviceContext> ctx;
	warp->GetImmediateContext(&ctx);
	auto *exec = new D3D11Executor;
	const bool ready = exec->Init(warp, ctx.Get());
	if (ready) exec->ExecuteIsolatedOffscreen(cmd, nullptr);
	exec->Shutdown();
	delete exec;
	if (!ready) return false;
	D3D11_TEXTURE2D_DESC td{};
	tex->GetDesc(&td);
	td.Usage = D3D11_USAGE_STAGING;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	td.BindFlags = td.MiscFlags = 0;
	ComPtr<ID3D11Texture2D> staging;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &staging))) return false;
	ctx->CopyResource(staging.Get(), tex);
	D3D11_MAPPED_SUBRESOURCE map{};
	if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return false;
	bool ok = true;
	for (UINT y = 0; y < td.Height; ++y) {
		const auto *row = reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(map.pData) + y * map.RowPitch);
		for (UINT x = 0; x < td.Width; ++x) ok &= row[x] == 0xFF345678;
	}
	ctx->Unmap(staging.Get(), 0);
	return ok;
}

static bool CheckPass(ID3D11Device *warp, UINT w, UINT h, bool isolated)
{
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, D3DCREATE_MULTITHREADED);
	auto *main = new FrameCmdBuffer;
	main->Reset(1);
	dev->*Cur::value = main;
	(dev->*Presenter::value).*Device::value = warp;
	IDirect3DSurface9 *mainRt = nullptr, *depth = nullptr, *rt = nullptr, *cpu = nullptr;
	if (FAILED(dev->CreateRenderTarget(1920, 1080, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &mainRt, nullptr)) ||
	    FAILED(dev->CreateDepthStencilSurface(1920, 1080, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &depth, nullptr)) ||
	    FAILED(dev->CreateRenderTarget(w, h, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) ||
	    FAILED(dev->CreateOffscreenPlainSurface(w, h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, nullptr))) return false;
	dev->*MainColor::value = static_cast<D11Surface9 *>(mainRt);

	const auto fid = dev->CurrentFrameId();
	dev->*Dirty::value = true;
	auto *ds = static_cast<D11Surface9 *>(depth);
	ds->m_mainCmdWriteFrame = fid;
	dev->SetDepthStencilSurface(depth);
	dev->SetRenderTarget(0, rt);
	(dev->*CheckDraw::value)(false, false);
	bool ok = ((dev->*Cur::value != main) == isolated);
	ok &= SUCCEEDED(dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF345678, 1, 0));
	ok &= (dev->SetRenderTarget(0, nullptr) == D3DERR_INVALIDCALL);
	ok &= SUCCEEDED(dev->SetRenderTarget(0, mainRt));
	ok &= SUCCEEDED(dev->GetRenderTargetData(rt, cpu));
	auto *read = static_cast<D11Surface9 *>(cpu);
	ok &= read->IsGpuWritten() && (read->m_offCmdWriteFrame == fid) == isolated &&
	      (read->m_mainCmdWriteFrame == fid) != isolated && (ds->m_offCmdWriteFrame != fid);
	ok &= (dev->*Pending::value == isolated);
	if (isolated && ok) ok &= CheckPixels(warp, dev->*Off::value, read->D3DTex());
	(dev->*Off::value).ReleaseRetained();
	dev->*Pending::value = false;
	std::printf("%ux%u isolated=%d mainWrite=%llu offWrite=%llu %s\n", w, h, isolated,
	            read->m_mainCmdWriteFrame, read->m_offCmdWriteFrame, ok ? "PASS" : "FAIL");

	dev->SetDepthStencilSurface(nullptr);
	dev->*MainColor::value = nullptr;
	main->ReleaseRetained();
	dev->*Cur::value = nullptr;
	delete main;
	cpu->Release();
	rt->Release();
	depth->Release();
	mainRt->Release();
	(dev->*Presenter::value).*Device::value = nullptr;
	dev->Release();
	return ok;
}

int main()
{
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
	                             &warp, nullptr, nullptr))) return 2;
	bool ok = CheckPass(warp, 496, 94, true);
	ok &= CheckPass(warp, 1920, 1080, false);
	warp->Release();
	return ok ? 0 : 1;
}
