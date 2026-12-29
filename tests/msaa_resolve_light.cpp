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
// A distant rail thinner than a pixel must keep its light while it moves between pixel rows.
// The fixed-function resolve averages gamma-encoded colour and lost about half of it (fence flicker with MSAA).
#include "gfx/d3d11_cmd_stream.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {
using Microsoft::WRL::ComPtr;
constexpr UINT kW = 16u, kH = 16u;

double Light(uint8_t v)
{
	const double c = v / 255.0;
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

constexpr char kHlsl[] = R"(
cbuffer C : register(b0) { float4 bar; float4 colour; };
float4 Vs(uint id : SV_VertexID) : SV_POSITION
{
	return float4((id & 1) ? 1 : -1, 1 - 2 * ((id & 2) ? bar.y : bar.x) / 16, 0.5, 1);
}
float4 Ps() : SV_TARGET { return colour; }
)";
}

int main(int argc, char **)
{
	const auto type = argc > 1 ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
	                            D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return 2;
	auto *exec = new mc::gfx::D3D11Executor;
	bool ok = exec->Init(dev.Get(), ctx.Get());
	const bool useShaderResolve = exec->CanResolveByLight();
	ComPtr<ID3DBlob> vb, pb;
	ComPtr<ID3D11VertexShader> vs;
	ComPtr<ID3D11PixelShader> ps;
	ok = ok && SUCCEEDED(D3DCompile(kHlsl, sizeof(kHlsl) - 1, nullptr, nullptr, nullptr, "Vs", "vs_5_0", 0, 0, &vb, nullptr)) &&
	     SUCCEEDED(D3DCompile(kHlsl, sizeof(kHlsl) - 1, nullptr, nullptr, nullptr, "Ps", "ps_5_0", 0, 0, &pb, nullptr)) &&
	     SUCCEEDED(dev->CreateVertexShader(vb->GetBufferPointer(), vb->GetBufferSize(), nullptr, &vs)) &&
	     SUCCEEDED(dev->CreatePixelShader(pb->GetBufferPointer(), pb->GetBufferSize(), nullptr, &ps));
	D3D11_BUFFER_DESC bd{ 32u, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0u, 0u, 0u };
	ComPtr<ID3D11Buffer> cb;
	ok = ok && SUCCEEDED(dev->CreateBuffer(&bd, nullptr, &cb));
	D3D11_RASTERIZER_DESC rd{};
	rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.MultisampleEnable = TRUE; rd.DepthClipEnable = TRUE;
	ComPtr<ID3D11RasterizerState> rs;
	ok = ok && SUCCEEDED(dev->CreateRasterizerState(&rd, &rs));

	D3D11_TEXTURE2D_DESC td{ kW, kH, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u }, D3D11_USAGE_DEFAULT,
	                         D3D11_BIND_RENDER_TARGET, 0u, 0u };
	ComPtr<ID3D11Texture2D> out, staging;
	ComPtr<ID3D11RenderTargetView> outRtv;
	ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &out)) &&
	     SUCCEEDED(dev->CreateRenderTargetView(out.Get(), nullptr, &outRtv));
	td.BindFlags = 0u; td.Usage = D3D11_USAGE_STAGING; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ok = ok && SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &staging));
	uint8_t px[kH][4]{};
	auto read = [&]() {
		ctx->CopyResource(staging.Get(), out.Get());
		D3D11_MAPPED_SUBRESOURCE m{};
		if (FAILED(ctx->Map(staging.Get(), 0u, D3D11_MAP_READ, 0u, &m))) return false;
		for (UINT y = 0; y < kH; ++y) memcpy(px[y], static_cast<const uint8_t *>(m.pData) + y * m.RowPitch + 8u * 4u, 4u);
		ctx->Unmap(staging.Get(), 0u);
		return true;
	};
	unsigned tested = 0, frame = 0;
	for (const UINT samples : { 2u, 4u, 8u }) {
		UINT levels = 0;
		if (!ok || FAILED(dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, samples, &levels)) || !levels) continue;
		D3D11_TEXTURE2D_DESC md{ kW, kH, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { samples, 0u }, D3D11_USAGE_DEFAULT,
		                         D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
		ComPtr<ID3D11Texture2D> ms;
		ComPtr<ID3D11RenderTargetView> msRtv;
		ComPtr<ID3D11ShaderResourceView> msSrv;
		if (FAILED(dev->CreateTexture2D(&md, nullptr, &ms)) || FAILED(dev->CreateRenderTargetView(ms.Get(), nullptr, &msRtv)) ||
		    FAILED(dev->CreateShaderResourceView(ms.Get(), nullptr, &msSrv))) { ok = false; break; }
		++tested;

		// Pixels without an edge must stay exactly as they were, alpha included.
		for (UINT v = 0; v < 256u; ++v) {
			const float c[4] = { v / 255.0f, (255u - v) / 255.0f, ((v * 7u) & 255u) / 255.0f, v / 255.0f };
			ctx->ClearRenderTargetView(msRtv.Get(), c);
			exec->BlitToBackbuffer(outRtv.Get(), kW, kH, msSrv.Get(), false, true, true);
			if (!read() || px[8][2] != v || px[8][1] != 255u - v || px[8][0] != ((v * 7u) & 255u) || px[8][3] != v) {
				printf("FAIL %ux: flat colour %u became %u,%u,%u,%u\n", samples, v, px[8][2], px[8][1], px[8][0], px[8][3]);
				ok = false; break;
			}
		}

		// #309/#326 sharpness guard: a solid background pixel adjacent to a sharp high-contrast MSAA edge
		// must stay 100% untouched (zero 3x3 neighbor blur bleeding onto non-edge pixels).
		{
			const float bg[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
			const float edgeBar[8] = { 6.5f, 8.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f };
			ctx->ClearRenderTargetView(msRtv.Get(), bg);
			ctx->UpdateSubresource(cb.Get(), 0u, nullptr, edgeBar, 0u, 0u);
			ID3D11ShaderResourceView *none = nullptr;
			ctx->PSSetShaderResources(0u, 1u, &none);
			ctx->OMSetRenderTargets(1u, msRtv.GetAddressOf(), nullptr);
			ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
			ctx->OMSetDepthStencilState(nullptr, 0u);
			ctx->RSSetState(rs.Get());
			const D3D11_VIEWPORT vp{ 0.0f, 0.0f, float(kW), float(kH), 0.0f, 1.0f };
			ctx->RSSetViewports(1u, &vp);
			ctx->IASetInputLayout(nullptr);
			ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
			ctx->VSSetShader(vs.Get(), nullptr, 0u);
			ctx->PSSetShader(ps.Get(), nullptr, 0u);
			ctx->VSSetConstantBuffers(0u, 1u, cb.GetAddressOf());
			ctx->PSSetConstantBuffers(0u, 1u, cb.GetAddressOf());
			ctx->Draw(4u, 0u);
			exec->BlitToBackbuffer(outRtv.Get(), kW, kH, msSrv.Get(), false, true, true);
			if (!read() || px[5][1] != 0u || px[7][1] != 255u) {
				printf("FAIL %ux: MSAA edge bled into solid neighbors (row5=%u row7=%u)\n", samples, px[5][1], px[7][1]);
				ok = false;
			}
		}

		// 0 = fixed-function, 1 = direct call, 2 and 3 = StretchRect with and without a view of the destination.
		// A rail (0.94 px) must flicker clearly less than before, a window bar (0.45 px) and a sill (0.1 px) not more.
		for (const float width : { 0.1f, 0.45f, 0.94f }) {
		double lo[4] = { 1e9, 1e9, 1e9, 1e9 }, hi[4] = {}, peakSum[4] = {}, peakSq[4] = {};
		for (int step = 0; step < 64; ++step) {
			const float top = 6.0f + step / 64.0f;
			const float data[8] = { top, top + width, 0.0f, 0.0f, 0.62f, 0.62f, 0.62f, 1.0f };
			const float bg[4] = { 0.08f, 0.08f, 0.08f, 1.0f };
			uint8_t reference[2][kH][4]{};
			for (int fixed = 0; fixed < 4; ++fixed) {
				ctx->ClearRenderTargetView(msRtv.Get(), bg);
				ctx->UpdateSubresource(cb.Get(), 0u, nullptr, data, 0u, 0u);
				ID3D11ShaderResourceView *none = nullptr;
				ctx->PSSetShaderResources(0u, 1u, &none);
				ctx->OMSetRenderTargets(1u, msRtv.GetAddressOf(), nullptr);
				ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
				ctx->OMSetDepthStencilState(nullptr, 0u);
				ctx->RSSetState(rs.Get());
				const D3D11_VIEWPORT vp{ 0.0f, 0.0f, float(kW), float(kH), 0.0f, 1.0f };
				ctx->RSSetViewports(1u, &vp);
				ctx->IASetInputLayout(nullptr);
				ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
				ctx->VSSetShader(vs.Get(), nullptr, 0u);
				ctx->PSSetShader(ps.Get(), nullptr, 0u);
				ctx->VSSetConstantBuffers(0u, 1u, cb.GetAddressOf());
				ctx->PSSetConstantBuffers(0u, 1u, cb.GetAddressOf());
				ctx->Draw(4u, 0u);
				if (fixed >= 2) {
					mc::gfx::CmdStretchRect copy{};
					copy.srcTex = ms.Get(); copy.srcSrv = msSrv.Get(); copy.srcW = kW; copy.srcH = kH;
					copy.dstTex = out.Get(); copy.dstW = kW; copy.dstH = kH; copy.preserveForUpload = 1u;
					if (fixed == 2) copy.dstRtv = outRtv.Get();
					const float wrong[4] = { 1.0f, 0.0f, 1.0f, 1.0f };
					ctx->ClearRenderTargetView(outRtv.Get(), wrong);
					mc::gfx::FrameCmdBuffer buf;
					buf.Reset(++frame);
					buf.Emit(mc::gfx::CmdOp::StretchRect, copy);
					exec->Execute(buf, false, nullptr, msRtv.Get());
				} else if (fixed) exec->BlitToBackbuffer(outRtv.Get(), kW, kH, msSrv.Get(), false, true, true);
				else       ctx->ResolveSubresource(out.Get(), 0u, ms.Get(), 0u, DXGI_FORMAT_B8G8R8A8_UNORM);
				if (!read()) { ok = false; break; }
				if (fixed < 2) {
					memcpy(reference[fixed], px, sizeof(px));
				} else if (memcmp(reference[useShaderResolve ? 1 : 0], px, sizeof(px)) != 0) {
					printf("FAIL %ux: StretchRect selected the wrong resolve for this adapter\n", samples);
					ok = false;
				}
				double sum = 0.0;
				for (UINT y = 2; y < 14u; ++y) sum += Light(px[y][1]) - Light(20u);
				double peak = 0.0;
				for (UINT y = 2; y < 14u; ++y) peak = (std::max)(peak, double(px[y][1]));
				peakSum[fixed] += peak; peakSq[fixed] += peak * peak;
				lo[fixed] = (std::min)(lo[fixed], sum); hi[fixed] = (std::max)(hi[fixed], sum);
			}
		}
		double flicker[4];
		for (int k = 0; k < 4; ++k) flicker[k] = sqrt((std::max)(0.0, peakSq[k] / 64.0 - peakSum[k] * peakSum[k] / 4096.0));
		printf("%ux: %.2f px line, brightness flicker: old resolve %.1f, new %.1f, StretchRect %.1f and %.1f\n",
		       samples, width, flicker[0], flicker[1], flicker[2], flicker[3]);
		const double worst = useShaderResolve ? (std::max)({ flicker[1], flicker[2], flicker[3] }) : flicker[1];
		if (samples == 8u && worst > flicker[0] * (width < 0.2f ? 1.1 : width < 0.9f ? 1.05 : 0.7)) {
			printf("FAIL %ux: a %.2f px line still flickers\n", samples, width); ok = false;
		}
		if (width < 0.9f) continue;
		const double before = lo[0] / hi[0], direct = lo[1] / hi[1];
		const double after = useShaderResolve ? (std::min)({ direct, lo[2] / hi[2], lo[3] / hi[3] }) : direct;
		printf("%ux: least/most light of a moving 0.94 px rail: old resolve %.2f, new %.2f, StretchRect %.2f and %.2f\n",
		       samples, before, lo[1] / hi[1], lo[2] / hi[2], lo[3] / hi[3]);
		// The rail covers a whole number of samples (3 or 4 of 4, 7 or 8 of 8), so some change always remains.
		const double limit = floor(0.94 * samples) / ceil(0.94 * samples) - 0.20;
		if (samples >= 4u && (after < limit || after < before + 0.15)) { printf("FAIL %ux: the rail still flickers\n", samples); ok = false; }
		}
	}
	if (!tested) { printf("FAIL: no MSAA level tested\n"); ok = false; }
	printf(ok ? "msaa_resolve_light: PASS (%u levels)\n" : "msaa_resolve_light: FAIL (%u levels)\n", tested);
	fflush(stdout);
	ExitProcess(ok ? 0u : 1u);
}
