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

#include "core/config.h"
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

template<auto cmdMember, auto recentMember> struct CmdAccess {
	friend void Bind(mc::gfx::ProxyD3D11Device9 &dev, mc::gfx::FrameCmdBuffer *cmd) { dev.*cmdMember = cmd; }
	friend void TrimUploads(mc::gfx::ProxyD3D11Device9 &dev) { (dev.*recentMember).Trim(); }
};
void Bind(mc::gfx::ProxyD3D11Device9 &, mc::gfx::FrameCmdBuffer *);
void TrimUploads(mc::gfx::ProxyD3D11Device9 &);
template struct CmdAccess<&mc::gfx::ProxyD3D11Device9::m_curCmd, &mc::gfx::ProxyD3D11Device9::m_recentUploads>;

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

// Issue #239: static VB/IB must survive VA Guard trimming m_recentUploads and multi-slice partial writes
// when page-file TextureBackup is active (e.g. Intel UHD 128 MB on Rodina RP).
void TestPageFileBackupAfterVaTrim(ID3D11Device *gpu, ID3D11DeviceContext *ctx)
{
	using namespace mc::gfx;
	constexpr UINT kBytes = 160u * 1024u;
	constexpr UINT kHalf  = kBytes / 2u;
	const bool prevCfg = mc::g_cfg.textureBackup;
	mc::g_cfg.textureBackup = true;

	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(2);
	Bind(*dev, cmd);

	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = kBytes;
	bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	ID3D11Buffer *oldVb = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &oldVb)), "Backup VB on old device");
	auto *vb = new D11VertexBuffer9(dev, oldVb, kBytes, D3DUSAGE_WRITEONLY, 0u, D3DPOOL_MANAGED);
	if (oldVb) oldVb->Release();

	std::vector<uint8_t> wantVb(kBytes), gotVb(kBytes);
	for (UINT i = 0u; i < kBytes; ++i) wantVb[i] = static_cast<uint8_t>((i * 43u + 17u) & 0xFFu);

	void *p = nullptr;
	Check(SUCCEEDED(vb->Lock(0u, kHalf, &p, 0u)) && p, "VB slice 0 lock");
	if (p) std::memcpy(p, wantVb.data(), kHalf);
	Check(SUCCEEDED(vb->Unlock()), "VB slice 0 unlock");

	// Simulate VA Guard wiping RecentBufferUploads between sub-allocated mesh writes.
	TrimUploads(*dev);

	p = nullptr;
	Check(SUCCEEDED(vb->Lock(kHalf, kHalf, &p, 0u)) && p, "VB slice 1 lock after VA trim");
	if (p) std::memcpy(p, wantVb.data() + kHalf, kHalf);
	Check(SUCCEEDED(vb->Unlock()), "VB slice 1 unlock");

	// Simulate another VA Guard trim right before TDR.
	TrimUploads(*dev);

	Check(!vb->RebuildForNewDevice(nullptr) && vb->DataLost(), "VB release marks dataLost before rebuild");
	Check(vb->RebuildForNewDevice(gpu) && vb->Buf() && !vb->DataLost(), "VB rebuilds from page-file backup after VA trim");
	Check(ReadbackGpuBuffer(gpu, ctx, vb->Buf(), gotVb.data(), kBytes) && gotVb == wantVb,
	      "VB preserves both partial slices across VA trim + device loss");

	// Large static IB (>128 KB) must also survive VA Guard trim + device loss.
	bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
	ID3D11Buffer *oldIb = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &oldIb)), "Backup IB on old device");
	auto *ib = new D11IndexBuffer9(dev, oldIb, kBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED);
	if (oldIb) oldIb->Release();

	std::vector<uint8_t> wantIb(kBytes), gotIb(kBytes);
	for (UINT i = 0u; i < kBytes; ++i) wantIb[i] = static_cast<uint8_t>((i * 19u + 5u) & 0xFFu);
	p = nullptr;
	Check(SUCCEEDED(ib->Lock(0u, kBytes, &p, 0u)) && p, "Large IB lock");
	if (p) std::memcpy(p, wantIb.data(), kBytes);
	Check(SUCCEEDED(ib->Unlock()), "Large IB unlock");
	TrimUploads(*dev);
	Check(!ib->RebuildForNewDevice(nullptr) && ib->DataLost(), "IB release marks dataLost before rebuild");
	Check(ib->RebuildForNewDevice(gpu) && ib->Buf() && !ib->DataLost(), "IB rebuilds from page-file backup after VA trim");
	Check(ReadbackGpuBuffer(gpu, ctx, ib->Buf(), gotIb.data(), kBytes) && gotIb == wantIb,
	      "Large IB preserves indices across VA trim + device loss");

	cmd->ReleaseRetained();
	Bind(*dev, nullptr);
	delete cmd;
	vb->Release();
	ib->Release();
	dev->Release();
	mc::g_cfg.textureBackup = prevCfg;
}

