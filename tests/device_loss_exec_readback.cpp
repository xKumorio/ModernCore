// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for #393647 (Intel UHD post-TDR device-loss hang):
// 1. When D3D11 state/InputLayout creation observes DXGI_ERROR_DEVICE_REMOVED, D3D11Executor latches
//    DeviceLostHr() immediately, stops issuing further Create* calls, and aborts Execute() cleanly
//    instead of hammering the dead driver with thousands of draws.
// 2. D3D11Presenter::CheckExecutorDeviceLoss() and NoteReadbackFailure() transition the presenter
//    to IsDeviceRemoved() on DXGI device loss while ignoring non-TDR errors on healthy devices.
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

#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_presenter.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include <wrl/client.h>

namespace {

using mc::gfx::CmdDrawUP;
using mc::gfx::CmdOp;
using mc::gfx::CmdSetTargets;
using mc::gfx::CmdSetU32;
using mc::gfx::CmdSetViewport;
using mc::gfx::D3D11Executor;
using mc::gfx::D3D11Presenter;
using mc::gfx::FrameCmdBuffer;
using Microsoft::WRL::ComPtr;

int g_failures = 0;

void Check(bool ok, const char *msg)
{
	if (!ok) {
		++g_failures;
		std::printf("FAIL: %s\n", msg);
	}
}

struct ExecFixture {
	friend void SwapDev(ExecFixture, D3D11Executor &, ID3D11Device *);
	friend ID3D11InputLayout *CallGetIl(ExecFixture, D3D11Executor &, const D3DVERTEXELEMENT9 *, uint64_t,
	                                    const std::vector<uint8_t> &, uint64_t);
	friend ID3D11SamplerState *CallGetSmp(ExecFixture, D3D11Executor &, uint32_t);
};

template <auto DevMem, auto GetIlFn, auto GetSmpFn>
struct ExecAccess {
	friend void SwapDev(ExecFixture, D3D11Executor &ex, ID3D11Device *d) { ex.*DevMem = d; }
	friend ID3D11InputLayout *CallGetIl(ExecFixture, D3D11Executor &ex, const D3DVERTEXELEMENT9 *e, uint64_t h,
	                                    const std::vector<uint8_t> &dxbc, uint64_t vsh)
	{
		return (ex.*GetIlFn)(e, h, dxbc, vsh, nullptr);
	}
	friend ID3D11SamplerState *CallGetSmp(ExecFixture, D3D11Executor &ex, uint32_t s)
	{
		return (ex.*GetSmpFn)(s);
	}
};

template struct ExecAccess<&D3D11Executor::m_dev, &D3D11Executor::GetInputLayout, &D3D11Executor::GetSamplerState>;

struct PresFixture {
	friend void SetPresDev(PresFixture, D3D11Presenter &, ID3D11Device *);
	friend void SetPresExecLost(PresFixture, D3D11Presenter &, HRESULT);
	friend bool CallCheckExecLoss(PresFixture, D3D11Presenter &);
	friend void CallNoteRbFail(PresFixture, D3D11Presenter &, ID3D11Device *, HRESULT);
	friend void ClearPresLoss(PresFixture, D3D11Presenter &);
};

template <auto DevMem, auto ExecMem, auto CheckFn, auto RbFn, auto RemMem, auto LostMem>
struct PresAccess {
	friend void SetPresDev(PresFixture, D3D11Presenter &p, ID3D11Device *d) { p.*DevMem = d; }
	friend void SetPresExecLost(PresFixture, D3D11Presenter &p, HRESULT hr) { (p.*ExecMem).*LostMem = hr; }
	friend bool CallCheckExecLoss(PresFixture, D3D11Presenter &p) { return (p.*CheckFn)(); }
	friend void CallNoteRbFail(PresFixture, D3D11Presenter &p, ID3D11Device *d, HRESULT hr) { (p.*RbFn)(d, hr); }
	friend void ClearPresLoss(PresFixture, D3D11Presenter &p) { (p.*RemMem).store(false, std::memory_order_release); }
};

template struct PresAccess<&D3D11Presenter::m_dev, &D3D11Presenter::m_exec,
                           &D3D11Presenter::CheckExecutorDeviceLoss, &D3D11Presenter::NoteReadbackFailure,
                           &D3D11Presenter::m_deviceRemoved, &D3D11Executor::m_deviceLostHr>;

// Minimal delegating ID3D11Device that simulates DXGI_ERROR_DEVICE_REMOVED on Create* calls.
struct FaultDevice final : ID3D11Device {
	ID3D11Device *real = nullptr;
	HRESULT       failHr = DXGI_ERROR_DEVICE_REMOVED;
	HRESULT       removedReason = DXGI_ERROR_DEVICE_REMOVED;
	uint32_t      ilCalls = 0;
	uint32_t      smpCalls = 0;
	uint32_t      bsCalls = 0;

