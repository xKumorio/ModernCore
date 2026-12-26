// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #16 (in-game brightness slider / SetGammaRamp broken in borderless,
// windowed, Arizona -window, Radmir clientside.dll, crashes.asi, and after Alt+Tab deactivation):
//   1. SwapchainGammaState identity/active/gen/upload transitions (real src/gfx/d3d11_gamma.h)
//   2. End-to-end WARP D3D11 R16G16B16A16_UNORM LUT upload + real VsBlit/PsBlitGamma pixel readback
//   3. Behavioral ProxyD3D11Device9::SetGammaRamp -> OnWindowDeactivated -> ResetInternal persistence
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
#include <d3d9.h>
#include <d3d11.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "core/config.h"
#include "gfx/d3d11_device9.h"
#include "gfx/d3d11_gamma.h"
#include "gfx/d3d11_shaders.h"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap; va_start(ap, fmt);
		fprintf(stderr, "[FAIL] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
		va_end(ap);
	}
}

D3DGAMMARAMP MakePowRamp(float rPow, float gPow, float bPow)
{
	D3DGAMMARAMP r{};
	auto eval = [](int i, float p) -> WORD {
		const float v = powf(static_cast<float>(i) / 255.0f, p);
		const float c = (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
		return static_cast<WORD>(c * 65535.0f + 0.5f);
	};
	for (int i = 0; i < 256; ++i) {
		r.red[i]   = eval(i, rPow);
		r.green[i] = eval(i, gPow);
		r.blue[i]  = eval(i, bPow);
	}
	return r;
}

void TestSwapchainGammaState()
{
	using namespace mc::gfx;
	SwapchainGammaState st{};
	Check(!st.IsActive(), "Fresh SwapchainGammaState must start inactive (DirectBB allowed)");

	const D3DGAMMARAMP ident = MakeIdentityGammaRamp();
	Check(IsIdentityGammaRamp(ident), "MakeIdentityGammaRamp must classify as identity");

	// Classic GTA:SA / crashes.asi default identity ramp uses (i << 8) [0..65280] and must keep DirectBb=true (#160).
	D3DGAMMARAMP hiByteIdent{};
	for (uint32_t i = 0u; i < 256u; ++i)
		hiByteIdent.red[i] = hiByteIdent.green[i] = hiByteIdent.blue[i] = static_cast<WORD>(i << 8u);
	Check(IsIdentityGammaRamp(hiByteIdent), "Classic D3D9 (i << 8) identity ramp must classify as identity");

	st.SetRamp(ident);
	Check(!st.IsActive(), "Identity ramp must keep IsActive()==false (zero-copy DirectBB)");
	D3DGAMMARAMP tmp{};
	Check(st.ConsumePendingUpload(tmp), "First SetRamp must publish gen=1");
	Check(!st.ConsumePendingUpload(tmp), "Second ConsumePendingUpload with no change must be no-op");

	const D3DGAMMARAMP bright = MakePowRamp(0.55f, 0.55f, 0.55f);
	Check(!IsIdentityGammaRamp(bright), "Bright ramp must classify as non-identity");
	st.SetRamp(bright);
	Check(st.IsActive(), "Bright ramp must activate PsBlitGamma");
	Check(st.MidRed8Relaxed() > 165u, "MidRed8Relaxed for bright ramp expected >165, got %u",
	      static_cast<unsigned>(st.MidRed8Relaxed()));
	Check(st.ConsumePendingUpload(tmp) && tmp.red[128] == bright.red[128],
	      "RenderThread must receive exact bright LUT on first ConsumePendingUpload");
	Check(!st.ConsumePendingUpload(tmp), "ConsumePendingUpload must not re-upload unchanged LUT");

	// Re-submitting identical ramp must not bump gen or trigger redundant GPU upload.
	const uint32_t genBefore = st.gen.load(std::memory_order_acquire);
	st.SetRamp(bright);
	Check(st.gen.load(std::memory_order_acquire) == genBefore, "Identical SetRamp must not bump gen");

	const D3DGAMMARAMP dark = MakePowRamp(1.8f, 1.8f, 1.8f);
	st.SetRamp(dark);
	Check(st.IsActive() && st.MidRed8Relaxed() < 90u, "Dark ramp expected active & mid<90, got %u",
	      static_cast<unsigned>(st.MidRed8Relaxed()));
	Check(st.ConsumePendingUpload(tmp) && tmp.red[128] == dark.red[128],
	      "RenderThread must receive exact dark LUT");

	st.SetRamp(ident);
	Check(!st.IsActive() && st.MidRed8Relaxed() == 128u, "Returning to identity must deactivate gamma blit");

	// Degenerate ramps (all-zero, near-black collapsed, flat constant, single-zeroed channel) must be
	// rejected so uninitialized g_SavedGamma/g_CurrentGamma on Alt+Tab never blanks the swapchain (#437).
	D3DGAMMARAMP allZero{};
	Check(IsDegenerateGammaRamp(allZero), "All-zero D3DGAMMARAMP must classify as degenerate");
	const uint32_t genIdent = st.gen.load(std::memory_order_acquire);
	Check(!st.SetRamp(allZero), "SwapchainGammaState::SetRamp must reject all-zero ramp");
	Check(!st.IsActive() && st.MidRed8Relaxed() == 128u && st.gen.load(std::memory_order_acquire) == genIdent,
	      "Rejected all-zero ramp must keep identity inactive without bumping gen");

	D3DGAMMARAMP flatMid{};
	for (uint32_t i = 0u; i < 256u; ++i)
		flatMid.red[i] = flatMid.green[i] = flatMid.blue[i] = 32768u;
	Check(IsDegenerateGammaRamp(flatMid), "Flat constant ramp must classify as degenerate");
	Check(!st.SetRamp(flatMid), "SwapchainGammaState::SetRamp must reject flat constant ramp");

	D3DGAMMARAMP deadBlue = ident;
	memset(deadBlue.blue, 0, sizeof(deadBlue.blue));
	Check(IsDegenerateGammaRamp(deadBlue), "Single-zeroed-channel ramp must classify as degenerate");
	Check(!st.SetRamp(deadBlue), "SwapchainGammaState::SetRamp must reject single-zeroed-channel ramp");

	// Verify a valid custom ramp survives a rejected degenerate SetRamp call untouched.
	Check(st.SetRamp(bright) && st.IsActive(), "Valid bright ramp must succeed");
	const uint32_t genBright = st.gen.load(std::memory_order_acquire);
	Check(!st.SetRamp(allZero), "Degenerate all-zero ramp must not overwrite active valid ramp");
	Check(st.IsActive() && st.MidRed8Relaxed() > 165u && st.gen.load(std::memory_order_acquire) == genBright,
	      "Active valid ramp must remain intact after rejected degenerate SetRamp");
	st.SetRamp(ident);
}

void TestWarpGpuLut16Blit()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                                     &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11CreateDevice failed (0x%08X)", static_cast<unsigned>(hr));
	if (!dev || !ctx) return;

	mc::gfx::FfpShaders sh{};
	Check(sh.Init(dev), "FfpShaders::Init failed on WARP");

	constexpr uint32_t W = 16u, H = 16u;
	D3D11_TEXTURE2D_DESC rtDesc{};
	rtDesc.Width = W; rtDesc.Height = H; rtDesc.MipLevels = 1; rtDesc.ArraySize = 1;
	rtDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; rtDesc.SampleDesc.Count = 1;
	rtDesc.Usage = D3D11_USAGE_DEFAULT; rtDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&rtDesc, nullptr, &rtTex);
	dev->CreateRenderTargetView(rtTex, nullptr, &rtv);

	D3D11_TEXTURE2D_DESC stgDesc = rtDesc;
	stgDesc.Usage = D3D11_USAGE_STAGING; stgDesc.BindFlags = 0; stgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *stgTex = nullptr;
	dev->CreateTexture2D(&stgDesc, nullptr, &stgTex);

	// Mid-gray BGRA8 source pixel (128,128,128,255)
	const uint32_t grayBgra = 0xFF808080u;
	D3D11_TEXTURE2D_DESC srcDesc{};
	srcDesc.Width = 1; srcDesc.Height = 1; srcDesc.MipLevels = 1; srcDesc.ArraySize = 1;
	srcDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM; srcDesc.SampleDesc.Count = 1;
	srcDesc.Usage = D3D11_USAGE_IMMUTABLE; srcDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA srcInit{ &grayBgra, 4u, 0u };
	ID3D11Texture2D *srcTex = nullptr;
	ID3D11ShaderResourceView *srcSrv = nullptr;
	dev->CreateTexture2D(&srcDesc, &srcInit, &srcTex);
	dev->CreateShaderResourceView(srcTex, nullptr, &srcSrv);

	// Exact m_blitSmp config (linear + clamp) used by D3D11Executor::BlitToBackbuffer
	D3D11_SAMPLER_DESC sd{};
	sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sd.MaxLOD = D3D11_FLOAT32_MAX;
	ID3D11SamplerState *smp = nullptr;
	dev->CreateSamplerState(&sd, &smp);

	// Exact UpdateGammaLut format: 256x1 DXGI_FORMAT_R16G16B16A16_UNORM
	ID3D11Texture2D *lutTex = nullptr;
	ID3D11ShaderResourceView *lutSrv = nullptr;
	D3D11_TEXTURE2D_DESC lutDesc{ 256u, 1u, 1u, 1u, DXGI_FORMAT_R16G16B16A16_UNORM, { 1u, 0u },
	                              D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
	uint16_t rgba16[256 * 4]{};
	mc::gfx::PackGammaLutRgba16(mc::gfx::MakeIdentityGammaRamp(), rgba16);
	D3D11_SUBRESOURCE_DATA lutInit{ rgba16, 256u * 8u, 0u };
	Check(SUCCEEDED(dev->CreateTexture2D(&lutDesc, &lutInit, &lutTex)) && lutTex,
	      "CreateTexture2D(R16G16B16A16_UNORM 256x1) failed");
	Check(SUCCEEDED(dev->CreateShaderResourceView(lutTex, nullptr, &lutSrv)) && lutSrv,
	      "CreateShaderResourceView for 16-bit gamma LUT failed");

	auto evalRamp = [&](const D3DGAMMARAMP &ramp, uint8_t &outR, uint8_t &outG, uint8_t &outB) {
		mc::gfx::PackGammaLutRgba16(ramp, rgba16);
		ctx->UpdateSubresource(lutTex, 0u, nullptr, rgba16, 256u * 8u, 0u);
		D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(W), static_cast<float>(H), 0.0f, 1.0f };
		ctx->RSSetViewports(1, &vp);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->IASetInputLayout(nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(sh.vsBlit, nullptr, 0);
		ctx->PSSetShader(sh.psBlitGamma, nullptr, 0);
		ID3D11ShaderResourceView *srvs[2] = { srcSrv, lutSrv };
		ID3D11SamplerState *smps[2] = { smp, smp };
		ctx->PSSetShaderResources(0, 2, srvs);
		ctx->PSSetSamplers(0, 2, smps);
		ctx->Draw(3, 0);

		ctx->CopyResource(stgTex, rtTex);
		D3D11_MAPPED_SUBRESOURCE m{};
		if (SUCCEEDED(ctx->Map(stgTex, 0, D3D11_MAP_READ, 0, &m))) {
			const auto *px = static_cast<const uint8_t *>(m.pData) + 8u * m.RowPitch + 8u * 4u;
			outB = px[0]; outG = px[1]; outR = px[2]; // BGRA8
			ctx->Unmap(stgTex, 0);
		}
	};

	uint8_t dr = 0, dg = 0, db = 0, ir = 0, ig = 0, ib = 0, br = 0, bg = 0, bb = 0;
	evalRamp(MakePowRamp(1.8f, 1.8f, 1.8f), dr, dg, db);
	evalRamp(mc::gfx::MakeIdentityGammaRamp(), ir, ig, ib);
	evalRamp(MakePowRamp(0.55f, 0.55f, 0.55f), br, bg, bb);
	Check(abs(static_cast<int>(ir) - 128) <= 1, "Identity 16-bit LUT must preserve 128 (got %u)", ir);
	Check(dr < 95u && br > 165u, "16-bit LUT PsBlitGamma failed monotonicity: dark=%u ident=%u bright=%u", dr, ir, br);

	// Verify per-channel R/G/B independence (R bright, G identity, B dark)
	uint8_t cr = 0, cg = 0, cb = 0;
	evalRamp(MakePowRamp(0.55f, 1.0f, 1.8f), cr, cg, cb);
	Check(cr > 165u && abs(static_cast<int>(cg) - 128) <= 1 && cb < 95u,
	      "Per-channel 16-bit LUT mismatch: got R=%u G=%u B=%u", cr, cg, cb);

	if (lutSrv) lutSrv->Release();
	if (lutTex) lutTex->Release();
	if (smp) smp->Release();
	if (srcSrv) srcSrv->Release();
	if (srcTex) srcTex->Release();
	if (stgTex) stgTex->Release();
	if (rtv) rtv->Release();
	if (rtTex) rtTex->Release();
	sh.Shutdown();
	ctx->Release();
	dev->Release();
}