// Issue #339: RenderWare creates static building VBs with D3DUSAGE_WRITEONLY and performs overlapping
// non-DISCARD locks that overwrite only the 4-byte prelight color per vertex (_rxD3D9ReInstance).
// Both recent-upload cache hits and post-trim backup restores MUST preserve untouched position/UV bytes.
void TestWriteOnlyOverlapPreservesUntouchedFields(ID3D11Device *gpu, ID3D11DeviceContext *ctx)
{
	using namespace mc::gfx;
	constexpr UINT kStride = 32u;
	constexpr UINT kVerts  = 64u;
	constexpr UINT kBytes  = kStride * kVerts;
	const bool prevCfg = mc::g_cfg.textureBackup;
	mc::g_cfg.textureBackup = true;

	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(3);
	Bind(*dev, cmd);

	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth = kBytes;
	bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	ID3D11Buffer *gpuVb = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &gpuVb)), "WriteOnly VB create");
	auto *vb = new D11VertexBuffer9(dev, gpuVb, kBytes, D3DUSAGE_WRITEONLY, 0u, D3DPOOL_MANAGED);
	if (gpuVb) gpuVb->Release();

	std::vector<uint8_t> want(kBytes);
	for (UINT v = 0u; v < kVerts; ++v) {
		for (UINT b = 0u; b < kStride; ++b)
			want[v * kStride + b] = static_cast<uint8_t>(((v * 17u + b * 13u + 3u) & 0xFEu) | 1u);
	}

	// 1. Initial full upload (parks m_cpuBuf into m_recentUploads and saves page-file backup).
	void *p = nullptr;
	Check(SUCCEEDED(vb->Lock(0u, kBytes, &p, 0u)) && p, "WriteOnly VB initial lock");
	if (p) std::memcpy(p, want.data(), kBytes);
	Check(SUCCEEDED(vb->Unlock()), "WriteOnly VB initial unlock");

	// 2. Overlapping sparse-stride prelight update while still in m_recentUploads (must NOT zero pos/UV).
	p = nullptr;
	Check(SUCCEEDED(vb->Lock(0u, kBytes, &p, 0u)) && p, "WriteOnly VB overlap lock (recentUploads)");
	if (p) {
		auto *dst = static_cast<uint8_t *>(p);
		for (UINT v = 0u; v < kVerts; ++v) {
			const uint32_t newPrelight = 0xFF112233u + v;
			std::memcpy(dst + v * kStride + 12u, &newPrelight, 4u);
			std::memcpy(want.data() + v * kStride + 12u, &newPrelight, 4u);
		}
		Check(std::memcmp(dst, want.data(), kBytes) == 0,
		      "WriteOnly VB overlap lock preserves untouched pos/UV from m_recentUploads (#339)");
	}
	Check(SUCCEEDED(vb->Unlock()), "WriteOnly VB overlap unlock");

	// 3. Same overlapping partial update on a second VB after TrimUploads evicts m_recentUploads.
	ID3D11Buffer *gpuVb2 = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &gpuVb2)), "WriteOnly VB2 create");
	auto *vb2 = new D11VertexBuffer9(dev, gpuVb2, kBytes, D3DUSAGE_WRITEONLY, 0u, D3DPOOL_MANAGED);
	if (gpuVb2) gpuVb2->Release();
	p = nullptr;
	Check(SUCCEEDED(vb2->Lock(0u, kBytes, &p, 0u)) && p, "WriteOnly VB2 initial lock");
	if (p) std::memcpy(p, want.data(), kBytes);
	Check(SUCCEEDED(vb2->Unlock()), "WriteOnly VB2 initial unlock");
	TrimUploads(*dev);

	p = nullptr;
	Check(SUCCEEDED(vb2->Lock(0u, kBytes, &p, 0u)) && p, "WriteOnly VB2 overlap lock (post-trim)");
	if (p) {
		auto *dst = static_cast<uint8_t *>(p);
		for (UINT v = 0u; v < kVerts; ++v) {
			const uint32_t nightPrelight = 0xFF445566u + v;
			std::memcpy(dst + v * kStride + 12u, &nightPrelight, 4u);
			std::memcpy(want.data() + v * kStride + 12u, &nightPrelight, 4u);
		}
		Check(std::memcmp(dst, want.data(), kBytes) == 0,
		      "WriteOnly VB overlap lock preserves untouched pos/UV after recentUploads eviction (#339)");
	}
	Check(SUCCEEDED(vb2->Unlock()), "WriteOnly VB2 overlap unlock");

	// 4. Same invariant for static D3DUSAGE_WRITEONLY index buffers.
	bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
	constexpr UINT kIbBytes = 140u * 1024u;
	bd.ByteWidth = kIbBytes;
	ID3D11Buffer *gpuIb = nullptr;
	Check(SUCCEEDED(gpu->CreateBuffer(&bd, nullptr, &gpuIb)), "WriteOnly IB create");
	auto *ib = new D11IndexBuffer9(dev, gpuIb, kIbBytes, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED);
	if (gpuIb) gpuIb->Release();
	std::vector<uint8_t> wantIb(kIbBytes);
	for (UINT i = 0u; i < kIbBytes; ++i) wantIb[i] = static_cast<uint8_t>(((i * 29u + 7u) & 0xFEu) | 1u);
	p = nullptr;
	Check(SUCCEEDED(ib->Lock(0u, kIbBytes, &p, 0u)) && p, "WriteOnly IB initial lock");
	if (p) std::memcpy(p, wantIb.data(), kIbBytes);
	Check(SUCCEEDED(ib->Unlock()), "WriteOnly IB initial unlock");
	TrimUploads(*dev);

	p = nullptr;
	Check(SUCCEEDED(ib->Lock(0u, kIbBytes, &p, 0u)) && p, "WriteOnly IB overlap lock (post-trim)");
	if (p) {
		auto *dst = static_cast<uint8_t *>(p);
		dst[0] = 0xAAu; dst[1] = 0x55u;
		wantIb[0] = 0xAAu; wantIb[1] = 0x55u;
		Check(std::memcmp(dst, wantIb.data(), kIbBytes) == 0,
		      "WriteOnly IB overlap lock preserves untouched indices (#339)");
	}
	Check(SUCCEEDED(ib->Unlock()), "WriteOnly IB overlap unlock");

	(void)ctx;
	cmd->ReleaseRetained();
	Bind(*dev, nullptr);
	delete cmd;
	ib->Release();
	vb2->Release();
	vb->Release();
	dev->Release();
	mc::g_cfg.textureBackup = prevCfg;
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
	TestPageFileBackupAfterVaTrim(dev.Get(), ctx.Get());
	TestWriteOnlyOverlapPreservesUntouchedFields(dev.Get(), ctx.Get());

	if (g_fails != 0) {
		std::fprintf(stderr, "device_loss_buffers: %d FAILED\n", g_fails);
		return 1;
	}
	std::printf("device_loss_buffers: OK\n");
	return 0;
}
