// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression tests for #312:
// 1. ProxyD3D11Device9::SnapshotRetainedRenderStates() classifies non-linear fog (D3DFOG_EXP / D3DFOG_EXP2)
//    with exact D3D9 table-over-vertex precedence and flushes retained batches when fog mode or density changes.
// 2. D3D11Executor keeps PsFfpCB fog enable/mode consistent across 2D XYZRHW <-> 3D XYZ FFP transitions
//    even when no render state or texture stage state changes between draws.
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
#include "gfx/d3d11_device9.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <wrl/client.h>

namespace {

using mc::gfx::CmdClear;
using mc::gfx::CmdDrawUP;
using mc::gfx::CmdOp;
using mc::gfx::CmdSetStageU32;
using mc::gfx::CmdSetTargets;
using mc::gfx::CmdSetTransform;
using mc::gfx::CmdSetU32;
using mc::gfx::CmdSetViewport;
using mc::gfx::D3D11Executor;
using mc::gfx::FrameCmdBuffer;
using mc::gfx::ProxyD3D11Device9;
using Microsoft::WRL::ComPtr;

struct DeviceCmdFixture {
	friend void BindCmd(DeviceCmdFixture, ProxyD3D11Device9 *, FrameCmdBuffer *);
};
template <auto Current>
struct DeviceCmdAccess {
	friend void BindCmd(DeviceCmdFixture, ProxyD3D11Device9 *dev, FrameCmdBuffer *buf) { dev->*Current = buf; }
};
template struct DeviceCmdAccess<&ProxyD3D11Device9::m_curCmd>;

int g_failures = 0;
uint32_t g_flushCount = 0;

void OnRetainedFlush() { ++g_flushCount; }

void Check(bool ok, const char *msg)
{
	if (!ok) {
		++g_failures;
		std::printf("FAIL: %s\n", msg);
	}
}

DWORD FloatBits(float f)
{
	DWORD bits = 0;
	memcpy(&bits, &f, 4);
	return bits;
}

bool NearRgb(uint32_t rgba, int er, int eg, int eb, int tol = 6)
{
	const int r = static_cast<int>(rgba & 0xFFu);
	const int g = static_cast<int>((rgba >> 8u) & 0xFFu);
	const int b = static_cast<int>((rgba >> 16u) & 0xFFu);
	return std::abs(r - er) <= tol && std::abs(g - eg) <= tol && std::abs(b - eb) <= tol;
}

void TestRetainedNonLinearFogSnapshot()
{
	FrameCmdBuffer cmd;
	cmd.Reset(1u);
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	BindCmd(DeviceCmdFixture{}, dev, &cmd);
	dev->SetRetainedCallbacks(&OnRetainedFlush, nullptr);

	// Default: fog off -> nonLinearFog false even if FOGTABLEMODE = EXP.
	dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
	dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_EXP);
	Check(!dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGENABLE=0 must not flag nonLinearFog");

	// FOGENABLE=1 + TABLE EXP / EXP2 -> nonLinearFog true.
	dev->SetRenderState(D3DRS_FOGENABLE, TRUE);
	Check(dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGTABLEMODE=EXP must flag nonLinearFog");
	dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_EXP2);
	Check(dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGTABLEMODE=EXP2 must flag nonLinearFog");

	// TABLE LINEAR overrides VERTEX EXP (D3D9 precedence) -> linear, nonLinearFog false.
	dev->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_EXP);
	dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_LINEAR);
	Check(!dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGTABLEMODE=LINEAR must override FOGVERTEXMODE=EXP");

	// TABLE NONE falls back to VERTEX EXP / EXP2 -> nonLinearFog true.
	dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_NONE);
	Check(dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGVERTEXMODE=EXP with TABLE=NONE must flag nonLinearFog");
	dev->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_EXP2);
	Check(dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGVERTEXMODE=EXP2 with TABLE=NONE must flag nonLinearFog");
	dev->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_LINEAR);
	Check(!dev->SnapshotRetainedRenderStates().nonLinearFog, "FOGVERTEXMODE=LINEAR must not flag nonLinearFog");