	explicit FaultDevice(ID3D11Device *r) : real(r) {}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override { return real ? real->QueryInterface(riid, ppv) : E_NOINTERFACE; }
	ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
	ULONG STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE CreateBuffer(const D3D11_BUFFER_DESC *d, const D3D11_SUBRESOURCE_DATA *i, ID3D11Buffer **o) override { return real ? real->CreateBuffer(d, i, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateTexture1D(const D3D11_TEXTURE1D_DESC *d, const D3D11_SUBRESOURCE_DATA *i, ID3D11Texture1D **o) override { return real ? real->CreateTexture1D(d, i, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateTexture2D(const D3D11_TEXTURE2D_DESC *d, const D3D11_SUBRESOURCE_DATA *i, ID3D11Texture2D **o) override { return real ? real->CreateTexture2D(d, i, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateTexture3D(const D3D11_TEXTURE3D_DESC *d, const D3D11_SUBRESOURCE_DATA *i, ID3D11Texture3D **o) override { return real ? real->CreateTexture3D(d, i, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateShaderResourceView(ID3D11Resource *r, const D3D11_SHADER_RESOURCE_VIEW_DESC *d, ID3D11ShaderResourceView **o) override { return real ? real->CreateShaderResourceView(r, d, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateUnorderedAccessView(ID3D11Resource *r, const D3D11_UNORDERED_ACCESS_VIEW_DESC *d, ID3D11UnorderedAccessView **o) override { return real ? real->CreateUnorderedAccessView(r, d, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateRenderTargetView(ID3D11Resource *r, const D3D11_RENDER_TARGET_VIEW_DESC *d, ID3D11RenderTargetView **o) override { return real ? real->CreateRenderTargetView(r, d, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateDepthStencilView(ID3D11Resource *r, const D3D11_DEPTH_STENCIL_VIEW_DESC *d, ID3D11DepthStencilView **o) override { return real ? real->CreateDepthStencilView(r, d, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CreateInputLayout(const D3D11_INPUT_ELEMENT_DESC *, UINT, const void *, SIZE_T, ID3D11InputLayout **o) override { ++ilCalls; if (o) *o = nullptr; return failHr; }
	HRESULT STDMETHODCALLTYPE CreateVertexShader(const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11VertexShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateGeometryShader(const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11GeometryShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateGeometryShaderWithStreamOutput(const void *, SIZE_T, const D3D11_SO_DECLARATION_ENTRY *, UINT, const UINT *, UINT, UINT, ID3D11ClassLinkage *, ID3D11GeometryShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreatePixelShader(const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11PixelShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateHullShader(const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11HullShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateDomainShader(const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11DomainShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateComputeShader(const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11ComputeShader **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateClassLinkage(ID3D11ClassLinkage **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateBlendState(const D3D11_BLEND_DESC *, ID3D11BlendState **o) override { ++bsCalls; if (o) *o = nullptr; return failHr; }
	HRESULT STDMETHODCALLTYPE CreateDepthStencilState(const D3D11_DEPTH_STENCIL_DESC *, ID3D11DepthStencilState **o) override { if (o) *o = nullptr; return failHr; }
	HRESULT STDMETHODCALLTYPE CreateRasterizerState(const D3D11_RASTERIZER_DESC *, ID3D11RasterizerState **o) override { if (o) *o = nullptr; return failHr; }
	HRESULT STDMETHODCALLTYPE CreateSamplerState(const D3D11_SAMPLER_DESC *, ID3D11SamplerState **o) override { ++smpCalls; if (o) *o = nullptr; return failHr; }
	HRESULT STDMETHODCALLTYPE CreateQuery(const D3D11_QUERY_DESC *, ID3D11Query **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreatePredicate(const D3D11_QUERY_DESC *, ID3D11Predicate **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateCounter(const D3D11_COUNTER_DESC *, ID3D11Counter **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CreateDeferredContext(UINT, ID3D11DeviceContext **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE OpenSharedResource(HANDLE, REFIID, void **) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CheckFormatSupport(DXGI_FORMAT f, UINT *o) override { return real ? real->CheckFormatSupport(f, o) : failHr; }
	HRESULT STDMETHODCALLTYPE CheckMultisampleQualityLevels(DXGI_FORMAT f, UINT s, UINT *o) override { return real ? real->CheckMultisampleQualityLevels(f, s, o) : failHr; }
	void STDMETHODCALLTYPE CheckCounterInfo(D3D11_COUNTER_INFO *) override {}
	HRESULT STDMETHODCALLTYPE CheckCounter(const D3D11_COUNTER_DESC *, D3D11_COUNTER_TYPE *, UINT *, LPSTR, UINT *, LPSTR, UINT *, LPSTR, UINT *) override { return failHr; }
	HRESULT STDMETHODCALLTYPE CheckFeatureSupport(D3D11_FEATURE f, void *d, UINT s) override { return real ? real->CheckFeatureSupport(f, d, s) : failHr; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_FAIL; }
	D3D_FEATURE_LEVEL STDMETHODCALLTYPE GetFeatureLevel() override { return real ? real->GetFeatureLevel() : D3D_FEATURE_LEVEL_11_0; }
	UINT STDMETHODCALLTYPE GetCreationFlags() override { return 0; }
	HRESULT STDMETHODCALLTYPE GetDeviceRemovedReason() override { return removedReason; }
	void STDMETHODCALLTYPE GetImmediateContext(ID3D11DeviceContext **o) override { if (real) real->GetImmediateContext(o); }
	HRESULT STDMETHODCALLTYPE SetExceptionMode(UINT) override { return S_OK; }
	UINT STDMETHODCALLTYPE GetExceptionMode() override { return 0; }
};

void TestExecutorStopsAfterDeviceRemoved()
{
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
	                             nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
		Check(false, "WARP D3D11CreateDevice failed");
		return;
	}
	auto *exec = new D3D11Executor();
	Check(exec->Init(dev.Get(), ctx.Get()), "Executor Init failed");

	D3D11_TEXTURE2D_DESC td{ 16, 16, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 },
		D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
	ComPtr<ID3D11Texture2D> rt;
	ComPtr<ID3D11RenderTargetView> rtv;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rt)), "Create RT");
	Check(SUCCEEDED(dev->CreateRenderTargetView(rt.Get(), nullptr, &rtv)), "Create RTV");

	FaultDevice fault(dev.Get());
	SwapDev(ExecFixture{}, *exec, &fault);

	// 1. Sampler creation failure must not cache nullptr and must latch DeviceLostHr immediately.
	fault.failHr = E_OUTOFMEMORY;
	fault.removedReason = S_OK;
	Check(CallGetSmp(ExecFixture{}, *exec, 0u) == nullptr && fault.smpCalls == 1u, "OOM sampler returns null");
	Check(SUCCEEDED(exec->DeviceLostHr()), "OOM sampler must not trigger device loss");
	Check(CallGetSmp(ExecFixture{}, *exec, 0u) == nullptr && fault.smpCalls == 2u, "Failed sampler must not poison cache with nullptr");

	// 2. Frame with 40 draws encountering DXGI_ERROR_DEVICE_REMOVED must abort on first draw,
	//    never hammering CreateInputLayout/CreateBlendState 40 times.
	fault.failHr = DXGI_ERROR_DEVICE_REMOVED;
	fault.removedReason = DXGI_ERROR_DEVICE_REMOVED;
	struct V2 { float x, y, z, rhw; D3DCOLOR c; };
	const V2 tri[3] = { { 0, 0, 0.5f, 1, 0xFFFFFFFFu }, { 16, 0, 0.5f, 1, 0xFFFFFFFFu }, { 0, 16, 0.5f, 1, 0xFFFFFFFFu } };
	FrameCmdBuffer buf;
	buf.Reset(1u);
	buf.Emit(CmdOp::SetTargets, CmdSetTargets{ rtv.Get(), nullptr, nullptr, nullptr, 16, 16 });
	buf.Emit(CmdOp::SetViewport, CmdSetViewport{ { 0, 0, 16, 16, 0.0f, 1.0f } });
	buf.Emit(CmdOp::SetFvf, CmdSetU32{ 0u, D3DFVF_XYZRHW | D3DFVF_DIFFUSE });
	const uint32_t off = buf.AllocArena(tri, sizeof(tri));
	for (int i = 0; i < 40; ++i)
		buf.Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLELIST, 1u, off, sizeof(tri), sizeof(V2) });

	exec->Execute(buf, false, nullptr, rtv.Get());
	Check(exec->DeviceLostHr() == DXGI_ERROR_DEVICE_REMOVED, "Execute must latch DXGI_ERROR_DEVICE_REMOVED");
	Check(fault.ilCalls <= 1u && fault.bsCalls <= 1u, "Execute must abort on first device-removed state creation");

	// 3. Subsequent Execute calls must short-circuit with zero additional Create* calls.
	const uint32_t prevIl = fault.ilCalls, prevBs = fault.bsCalls;
	exec->Execute(buf, false, nullptr, rtv.Get());
	Check(fault.ilCalls == prevIl && fault.bsCalls == prevBs, "Subsequent Execute after device loss must short-circuit");

	SwapDev(ExecFixture{}, *exec, dev.Get());
	exec->Shutdown();
	Check(SUCCEEDED(exec->DeviceLostHr()), "Shutdown must clear DeviceLostHr");
	delete exec;
}

void TestPresenterReportsExecAndReadbackLoss()
{
	auto *pres = new D3D11Presenter();
	FaultDevice fault(nullptr);

	// Healthy OOM readback failure must NOT mark device removed.
	fault.removedReason = S_OK;
	SetPresDev(PresFixture{}, *pres, &fault);
	CallNoteRbFail(PresFixture{}, *pres, &fault, E_OUTOFMEMORY);
	Check(!pres->IsDeviceRemoved(), "Non-TDR readback OOM must not trigger device loss");

	// Readback Map returning DXGI_ERROR_DEVICE_REMOVED must mark presenter device removed.
	fault.removedReason = DXGI_ERROR_DEVICE_HUNG;
	CallNoteRbFail(PresFixture{}, *pres, &fault, DXGI_ERROR_DEVICE_REMOVED);
	Check(pres->IsDeviceRemoved(), "DXGI_ERROR_DEVICE_REMOVED during readback must trigger HandleDeviceLoss");

	// Executor reporting DXGI_ERROR_DEVICE_REMOVED must trigger CheckExecutorDeviceLoss().
	ClearPresLoss(PresFixture{}, *pres);
	SetPresExecLost(PresFixture{}, *pres, S_OK);
	Check(!CallCheckExecLoss(PresFixture{}, *pres) && !pres->IsDeviceRemoved(), "Healthy executor must not trigger device loss");
	SetPresExecLost(PresFixture{}, *pres, DXGI_ERROR_DEVICE_REMOVED);
	Check(CallCheckExecLoss(PresFixture{}, *pres) && pres->IsDeviceRemoved(), "Lost executor must trigger HandleDeviceLoss");

	SetPresDev(PresFixture{}, *pres, nullptr);
	delete pres;
}

} // namespace

int main()
{
	TestExecutorStopsAfterDeviceRemoved();
	TestPresenterReportsExecAndReadbackLoss();
	std::printf("device_loss_exec_readback failures=%d\n", g_failures);
	return g_failures != 0;
}
