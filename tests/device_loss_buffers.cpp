// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #239: CPU-backed VB/IB created while D3D11 device is lost must Lock/Unlock cleanly,
// retain CPU contents across Unlock(), and materialize exact bytes onto the recreated WARP D3D11 device.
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
#include <cstring>
#include <vector>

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

bool ReadbackGpuBuffer(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Buffer *src, void *dst, uint32_t bytes)
{
	D3D11_BUFFER_DESC sd{};
	src->GetDesc(&sd);
	sd.Usage          = D3D11_USAGE_STAGING;
	sd.BindFlags      = 0u;
	sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	sd.MiscFlags      = 0u;
	Microsoft::WRL::ComPtr<ID3D11Buffer> stg;
	if (FAILED(dev->CreateBuffer(&sd, nullptr, &stg)) || !stg) return false;
	ctx->CopyResource(stg.Get(), src);
	D3D11_MAPPED_SUBRESOURCE map{};
	if (FAILED(ctx->Map(stg.Get(), 0u, D3D11_MAP_READ, 0u, &map)) || !map.pData) return false;
	std::memcpy(dst, map.pData, bytes);
	ctx->Unmap(stg.Get(), 0u);
	return true;
}

template<auto member> struct CmdAccess {
	friend void Bind(mc::gfx::ProxyD3D11Device9 &dev, mc::gfx::FrameCmdBuffer *cmd) { dev.*member = cmd; }
};
void Bind(mc::gfx::ProxyD3D11Device9 &, mc::gfx::FrameCmdBuffer *);
template struct CmdAccess<&mc::gfx::ProxyD3D11Device9::m_curCmd>;

template<class T>
void CheckUploadedBuffer(ID3D11Device *gpu, ID3D11DeviceContext *ctx, T *buf, const char *what)
{
	const uint32_t bytes = buf->Desc().Size;
	std::vector<uint8_t> want(bytes), got(bytes);
	for (uint32_t i = 0u; i < bytes; ++i) want[i] = static_cast<uint8_t>(i * 29u + 3u);
	void *p = nullptr;
	Check(SUCCEEDED(buf->Lock(0u, 0u, &p, 0u)) && p, what);
	if (!p) return;
	std::memcpy(p, want.data(), bytes);
	Check(SUCCEEDED(buf->Unlock()), what);
	// A second pass proves that the first recovery did not use up the only copy.
	for (int pass = 0; pass < 2; ++pass) {
		std::memset(got.data(), 0, got.size());
		Check(buf->RebuildForNewDevice(gpu) && buf->Buf() &&
		      ReadbackGpuBuffer(gpu, ctx, buf->Buf(), got.data(), bytes) && got == want, what);
	}
	p = nullptr;
	Check(SUCCEEDED(buf->Lock(0u, 0u, &p, D3DLOCK_READONLY)) && p && !std::memcmp(p, want.data(), bytes), what);
	if (p) buf->Unlock();
}

// Buffers uploaded before the loss park their CPU copy in RecentBufferUploads.
void TestUploadedBeforeLoss(ID3D11Device *gpu, ID3D11DeviceContext *ctx)
{
	using namespace mc::gfx;
	constexpr UINT kBytes = 131088u;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Bind(*dev, cmd);
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = kBytes;
	bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	ID3D11Buffer *old = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &old)), "VB on the old device");
	auto *vb = new D11VertexBuffer9(dev, old, kBytes, D3DUSAGE_WRITEONLY, 0u, D3DPOOL_MANAGED);
	if (old) old->Release();
	CheckUploadedBuffer(gpu, ctx, vb, "VB uploaded before the loss keeps its vertices");

	bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
	old = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &old)), "IB on the old device");
	auto *ib = new D11IndexBuffer9(dev, old, kBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED);
	if (old) old->Release();
	CheckUploadedBuffer(gpu, ctx, ib, "IB uploaded before the loss keeps its indices");

	cmd->ReleaseRetained();
	Bind(*dev, nullptr);
	delete cmd;
	vb->Release();
	ib->Release();
	dev->Release();
}

} // namespace