	// Fog mode and density changes must flush pending retained batches.
	g_flushCount = 0;
	dev->SetRenderState(D3DRS_FOGTABLEMODE, D3DFOG_EXP);
	Check(g_flushCount == 1u, "SetRenderState(D3DRS_FOGTABLEMODE) must flush retained");
	dev->SetRenderState(D3DRS_FOGVERTEXMODE, D3DFOG_NONE);
	Check(g_flushCount == 2u, "SetRenderState(D3DRS_FOGVERTEXMODE) must flush retained");
	dev->SetRenderState(D3DRS_FOGDENSITY, FloatBits(0.0012f));
	Check(g_flushCount == 3u, "SetRenderState(D3DRS_FOGDENSITY) must flush retained");

	dev->SetRetainedCallbacks(nullptr, nullptr);
	BindCmd(DeviceCmdFixture{}, dev, nullptr);
	dev->Release();
}

struct VertRhw {
	float x, y, z, rhw;
	D3DCOLOR diffuse;
};
struct Vert3d {
	float x, y, z;
	D3DCOLOR diffuse;
};

void TestExecutorRhw3dFogTransitions()
{
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
	                             nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
		Check(false, "WARP D3D11CreateDevice failed");
		return;
	}
	auto *exec = new D3D11Executor();
	Check(exec->Init(dev.Get(), ctx.Get()), "D3D11Executor::Init failed");

	constexpr UINT W = 32, H = 32;
	D3D11_TEXTURE2D_DESC td{ W, H, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 0 },
		D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
	ComPtr<ID3D11Texture2D> rt, stg;
	ComPtr<ID3D11RenderTargetView> rtv;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rt)), "Create RT");
	Check(SUCCEEDED(dev->CreateRenderTargetView(rt.Get(), nullptr, &rtv)), "Create RTV");
	td.Usage = D3D11_USAGE_STAGING;
	td.BindFlags = 0;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &stg)), "Create staging");

	auto readCenter = [&]() -> uint32_t {
		ctx->CopyResource(stg.Get(), rt.Get());
		D3D11_MAPPED_SUBRESOURCE ms{};
		if (FAILED(ctx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &ms))) return 0u;
		uint32_t px = 0u;
		memcpy(&px, static_cast<const uint8_t *>(ms.pData) + 16u * ms.RowPitch + 16u * 4u, 4u);
		ctx->Unmap(stg.Get(), 0);
		return px;
	};

	D3DMATRIX ident{};
	ident._11 = ident._22 = ident._33 = ident._44 = 1.0f;
	D3DMATRIX persp{};
	persp._11 = 1.0f; persp._22 = 1.0f; persp._33 = 1.0f; persp._34 = 1.0f; persp._43 = -1.0f;

	// Fullscreen 2D RHW quad and far 3D quad (z=160m) both with green diffuse (0, 220, 0).
	const D3DCOLOR kGreen = D3DCOLOR_ARGB(255, 0, 220, 0);
	const D3DCOLOR kFog   = D3DCOLOR_ARGB(255, 102, 153, 230);
	const VertRhw quad2d[4] = {
		{  0.0f,  0.0f, 0.5f, 1.0f, kGreen },
		{ 32.0f,  0.0f, 0.5f, 1.0f, kGreen },
		{  0.0f, 32.0f, 0.5f, 1.0f, kGreen },
		{ 32.0f, 32.0f, 0.5f, 1.0f, kGreen },
	};
	const Vert3d quad3d[4] = {
		{ -300.0f,  300.0f, 160.0f, kGreen },
		{  300.0f,  300.0f, 160.0f, kGreen },
		{ -300.0f, -300.0f, 160.0f, kGreen },
		{  300.0f, -300.0f, 160.0f, kGreen },
	};

	auto runSeq = [&](uint32_t frameSeq, bool draw2dFirst, bool draw3dSecond, bool draw2dThird, DWORD fogMode) -> uint32_t {
		FrameCmdBuffer buf;
		buf.Reset(frameSeq);
		buf.Emit(CmdOp::SetTargets, CmdSetTargets{ rtv.Get(), nullptr, nullptr, nullptr, W, H });
		buf.Emit(CmdOp::SetViewport, CmdSetViewport{ { 0, 0, W, H, 0.0f, 1.0f } });
		buf.Emit(CmdOp::Clear, CmdClear{ rtv.Get(), nullptr, D3DCLEAR_TARGET, 0xFF000000u, 1.0f, 0u, 0u, {} });
		buf.Emit(CmdOp::SetTransform, CmdSetTransform{ D3DTS_WORLD, ident });
		buf.Emit(CmdOp::SetTransform, CmdSetTransform{ D3DTS_VIEW, ident });
		buf.Emit(CmdOp::SetTransform, CmdSetTransform{ D3DTS_PROJECTION, persp });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_LIGHTING, FALSE });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_ZENABLE, FALSE });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_CULLMODE, D3DCULL_NONE });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_ALPHABLENDENABLE, FALSE });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_FOGENABLE, TRUE });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_FOGCOLOR, kFog });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_FOGTABLEMODE, fogMode });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_FOGSTART, FloatBits(50.0f) });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_FOGEND, FloatBits(150.0f) });
		buf.Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_FOGDENSITY, FloatBits(0.01f) });
		buf.Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLOROP, D3DTOP_DISABLE });

		if (draw2dFirst) {
			const uint32_t off = buf.AllocArena(quad2d, sizeof(quad2d));
			buf.Emit(CmdOp::SetFvf, CmdSetU32{ 0u, D3DFVF_XYZRHW | D3DFVF_DIFFUSE });
			buf.Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLESTRIP, 2u, off, sizeof(quad2d), sizeof(VertRhw) });
		}
		if (draw3dSecond) {
			const uint32_t off = buf.AllocArena(quad3d, sizeof(quad3d));
			buf.Emit(CmdOp::SetFvf, CmdSetU32{ 0u, D3DFVF_XYZ | D3DFVF_DIFFUSE });
			buf.Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLESTRIP, 2u, off, sizeof(quad3d), sizeof(Vert3d) });
		}
		if (draw2dThird) {
			const uint32_t off = buf.AllocArena(quad2d, sizeof(quad2d));
			buf.Emit(CmdOp::SetFvf, CmdSetU32{ 0u, D3DFVF_XYZRHW | D3DFVF_DIFFUSE });
			buf.Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLESTRIP, 2u, off, sizeof(quad2d), sizeof(VertRhw) });
		}
		exec->Execute(buf, false, nullptr, rtv.Get());
		return readCenter();
	};

	// 1. 2D RHW alone with FOGENABLE=1 -> unfogged green.
	const uint32_t px1 = runSeq(1u, true, false, false, D3DFOG_LINEAR);
	Check(NearRgb(px1, 0, 220, 0), "2D RHW draw with FOGENABLE=1 must stay unfogged");

	// 2. 2D RHW -> 3D linear fog at z=160m (no RS change between draws) -> 100% fog.
	const uint32_t px2 = runSeq(2u, true, true, false, D3DFOG_LINEAR);
	Check(NearRgb(px2, 102, 153, 230), "3D draw immediately after 2D RHW must apply linear fog");

	// 3. 2D RHW -> 3D -> 2D RHW (no RS change between draws) -> back to unfogged green.
	const uint32_t px3 = runSeq(3u, true, true, true, D3DFOG_LINEAR);
	Check(NearRgb(px3, 0, 220, 0), "2D RHW immediately after fogged 3D draw must stay unfogged");

	// 4. 2D RHW -> 3D exponential fog at z=160m, d=0.01 (exp(-1.6)=0.2019 -> RGB ~(81,167,184)).
	const uint32_t px4 = runSeq(4u, true, true, false, D3DFOG_EXP);
	Check(NearRgb(px4, 81, 167, 184), "3D draw immediately after 2D RHW must apply EXP fog");

	exec->Shutdown();
	delete exec;
}

} // namespace

int main()
{
	TestRetainedNonLinearFogSnapshot();
	TestExecutorRhw3dFogTransitions();
	std::printf("fog_state_transitions failures=%d\n", g_failures);
	return g_failures != 0;
}
