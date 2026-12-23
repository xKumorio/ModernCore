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

#include "gfx/d3d11_shaders.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <d3d11.h>
#include <d3d9types.h>
#include <d3dcompiler.h>
#include <vector>

namespace {
// Same output order as the transpiled vertex shaders.
const char kVs[] = R"(
struct O { float4 pos : SV_POSITION; float4 c0 : COLOR0; float4 c1 : COLOR1; float4 t0 : TEXCOORD0; float4 t1 : TEXCOORD1;
           float4 t2 : TEXCOORD2; float4 t3 : TEXCOORD3; float fog : TEXCOORD8; };
O main(uint id : SV_VertexID) { O o = (O)0; o.pos = float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0.5, 1); return o; }
)";

constexpr DWORD kR0 = 0x800F0000u, kC0 = 0xA0E40000u, kC1 = 0xA0E40001u, kSat = D3DSPDM_SATURATE;
constexpr DWORD Shift(int s) { return static_cast<DWORD>(s & 15) << D3DSP_DSTSHIFT_SHIFT; }

struct Gpu {
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	ID3D11Texture2D *target = nullptr, *staging = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11VertexShader *vs = nullptr;
	ID3D11Buffer *consts = nullptr;

	bool Init(const float (&c)[64])
	{
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)))
			return false;
		D3D11_TEXTURE2D_DESC td{ 1u, 1u, 1u, 1u, DXGI_FORMAT_R32G32B32A32_FLOAT, { 1u, 0u }, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0u, 0u };
		if (FAILED(dev->CreateTexture2D(&td, nullptr, &target)) || FAILED(dev->CreateRenderTargetView(target, nullptr, &rtv))) return false;
		td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0u; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return false;
		ID3DBlob *code = nullptr;
		if (FAILED(D3DCompile(kVs, sizeof(kVs) - 1u, nullptr, nullptr, nullptr, "main", "vs_5_0", 0u, 0u, &code, nullptr))) return false;
		const HRESULT hr = dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vs);
		code->Release();
		const D3D11_BUFFER_DESC bd{ sizeof(c), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0u, 0u, 0u };
		const D3D11_SUBRESOURCE_DATA data{ c, 0u, 0u };
		if (FAILED(hr) || FAILED(dev->CreateBuffer(&bd, &data, &consts))) return false;
		const D3D11_VIEWPORT vp{ 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f };
		ctx->RSSetViewports(1u, &vp);
		ctx->OMSetRenderTargets(1u, &rtv, nullptr);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(vs, nullptr, 0u);
		ctx->PSSetConstantBuffers(0u, 1u, &consts);
		return true;
	}

	bool Run(const char *name, const std::vector<DWORD> &code, const float (&want)[4])
	{
		mc::gfx::TranspiledShader ts{};
		float got[4]{};
		bool ok = mc::gfx::TranspileD3D9Shader(dev, code.data(), code.size(), ts) && ts.ps;
		if (ok) {
			const float clear[4]{ -1.0f, -1.0f, -1.0f, -1.0f };
			ctx->ClearRenderTargetView(rtv, clear);
			ctx->PSSetShader(ts.ps, nullptr, 0u);
			ctx->Draw(3u, 0u);
			ctx->CopyResource(staging, target);
			D3D11_MAPPED_SUBRESOURCE map{};
			ok = SUCCEEDED(ctx->Map(staging, 0u, D3D11_MAP_READ, 0u, &map));
			if (ok) { memcpy(got, map.pData, sizeof(got)); ctx->Unmap(staging, 0u); }
			for (int i = 0; i < 4; ++i) ok &= std::fabs(got[i] - want[i]) < 0.001f;
		}
		if (ts.ps) ts.ps->Release();
		if (ts.psAlphaTest) ts.psAlphaTest->Release();
		std::printf("%s %s: %.3f %.3f %.3f %.3f\n", ok ? "PASS" : "FAIL", name, got[0], got[1], got[2], got[3]);
		return ok;
	}
};
}

int main()
{
	const float c[64] = { 0.1f, 0.2f, 0.4f, 0.8f, 0.5f, 0.25f, 0.75f, 1.0f };
	Gpu gpu;
	if (!gpu.Init(c)) return 2;
	const DWORD v11 = D3DPS_VERSION(1, 1), v14 = D3DPS_VERSION(1, 4), end = D3DSIO_END;
	auto mov = [&](DWORD mod) { return std::vector<DWORD>{ v11, D3DSIO_MOV, kR0 | mod, kC0, end }; };
	bool ok = gpu.Run("mov", mov(0u), { 0.1f, 0.2f, 0.4f, 0.8f });
	ok &= gpu.Run("mov_x2", mov(Shift(1)), { 0.2f, 0.4f, 0.8f, 1.6f });
	ok &= gpu.Run("mov_x4", mov(Shift(2)), { 0.4f, 0.8f, 1.6f, 3.2f });
	ok &= gpu.Run("mov_d2", mov(Shift(-1)), { 0.05f, 0.1f, 0.2f, 0.4f });
	ok &= gpu.Run("mov_x4_sat", mov(Shift(2) | kSat), { 0.4f, 0.8f, 1.0f, 1.0f });
	ok &= gpu.Run("mul_x2", { v11, D3DSIO_MUL, kR0 | Shift(1), kC0, kC1, end }, { 0.1f, 0.1f, 0.6f, 1.6f });
	// dot3 is a scalar spread over the write mask.
	ok &= gpu.Run("dp3_x2", { v11, D3DSIO_DP3, kR0 | Shift(1), kC0, kC1, end }, { 0.8f, 0.8f, 0.8f, 0.8f });
	ok &= gpu.Run("phase", { v14, D3DSIO_MOV, kR0, kC0, D3DSIO_PHASE, D3DSIO_MOV, kR0, kC1, end }, { 0.5f, 0.25f, 0.75f, 1.0f });
	return ok ? 0 : 1;
}