struct StubSwapChain final : IDXGISwapChain {
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
	ULONG   STDMETHODCALLTYPE AddRef() override { return 2; }
	ULONG   STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetParent(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Present(UINT, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetBuffer(UINT, REFIID, void **) override { return DXGI_ERROR_INVALID_CALL; }
	HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL, IDXGIOutput *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL *fs, IDXGIOutput **out) override { if (fs) *fs = FALSE; if (out) *out = nullptr; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT, UINT, UINT, DXGI_FORMAT, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT *) override { return E_NOTIMPL; }
};

using Pres = mc::gfx::D3D11Presenter;
using Dev9 = mc::gfx::ProxyD3D11Device9;

struct PresTag {
	friend bool WirePresenter(PresTag, Pres &, ID3D11Device *, ID3D11DeviceContext *, HWND, IDXGISwapChain *, UINT, UINT);
	friend void DetachStubSwapChain(PresTag, Pres &);
	friend bool CapturePresenterRamp(PresTag, Pres &, D3DGAMMARAMP &);
};

template<auto Dev, auto Ctx, auto ExecMem, auto Hwnd, auto Tid, auto Swap, auto SwapW, auto SwapH,
         auto EvWake, auto EvSync, auto EvPaused, auto EvResume, auto Stop, auto QLock,
         auto SyncFn, auto SyncUser, auto SlotEvents, auto SlotFree, auto Thread, auto GammaState>
struct PresAccess {
	static DWORD WINAPI SyncThread(void *user)
	{
		auto &p = *static_cast<Pres *>(user);
		for (;;) {
			if (WaitForSingleObject(p.*EvWake, INFINITE) != WAIT_OBJECT_0) return 1;
			if ((p.*Stop).load(std::memory_order_acquire)) return 0;
			AcquireSRWLockExclusive(&(p.*QLock));
			const auto fn = p.*SyncFn;
			void *ctx = p.*SyncUser;
			p.*SyncFn = nullptr;
			p.*SyncUser = nullptr;
			ReleaseSRWLockExclusive(&(p.*QLock));
			if (fn) fn(ctx, p.*Dev, p.*Ctx);
			SetEvent(p.*EvSync);
		}
	}
	friend bool WirePresenter(PresTag, Pres &p, ID3D11Device *dev, ID3D11DeviceContext *ctx, HWND hwnd,
	                          IDXGISwapChain *sc, UINT w, UINT h)
	{
		dev->AddRef(); ctx->AddRef();
		p.*Dev = dev; p.*Ctx = ctx;
		p.*Hwnd = hwnd; p.*Tid = GetCurrentThreadId();
		p.*Swap = sc; p.*SwapW = w; p.*SwapH = h;
		if (!(p.*ExecMem).Init(dev, ctx) || !(p.*SlotEvents).Init()) return false;
		for (auto &s : p.*SlotFree) s.store(true);
		p.*EvWake   = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		p.*EvSync   = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		p.*EvPaused = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		p.*EvResume = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!(p.*EvWake) || !(p.*EvSync) || !(p.*EvPaused) || !(p.*EvResume)) return false;
		p.*Thread = CreateThread(nullptr, 0, SyncThread, &p, 0, nullptr);
		return (p.*Thread) != nullptr;
	}
	friend void DetachStubSwapChain(PresTag, Pres &p) { p.*Swap = nullptr; }
	friend bool CapturePresenterRamp(PresTag, Pres &p, D3DGAMMARAMP &out)
	{
		auto &gs = p.*GammaState;
		AcquireSRWLockShared(&gs.lock);
		const bool ok = gs.hasRamp;
		out = gs.ramp;
		ReleaseSRWLockShared(&gs.lock);
		return ok;
	}
};

