// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for issue #334:
// 1. 2D orthographic sprites (ID3DXSprite: non-identity ortho projection) with ZENABLE=1 & ALPHATEST (GREATER, 0)
//    on 4x MSAA must NOT activate PsFfpATMsaa (alpha-to-coverage blur/stippling) or build world mipmaps.
// 2. 3D perspective draws with the same render states MUST still activate MSAA alpha-test and world mipmaps.
// 3. EndScene / CreateStateBlock / StateBlock::Capture must preserve D3D9 Z state cleanly (never flushing RW lazy state).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")

#include "core/config.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_device9.h"
#include "gfx/d3d11_resources.h"

#include <cstdio>
#include <memory>
#include <vector>

namespace {
using namespace mc::gfx;

struct ExecFixture {
	friend ID3D11PixelShader *BoundPs(ExecFixture, D3D11Executor *);
	friend const FfpShaders &Shaders(ExecFixture, D3D11Executor *);
};
template<auto BoundPsPtr, auto ShadersPtr>
struct ExecAccess {
	friend ID3D11PixelShader *BoundPs(ExecFixture, D3D11Executor *e) { return e->*BoundPsPtr; }
	friend const FfpShaders &Shaders(ExecFixture, D3D11Executor *e) { return e->*ShadersPtr; }
};
template struct ExecAccess<&D3D11Executor::m_boundPs, &D3D11Executor::m_shaders>;

struct DevFixture {
	friend void SetCmd(DevFixture, ProxyD3D11Device9 *, FrameCmdBuffer *);
};
template<auto CurCmdPtr>
struct DevAccess {
	friend void SetCmd(DevFixture, ProxyD3D11Device9 *d, FrameCmdBuffer *b) { d->*CurCmdPtr = b; }
};
template struct DevAccess<&ProxyD3D11Device9::m_curCmd>;

int g_failures = 0;
void Check(bool ok, const char *what)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok) ++g_failures;
}

D3DMATRIX IdentityMat()
{
	D3DMATRIX m{};
	m._11 = m._22 = m._33 = m._44 = 1.0f;
	return m;
}

D3DMATRIX ScreenOrthoMat(float w, float h)
{
	// Matches ID3DXSprite::Begin() D3DXMatrixOrthoOffCenterLH(0, w, h, 0, 0, 1).
	D3DMATRIX m{};
	m._11 = 2.0f / w;
	m._22 = -2.0f / h;
	m._33 = 1.0f;
	m._41 = -1.0f;
	m._42 = 1.0f;
	m._44 = 1.0f;
	return m;
}

D3DMATRIX PerspectiveMat()
{
	D3DMATRIX m{};
	m._11 = 1.0f;
	m._22 = 1.3333f;
	m._33 = 1.001f;
	m._34 = 1.0f;
	m._43 = -0.1f;
	m._44 = 0.0f;
	return m;
}

struct Vert { float x, y, z; uint32_t col; float u, v; };

void TestEndSceneAndStateBlockPreserveZState()
{
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer();
	cmd->Reset(1u);
	SetCmd(DevFixture{}, dev, cmd);

	dev->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
	dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
	dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);

	Check(SUCCEEDED(dev->EndScene()), "EndScene succeeds");
	DWORD zen = 1u, zwr = 1u, zfn = 0u;
	dev->GetRenderState(D3DRS_ZENABLE, &zen);
	dev->GetRenderState(D3DRS_ZWRITEENABLE, &zwr);
	dev->GetRenderState(D3DRS_ZFUNC, &zfn);
	Check(zen == D3DZB_FALSE && zwr == FALSE && zfn == D3DCMP_ALWAYS,
	      "EndScene preserves D3D9 Z=(0,0,ALWAYS) state");

	IDirect3DStateBlock9 *sb = nullptr;
	Check(SUCCEEDED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) && sb != nullptr, "CreateStateBlock succeeds");
	if (sb) {
		Check(SUCCEEDED(sb->Capture()), "StateBlock::Capture succeeds");
		dev->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		Check(SUCCEEDED(sb->Apply()), "StateBlock::Apply restores captured state");
		dev->GetRenderState(D3DRS_ZENABLE, &zen);
		dev->GetRenderState(D3DRS_ZWRITEENABLE, &zwr);
		dev->GetRenderState(D3DRS_ZFUNC, &zfn);
		Check(zen == D3DZB_FALSE && zwr == FALSE && zfn == D3DCMP_ALWAYS,
		      "StateBlock captures and restores Z=(0,0,ALWAYS)");
		sb->Release();
	}

	cmd->ReleaseRetained();
	SetCmd(DevFixture{}, dev, nullptr);
	delete cmd;
	dev->Release();
}

