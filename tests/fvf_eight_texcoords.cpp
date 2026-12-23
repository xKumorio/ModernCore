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
#include <cstring>

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;
struct Fixture {
	friend void Record(Fixture, Device *, FrameCmdBuffer *);
};
template<auto Current>
struct Access {
	friend void Record(Fixture, Device *device, FrameCmdBuffer *buffer) { device->*Current = buffer; }
};
template struct Access<&Device::m_curCmd>;

int failures;
void Check(bool ok, const char *msg)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", msg);
	if (!ok) ++failures;
}

struct Vertex {
	float x, y, z;
	DWORD color;
	float uv[8][2];
};
}

int main()
{
	ID3D11Device *warp = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &warp, nullptr, &ctx))) return 2;
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Record(Fixture{}, dev, cmd);
	constexpr DWORD kFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX8;
	static_assert(sizeof(Vertex) == 80u);
	IDirect3DVertexDeclaration9 *decl = nullptr;
	if (FAILED(dev->SetFVF(kFvf)) || FAILED(dev->GetVertexDeclaration(&decl)) || !decl) return 3;
	D3DVERTEXELEMENT9 elems[MAXD3DDECLLENGTH + 1]{};
	UINT count = 0;
	decl->GetDeclaration(elems, &count);
	decl->Release();
	int coords = 0;
	for (UINT i = 0; i < count && elems[i].Stream != 0xFF; ++i)
		if (elems[i].Usage == D3DDECLUSAGE_TEXCOORD && elems[i].Offset == 16u + elems[i].UsageIndex * 8u) ++coords;
	Check(coords == 8, "all eight texture coordinates are declared");

	D3D11_TEXTURE2D_DESC td{ 4u, 4u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u };
	ID3D11Texture2D *rt = nullptr, *readback = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &rt)) || FAILED(warp->CreateRenderTargetView(rt, nullptr, &rtv))) return 4;
	td.BindFlags = 0u; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &readback))) return 5;

	// The fixed-function path must still get a valid input layout with TEXCOORD7 present.
	Vertex tri[3]{};
	const float xy[3][2] = { { -1.0f, -1.0f }, { -1.0f, 3.0f }, { 3.0f, -1.0f } };
	for (int i = 0; i < 3; ++i) { tri[i].x = xy[i][0]; tri[i].y = xy[i][1]; tri[i].z = 0.5f; tri[i].color = 0xFF204060u; }
	dev->SetRenderState(D3DRS_LIGHTING, FALSE);
	dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
	dev->SetRenderState(D3DRS_ZENABLE, FALSE);
	dev->SetTextureStageState(0u, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
	dev->SetTextureStageState(0u, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
	dev->SetTextureStageState(0u, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
	dev->SetTextureStageState(0u, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
	cmd->Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, nullptr, nullptr, nullptr, 4, 4 });
	cmd->Emit(CmdOp::SetViewport, CmdSetViewport{ { 0, 0, 4, 4, 0, 1 } });
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1u, tri, sizeof(Vertex));
	auto *exec = new D3D11Executor;
	if (!exec->Init(warp, ctx)) return 6;
	exec->Execute(*cmd, false, nullptr, rtv);
	ctx->CopyResource(readback, rt);
	D3D11_MAPPED_SUBRESOURCE map{};
	if (FAILED(ctx->Map(readback, 0u, D3D11_MAP_READ, 0u, &map))) return 7;
	DWORD pixel = 0;
	memcpy(&pixel, static_cast<const uint8_t *>(map.pData) + map.RowPitch * 2u + 8u, sizeof(pixel));
	ctx->Unmap(readback, 0u);
	std::printf("pixel=0x%08lX\n", pixel);
	Check(pixel == 0xFF204060u, "a fixed-function draw with eight coordinates");
	exec->Shutdown();
	delete exec;
	cmd->ReleaseRetained();
	Record(Fixture{}, dev, nullptr);
	delete cmd;
	dev->Release();
	readback->Release();
	rtv->Release();
	rt->Release();
	ctx->Release();
	warp->Release();
	return failures != 0;
}