template struct PresAccess<
	&Pres::m_dev, &Pres::m_ctx, &Pres::m_exec, &Pres::m_hwnd, &Pres::m_hwndThreadId,
	&Pres::m_swapChain, &Pres::m_swapW, &Pres::m_swapH,
	&Pres::m_evWake, &Pres::m_evSyncDone, &Pres::m_evMainPaused, &Pres::m_evMainResume,
	&Pres::m_stop, &Pres::m_queueLock, &Pres::m_syncFn, &Pres::m_syncUser,
	&Pres::m_slotEvents, &Pres::m_slotFree, &Pres::m_thread, &Pres::m_gammaState>;

struct DevTag {
	friend Pres &GetPres(DevTag, Dev9 &);
};
template<auto PresMem>
struct DevAccess {
	friend Pres &GetPres(DevTag, Dev9 &d) { return d.*PresMem; }
};
template struct DevAccess<&Dev9::m_presenter>;

void TestProxyDeviceGammaPersistence()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                                     D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11CreateDevice for ProxyD3D11Device9 gamma test failed");
	if (!dev || !ctx) return;

	mc::g_cfg.borderless = true;
	mc::g_cfg.exclusiveFullscreen = false;
	HWND hwnd = CreateWindowExA(0, "STATIC", "mc_gamma_test", WS_POPUP, 0, 0, 320, 240,
	                            nullptr, nullptr, nullptr, nullptr);
	Check(hwnd != nullptr, "Hidden HWND for ProxyD3D11Device9 gamma test failed");
	if (hwnd) {
		D3DPRESENT_PARAMETERS pp{};
		pp.BackBufferWidth = 320u;
		pp.BackBufferHeight = 240u;
		pp.BackBufferFormat = D3DFMT_X8R8G8B8;
		pp.BackBufferCount = 1u;
		pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
		pp.hDeviceWindow = hwnd;
		pp.Windowed = TRUE;
		pp.EnableAutoDepthStencil = TRUE;
		pp.AutoDepthStencilFormat = D3DFMT_D24S8;

		StubSwapChain chain{};
		auto *proxy = new Dev9(nullptr, hwnd, pp, 0u, D3DDEVTYPE_HAL, 0u);
		auto &pres = GetPres(DevTag{}, *proxy);
		Check(WirePresenter(PresTag{}, pres, dev, ctx, hwnd, &chain, 320u, 240u),
		      "WirePresenter for ProxyD3D11Device9 gamma test failed");

		const D3DGAMMARAMP custom = MakePowRamp(0.60f, 0.85f, 1.40f);
		proxy->SetGammaRamp(0u, 0u, &custom);

		D3DGAMMARAMP got{}, presRamp{};
		proxy->GetGammaRamp(0u, &got);
		Check(memcmp(&got, &custom, sizeof(custom)) == 0,
		      "SetGammaRamp in Windowed+Borderless mode must store custom ramp (Issue #16)");
		Check(pres.IsGammaActive() && CapturePresenterRamp(PresTag{}, pres, presRamp) &&
		      memcmp(&presRamp, &custom, sizeof(custom)) == 0,
		      "SetGammaRamp in Windowed+Borderless mode must activate presenter SwapchainGammaState");

		// Alt+Tab deactivation must NEVER reset swapchain-local gamma to identity.
		proxy->OnWindowDeactivated();
		Check(pres.IsGammaActive() && CapturePresenterRamp(PresTag{}, pres, presRamp) &&
		      memcmp(&presRamp, &custom, sizeof(custom)) == 0,
		      "OnWindowDeactivated must preserve SwapchainGammaState (Issue #16)");

		// Device ResetInternal in Windowed+Borderless mode must preserve custom ramp on both proxy and presenter.
		const HRESULT rhr = proxy->ResetInternal(&pp);
		Check(SUCCEEDED(rhr), "ProxyD3D11Device9::ResetInternal must succeed (hr=0x%08X)", static_cast<unsigned>(rhr));
		proxy->GetGammaRamp(0u, &got);
		Check(memcmp(&got, &custom, sizeof(custom)) == 0,
		      "ResetInternal must preserve ProxyD3D11Device9 m_gamma (Issue #16)");
		Check(pres.IsGammaActive() && CapturePresenterRamp(PresTag{}, pres, presRamp) &&
		      memcmp(&presRamp, &custom, sizeof(custom)) == 0,
		      "ResetInternal must preserve presenter SwapchainGammaState (Issue #16)");

		// Alt+Tab passing an all-zero ramp (uninitialized g_SavedGamma/g_CurrentGamma) must be rejected (#437).
		D3DGAMMARAMP allZero{};
		proxy->SetGammaRamp(0u, 0u, &allZero);
		proxy->GetGammaRamp(0u, &got);
		Check(memcmp(&got, &custom, sizeof(custom)) == 0,
		      "ProxyD3D11Device9::SetGammaRamp must reject all-zero ramp and keep m_gamma (#437)");
		Check(pres.IsGammaActive() && CapturePresenterRamp(PresTag{}, pres, presRamp) &&
		      memcmp(&presRamp, &custom, sizeof(custom)) == 0,
		      "ProxyD3D11Device9::SetGammaRamp must not clobber presenter gamma with all-zero ramp (#437)");

		DetachStubSwapChain(PresTag{}, pres);
		proxy->Release();
		DestroyWindow(hwnd);
	}
	ctx->Release();
	dev->Release();
}

} // namespace

int main()
{
	TestSwapchainGammaState();
	TestWarpGpuLut16Blit();
	TestProxyDeviceGammaPersistence();
	if (g_fails == 0) {
		printf("gamma_brightness: PASS (SwapchainGammaState + WARP R16G16B16A16 LUT PsBlitGamma + ProxyD3D11Device9 persistence)\n");
		return 0;
	}
	fprintf(stderr, "gamma_brightness: FAILED (%d assertion(s))\n", g_fails);
	return 1;
}