void TestOrtho2DExcludesMsaaAtAndWorldMips()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	if (FAILED(hr) || !dev || !ctx)
		hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
	if (FAILED(hr) || !dev || !ctx) {
		std::puts("ortho_ui_and_rw_flush: SKIPPED GPU subtest (no D3D11 device)");
		return;
	}

	UINT q = 0;
	const UINT msaaCount = (SUCCEEDED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, 4u, &q)) && q > 0u) ? 4u : 1u;
	constexpr uint32_t kRt = 64u, kTex = 128u;
	D3D11_TEXTURE2D_DESC rd{};
	rd.Width = kRt; rd.Height = kRt; rd.MipLevels = 1u; rd.ArraySize = 1u;
	rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; rd.SampleDesc = { msaaCount, 0u };
	rd.Usage = D3D11_USAGE_DEFAULT; rd.BindFlags = D3D11_BIND_RENDER_TARGET;
	D3D11_TEXTURE2D_DESC dd = rd;
	dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	ID3D11Texture2D *rt = nullptr, *ds = nullptr, *src = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;
	ID3D11ShaderResourceView *srv = nullptr;
	dev->CreateTexture2D(&rd, nullptr, &rt);
	dev->CreateTexture2D(&dd, nullptr, &ds);
	dev->CreateRenderTargetView(rt, nullptr, &rtv);
	dev->CreateDepthStencilView(ds, nullptr, &dsv);

	std::vector<uint32_t> px(kTex * kTex, 0x80FFFFFFu);
	D3D11_SUBRESOURCE_DATA init{ px.data(), kTex * 4u, 0u };
	CD3D11_TEXTURE2D_DESC sd(DXGI_FORMAT_B8G8R8A8_UNORM, kTex, kTex, 1u, 1u);
	dev->CreateTexture2D(&sd, &init, &src);
	dev->CreateShaderResourceView(src, nullptr, &srv);

	const D3DVERTEXELEMENT9 el[] = {
		{ 0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0 },
		{ 0, 12, D3DDECLTYPE_D3DCOLOR, 0, D3DDECLUSAGE_COLOR, 0 },
		{ 0, 16, D3DDECLTYPE_FLOAT2, 0, D3DDECLUSAGE_TEXCOORD, 0 },
		D3DDECL_END()
	};
	auto *decl = new D11VertexDecl9(nullptr, el, 0);
	src->AddRef(); srv->AddRef();
	auto *tex = new D11Texture9(nullptr, src, srv, kTex, kTex, 1u, 0u, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, false);

	auto exec = std::make_unique<D3D11Executor>();
	auto cmd = std::make_unique<FrameCmdBuffer>();
	if (!exec->Init(dev, ctx)) {
		std::puts("ortho_ui_and_rw_flush: SKIPPED GPU subtest (executor init failed)");
		tex->Release(); decl->Release();
		srv->Release(); src->Release(); dsv->Release(); ds->Release(); rtv->Release(); rt->Release();
		ctx->Release(); dev->Release();
		return;
	}

	uint32_t seq = 0u;
	auto emitDraw = [&](const D3DMATRIX &proj) {
		cmd->Reset(++seq);
		auto rs = [&](D3DRENDERSTATETYPE s, uint32_t v) { cmd->Emit(CmdOp::SetRS, CmdSetU32{ static_cast<uint32_t>(s), v }); };
		cmd->Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, dsv, nullptr, nullptr, kRt, kRt });
		cmd->Emit(CmdOp::SetViewport, CmdSetViewport{ D3DVIEWPORT9{ 0, 0, kRt, kRt, 0.0f, 1.0f } });
		cmd->Emit(CmdOp::Clear, CmdClear{ rtv, dsv, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0, 1.0f, 0, 0, {} });
		rs(D3DRS_ALPHABLENDENABLE, TRUE);
		rs(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		rs(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		rs(D3DRS_ALPHATESTENABLE, TRUE);
		rs(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
		rs(D3DRS_ALPHAREF, 0u);
		rs(D3DRS_ZENABLE, TRUE);
		rs(D3DRS_ZWRITEENABLE, TRUE);
		rs(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		rs(D3DRS_CULLMODE, D3DCULL_NONE);
		rs(D3DRS_LIGHTING, FALSE);
		rs(D3DRS_FOGENABLE, FALSE);
		rs(D3DRS_COLORWRITEENABLE, 0xFu);
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLOROP, D3DTOP_MODULATE });
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLORARG1, D3DTA_TEXTURE });
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLORARG2, D3DTA_DIFFUSE });
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_ALPHAOP, D3DTOP_MODULATE });
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_ALPHAARG1, D3DTA_TEXTURE });
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE });
		cmd->Emit(CmdOp::SetTSS, CmdSetStageU32{ 1u, D3DTSS_COLOROP, D3DTOP_DISABLE });
		cmd->Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, D3DSAMP_MINFILTER, D3DTEXF_LINEAR });
		cmd->Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR });
		cmd->Emit(CmdOp::SetSampler, CmdSetStageU32{ 0u, D3DSAMP_MIPFILTER, D3DTEXF_NONE });
		const D3DMATRIX id = IdentityMat();
		cmd->Emit(CmdOp::SetTransform, CmdSetTransform{ D3DTS_WORLD, id });
		cmd->Emit(CmdOp::SetTransform, CmdSetTransform{ D3DTS_VIEW, id });
		cmd->Emit(CmdOp::SetTransform, CmdSetTransform{ D3DTS_PROJECTION, proj });
		cmd->Emit(CmdOp::SetVDecl, CmdSetVDecl{ decl });
		cmd->Emit(CmdOp::SetVS, CmdSetVS{ nullptr });
		cmd->Emit(CmdOp::SetPS, CmdSetPS{ nullptr });
		CmdSetTexture st{ 0u, srv, src, 0u };
		st.mipFlags = tex->MipFlags();
		st.mipRev = tex->ContentRevision();
		st.mipOwner = tex->WantsWorldMips() ? tex : nullptr;
		cmd->Emit(CmdOp::SetTexture, st);
		const Vert v[4] = {
			{ 0.0f, 0.0f, 0.5f, 0xFFFFFFFFu, 0.0f, 0.0f },
			{ 16.0f, 0.0f, 0.5f, 0xFFFFFFFFu, 1.0f, 0.0f },
			{ 0.0f, 16.0f, 0.5f, 0xFFFFFFFFu, 0.0f, 1.0f },
			{ 16.0f, 16.0f, 0.5f, 0xFFFFFFFFu, 1.0f, 1.0f }
		};
		cmd->Emit(CmdOp::DrawUP, CmdDrawUP{ D3DPT_TRIANGLESTRIP, 2u, cmd->AllocArena(v, sizeof(v)), sizeof(v), sizeof(Vert) });
		exec->Execute(*cmd, false, nullptr, rtv);
	};

	mc::g_cfg.worldMips = true;
	const auto &sh = Shaders(ExecFixture{}, exec.get());

	// 1) ID3DXSprite-style orthographic 2D draw: must NOT use PsFfpATMsaa / PsFfpTexModATMsaa or build world mips.
	emitDraw(ScreenOrthoMat(1920.0f, 1080.0f));
	Sleep(150);
	emitDraw(ScreenOrthoMat(1920.0f, 1080.0f));
	ID3D11PixelShader *orthoPs = BoundPs(ExecFixture{}, exec.get());
	Check(orthoPs != nullptr && orthoPs != sh.psFfpATMsaa && orthoPs != sh.psFfpTexModATMsaa,
	      "2D ortho sprite on 4x MSAA must NOT bind MSAA alpha-test PS");
	Check(tex->m_worldMips.srv == nullptr,
	      "2D ortho sprite must NOT build world mipmaps");

	// 2) True 3D perspective draw: MUST select MSAA alpha-test PS (on 4x MSAA non-virtual GPU) and build world mips.
	emitDraw(PerspectiveMat());
	Sleep(150);
	emitDraw(PerspectiveMat());
	ID3D11PixelShader *perspPs = BoundPs(ExecFixture{}, exec.get());
	if (msaaCount > 1u && !exec->IsVirtualGpu()) {
		Check(perspPs == sh.psFfpTexModATMsaa || perspPs == sh.psFfpATMsaa,
		      "3D perspective draw on 4x MSAA still selects MSAA alpha-test PS");
	}
	if (exec->CanBuildWorldMips()) {
		Check(tex->m_worldMips.srv != nullptr,
		      "3D perspective draw still builds world mipmaps");
	}

	tex->DropWorldMips(true);
	exec->Shutdown();
	tex->Release();
	decl->Release();
	srv->Release(); src->Release();
	dsv->Release(); ds->Release();
	rtv->Release(); rt->Release();
	ctx->Release(); dev->Release();
}
} // namespace

int main()
{
	TestEndSceneAndStateBlockPreserveZState();
	TestOrtho2DExcludesMsaaAtAndWorldMips();
	std::printf("ortho_ui_and_rw_flush: %s (%d failures)\n", g_failures ? "FAILED" : "PASSED", g_failures);
	return g_failures != 0;
}