int main()
{
	using Microsoft::WRL::ComPtr;
	ComPtr<ID3D11Device> dev;
	ComPtr<ID3D11DeviceContext> ctx;
	Check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                                  D3D11_SDK_VERSION, &dev, nullptr, &ctx)),
	      "Create WARP D3D11 device");
	if (!dev || !ctx) return 1;

	// Static VB created with nullptr ID3D11Buffer during device loss (like __rpD3D9SkinGeometryReinstance).
	constexpr uint32_t kVbBytes = 256u;
	auto *vb = new mc::gfx::D11VertexBuffer9(nullptr, nullptr, kVbBytes, D3DUSAGE_WRITEONLY, 0u, D3DPOOL_MANAGED);
	void *pVb = nullptr;
	Check(SUCCEEDED(vb->Lock(0u, kVbBytes, &pVb, 0u)) && pVb != nullptr, "CPU-backed VB Lock succeeds");
	uint8_t expectVb[kVbBytes]{};
	for (uint32_t i = 0u; i < kVbBytes; ++i) expectVb[i] = static_cast<uint8_t>((i * 37u + 11u) & 0xFFu);
	if (pVb) std::memcpy(pVb, expectVb, kVbBytes);
	Check(SUCCEEDED(vb->Unlock()), "CPU-backed VB Unlock succeeds");
	Check(vb->CpuData() != nullptr, "CPU-backed VB retains CPU data until RebuildForNewDevice");
	Check(vb->RebuildForNewDevice(dev.Get()) && vb->Buf() != nullptr, "VB RebuildForNewDevice materializes GPU buffer");
	uint8_t gotVb[kVbBytes]{};
	Check(vb->Buf() && ReadbackGpuBuffer(dev.Get(), ctx.Get(), vb->Buf(), gotVb, kVbBytes), "VB GPU readback succeeds");
	Check(std::memcmp(gotVb, expectVb, kVbBytes) == 0, "Rebuilt VB matches bytes written while device was lost");
	vb->Release();

	// Large static IB (>128 KB threshold) created with nullptr ID3D11Buffer during device loss.
	constexpr uint32_t kIbBytes = 140u * 1024u;
	auto *ib = new mc::gfx::D11IndexBuffer9(nullptr, nullptr, kIbBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED);
	void *pIb = nullptr;
	Check(SUCCEEDED(ib->Lock(0u, kIbBytes, &pIb, 0u)) && pIb != nullptr, "CPU-backed IB Lock succeeds");
	if (pIb) {
		auto *w = static_cast<uint16_t *>(pIb);
		for (uint32_t i = 0u; i < kIbBytes / 2u; ++i) w[i] = static_cast<uint16_t>((i * 13u + 7u) & 0xFFFFu);
	}
	Check(SUCCEEDED(ib->Unlock()), "CPU-backed IB Unlock succeeds");
	Check(ib->CpuData() != nullptr, "CPU-backed large IB retains CPU data until RebuildForNewDevice");
	Check(ib->RebuildForNewDevice(dev.Get()) && ib->Buf() != nullptr, "IB RebuildForNewDevice materializes GPU buffer");
	std::vector<uint16_t> gotIb(kIbBytes / 2u, 0u);
	Check(ib->Buf() && ReadbackGpuBuffer(dev.Get(), ctx.Get(), ib->Buf(), gotIb.data(), kIbBytes), "IB GPU readback succeeds");
	bool ibMatch = true;
	for (uint32_t i = 0u; i < kIbBytes / 2u; ++i) {
		if (gotIb[i] != static_cast<uint16_t>((i * 13u + 7u) & 0xFFFFu)) { ibMatch = false; break; }
	}
	Check(ibMatch, "Rebuilt large IB matches indices written while device was lost");
	ib->Release();

	TestUploadedBeforeLoss(dev.Get(), ctx.Get());

	if (g_fails != 0) {
		std::fprintf(stderr, "device_loss_buffers: %d FAILED\n", g_fails);
		return 1;
	}
	std::printf("device_loss_buffers: OK\n");
	return 0;
}
