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
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <utility>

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
	if (!ok) {
		printf("FAIL %s\n", msg);
		++failures;
	}
}

void CheckStage(Device *dev, DWORD stage, IDirect3DBaseTexture9 *expected, DWORD address)
{
	IDirect3DBaseTexture9 *bound = nullptr;
	DWORD value = 0;
	Check(SUCCEEDED(dev->GetTexture(stage, &bound)) && bound == expected, "texture stage");
	if (bound) bound->Release();
	Check(SUCCEEDED(dev->GetSamplerState(stage, D3DSAMP_ADDRESSU, &value)) && value == address, "sampler stage");
}
}

int main()
{
	using namespace mc::gfx;
	ID3D11Device *warp = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                            D3D11_SDK_VERSION, &warp, nullptr, &ctx))) return 2;
	const char src[] = R"(
		sampler2D tex : register(s0);
		sampler2D last : register(s3);
		float4 main(float4 pos : POSITION0, float2 uv : TEXCOORD0, out float4 color : COLOR0) : POSITION0 {
			color = float4(tex2Dlod(last, float4(uv,0,0)).y, tex2Dlod(tex, float4(uv,0,0)).x, 0, 1);
			return pos;
		}
	)";
	ID3DBlob *bc = nullptr;
	if (FAILED(D3DCompile(src, sizeof(src) - 1, nullptr, nullptr, nullptr, "main", "vs_3_0",
	                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bc, nullptr))) return 3;
	const auto *code = static_cast<const DWORD *>(bc->GetBufferPointer());
	const size_t len = bc->GetBufferSize();
	TranspiledShader ts{};
	if (!TranspileD3D9Shader(warp, code, len / sizeof(DWORD), ts) || !ts.vs) return 4;
	uint64_t old = 14695981039346656037ull;
	for (size_t i = 0; i < len; ++i)
		old = (old ^ static_cast<const uint8_t *>(bc->GetBufferPointer())[i]) * 1099511628211ull;
	Check(ts.hash != old, "stale vertex translation can be reused");
	Check(ts.samplerMask == 9u, "TEXLDL sampler mask");
	ID3D11ShaderReflection *ref = nullptr;
	if (FAILED(D3DReflect(ts.dxbc.data(), ts.dxbc.size(), IID_ID3D11ShaderReflection,
	                      reinterpret_cast<void **>(&ref)))) return 5;
	D3D11_SHADER_INPUT_BIND_DESC bd{};
	Check(SUCCEEDED(ref->GetResourceBindingDescByName("g_tex0", &bd)) && bd.BindPoint == 16, "VS t16");
	Check(SUCCEEDED(ref->GetResourceBindingDescByName("g_tex3", &bd)) && bd.BindPoint == 19, "VS t19");
	Check(SUCCEEDED(ref->GetResourceBindingDescByName("g_smp3", &bd)) && bd.BindPoint == 3, "VS s3");
	ref->Release();

	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Record(Fixture{}, dev, cmd);
	D3D11_TEXTURE2D_DESC td{ 4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1,0}, D3D11_USAGE_DEFAULT,
	                         D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	ID3D11Texture2D *tex = nullptr;
	ID3D11ShaderResourceView *srv = nullptr;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &tex)) || FAILED(warp->CreateShaderResourceView(tex, nullptr, &srv))) return 6;
	uint32_t pixels[16];
	for (auto &px : pixels) px = 0xff007430;
	ctx->UpdateSubresource(tex, 0, nullptr, pixels, 16, 0);
	auto *t = new D11Texture9(dev, tex, srv, 4, 4, 1, 0, D3DFMT_A8B8G8R8, D3DPOOL_DEFAULT, false);
	auto *vs = new D11VertexShader9(dev, code, len / sizeof(DWORD), std::move(ts));
	bc->Release();
	dev->SetTexture(D3DVERTEXTEXTURESAMPLER0, t);
	dev->SetSamplerState(D3DVERTEXTEXTURESAMPLER0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
	CheckStage(dev, D3DVERTEXTEXTURESAMPLER0, t, D3DTADDRESS_CLAMP);
	CheckStage(dev, 0, nullptr, D3DTADDRESS_WRAP);
	IDirect3DStateBlock9 *sb = nullptr;
	if (FAILED(dev->BeginStateBlock())) return 7;
	dev->SetTexture(D3DVERTEXTEXTURESAMPLER3, t);
	dev->SetSamplerState(D3DVERTEXTEXTURESAMPLER3, D3DSAMP_ADDRESSU, D3DTADDRESS_MIRROR);
	if (FAILED(dev->EndStateBlock(&sb)) || !sb) return 8;
	CheckStage(dev, D3DVERTEXTEXTURESAMPLER3, nullptr, D3DTADDRESS_WRAP);
	sb->Apply();
	CheckStage(dev, D3DVERTEXTEXTURESAMPLER3, t, D3DTADDRESS_MIRROR);
	sb->Release();
	if (FAILED(dev->CreateStateBlock(D3DSBT_ALL, &sb)) || !sb) return 11;
	dev->SetTexture(D3DVERTEXTEXTURESAMPLER0, nullptr);
	dev->SetSamplerState(D3DVERTEXTEXTURESAMPLER3, D3DSAMP_ADDRESSU, D3DTADDRESS_WRAP);
	sb->Apply();
	sb->Release();
	CheckStage(dev, D3DVERTEXTEXTURESAMPLER3, t, D3DTADDRESS_MIRROR);
	dev->SetVertexShader(vs);
	dev->SetFVF(D3DFVF_XYZ | D3DFVF_TEX1);
	dev->SetTexture(D3DDMAPSAMPLER, nullptr);
	Check(dev->SetTexture(16u, nullptr) == D3DERR_INVALIDCALL, "oob set texture stage");
	{
		IDirect3DBaseTexture9 *oobTex = reinterpret_cast<IDirect3DBaseTexture9 *>(static_cast<uintptr_t>(0xDEADBEEFu));
		DWORD oobVal = 0xDEADBEEFu;
		Check(dev->GetTexture(16u, &oobTex) == D3DERR_INVALIDCALL &&
		      oobTex == reinterpret_cast<IDirect3DBaseTexture9 *>(static_cast<uintptr_t>(0xDEADBEEFu)), "oob texture stage");
		Check(dev->GetSamplerState(16u, D3DSAMP_ADDRESSU, &oobVal) == D3DERR_INVALIDCALL && oobVal == 0xDEADBEEFu, "oob sampler stage");
	}
	CheckStage(dev, D3DVERTEXTEXTURESAMPLER0, t, D3DTADDRESS_CLAMP);
	td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rt = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &rt)) || FAILED(warp->CreateRenderTargetView(rt, nullptr, &rtv))) return 9;
	cmd->Emit(CmdOp::SetTargets, CmdSetTargets{rtv, nullptr, nullptr, nullptr, 4, 4});
	cmd->Emit(CmdOp::SetViewport, CmdSetViewport{{0,0,4,4,0,1}});
	const float tri[15] = {-1,-1,0.5f,0,0, 0,1,0.5f,0,0, 1,-1,0.5f,0,0};
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, 5 * sizeof(float));
	auto *exec = new D3D11Executor;
	if (!exec->Init(warp, ctx)) return 10;
	exec->Execute(*cmd, false, nullptr, rtv);
	ID3D11ShaderResourceView *actual = nullptr;
	ctx->VSGetShaderResources(16, 1, &actual);
	Check(actual == srv, "WARP missing VS texture");
	if (actual) actual->Release();
	ID3D11SamplerState *smp = nullptr;
	ctx->VSGetSamplers(3, 1, &smp);
	D3D11_SAMPLER_DESC sd{};
	if (smp) { smp->GetDesc(&sd); smp->Release(); }
	Check(sd.AddressU == D3D11_TEXTURE_ADDRESS_MIRROR, "WARP missing VS sampler");
	td.BindFlags = 0;
	td.Usage = D3D11_USAGE_STAGING;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *readback = nullptr;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &readback))) return 12;
	for (int pass = 0; pass < 2; ++pass) {
		if (pass) {
			const float clear[4]{};
			ctx->ClearRenderTargetView(rtv, clear);
			exec->Execute(*cmd, true, nullptr, rtv);
		}
		ctx->CopyResource(readback, rt);
		D3D11_MAPPED_SUBRESOURCE map{};
		if (FAILED(ctx->Map(readback, 0, D3D11_MAP_READ, 0, &map))) return 13;
		const auto *row = reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(map.pData) + 2 * map.RowPitch);
		if (row[2] != 0xff003074u) printf("pass=%d actual=%08x\n", pass, row[2]);
		Check(row[2] == 0xff003074u, "vertex samples missing from rendered pixel");
		ctx->Unmap(readback, 0);
	}
	readback->Release();
	dev->SetVertexShader(nullptr);
	dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, tri, 5 * sizeof(float));
	exec->Execute(*cmd, false, nullptr, rtv);
	actual = nullptr;
	ctx->VSGetShaderResources(16, 1, &actual);
	Check(!actual, "stale texture after switching to fixed function");
	if (actual) actual->Release();
	exec->Shutdown();
	delete exec;
	dev->SetTexture(D3DVERTEXTEXTURESAMPLER0, nullptr);
	dev->SetTexture(D3DVERTEXTEXTURESAMPLER3, nullptr);
	Record(Fixture{}, dev, nullptr);
	delete cmd;
	vs->Release(); t->Release();
	Check(dev->Release() == 0, "device reference leak");
	rtv->Release(); rt->Release(); srv->Release(); tex->Release();
	ctx->Release(); warp->Release();
	printf("vertex_texture failures=%d\n", failures);
	return failures != 0;
}
