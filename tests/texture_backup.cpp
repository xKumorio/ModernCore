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
#include "core/config.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;
struct Fixture {
	friend void Attach(Fixture, Device &, ID3D11Device *, FrameCmdBuffer *);
};
template<auto Presenter, auto Device11, auto Cmd>
struct Access {
	friend void Attach(Fixture, Device &dev, ID3D11Device *warp, FrameCmdBuffer *cmd)
	{
		(dev.*Presenter).*Device11 = warp;
		dev.*Cmd = cmd;
	}
};
template struct Access<&Device::m_presenter, &D3D11Presenter::m_dev, &Device::m_curCmd>;

int g_failures = 0;
void Check(bool ok, const char *name)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
	g_failures += !ok;
}

struct Case { D3DFORMAT format; UINT blockBytes; };
constexpr UINT kEdge = 256u, kLevels = 3u;

UINT RowBytes(const Case &c, UINT edge) { return c.blockBytes ? edge / 4u * c.blockBytes : edge * 4u; }
UINT Rows(const Case &c, UINT edge) { return c.blockBytes ? edge / 4u : edge; }
uint8_t Pixel(UINT seed, UINT x, UINT y) { return static_cast<uint8_t>(seed + x * 7u + y * 13u); }

bool Write(IDirect3DTexture9 *tex, const Case &c, UINT level, UINT seed)
{
	D3DLOCKED_RECT lr{};
	if (FAILED(tex->LockRect(level, &lr, nullptr, 0)) || !lr.pBits) return false;
	for (UINT y = 0; y < Rows(c, kEdge >> level); ++y)
		for (UINT x = 0; x < RowBytes(c, kEdge >> level); ++x)
			static_cast<uint8_t *>(lr.pBits)[static_cast<size_t>(y) * lr.Pitch + x] = Pixel(seed + level, x, y);
	return SUCCEEDED(tex->UnlockRect(level));
}

bool GpuHolds(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *tex, const Case &c, UINT seed)
{
	D3D11_TEXTURE2D_DESC td{};
	tex->GetDesc(&td);
	td.Usage = D3D11_USAGE_STAGING;
	td.BindFlags = td.MiscFlags = 0u;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *staging = nullptr;
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return false;
	ctx->CopyResource(staging, tex);
	bool same = true;
	for (UINT level = 0; same && level < kLevels; ++level) {
		D3D11_MAPPED_SUBRESOURCE map{};
		if (FAILED(ctx->Map(staging, level, D3D11_MAP_READ, 0u, &map))) { same = false; break; }
		for (UINT y = 0; y < Rows(c, kEdge >> level); ++y)
			for (UINT x = 0; x < RowBytes(c, kEdge >> level); ++x)
				same &= static_cast<const uint8_t *>(map.pData)[static_cast<size_t>(y) * map.RowPitch + x] == Pixel(seed + level, x, y);
		ctx->Unmap(staging, level);
	}
	staging->Release();
	return same;
}

D11Texture9 *Create(Device &dev, const Case &c, UINT seed)
{
	IDirect3DTexture9 *tex = nullptr;
	if (FAILED(dev.CreateTexture(kEdge, kEdge, kLevels, 0, c.format, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return nullptr;
	for (UINT level = 0; level < kLevels; ++level)
		if (!Write(tex, c, level, seed)) {
			tex->Release();
			return nullptr;
		}
	return static_cast<D11Texture9 *>(tex);
}

// The address space guard and the per-frame trim both end in this call.
bool Trim(D11Texture9 *tex)
{
	bool empty = true;
	for (UINT level = 0; level < kLevels; ++level) {
		IDirect3DSurface9 *surface = nullptr;
		if (FAILED(tex->GetSurfaceLevel(level, &surface))) return false;
		auto *s = static_cast<D11Surface9 *>(surface);
		s->TryTrimCpuBufIfTransient(true);
		empty &= s->CpuBuf().empty();
		surface->Release();
	}
	return empty;
}

bool Lose(D11Texture9 *tex, ID3D11Device *warp, ID3D11DeviceContext *ctx)
{
	tex->RebuildForNewDevice(nullptr, nullptr);
	return tex->RebuildForNewDevice(warp, ctx);
}

void TestFormat(Device &dev, ID3D11Device *warp, ID3D11DeviceContext *ctx, const Case &c, const char *name)
{
	std::printf("[%s]\n", name);
	mc::g_cfg.textureBackup = false;
	D11Texture9 *off = Create(dev, c, 3u);
	Check(off && Trim(off) && TextureBackupReservedBytes() == 0u, "disabled: nothing is saved");
	Check(off && Lose(off, warp, ctx) && off->PixelsLost(), "and the rebuilt texture is reported as blank");
	if (off) off->Release();

	mc::g_cfg.textureBackup = true;
	D11Texture9 *tex = Create(dev, c, 3u);
	Check(tex && Trim(tex), "the CPU buffers are still freed");
	if (!tex) return;
	Check(Lose(tex, warp, ctx) && GpuHolds(warp, ctx, tex->D3DTex(), c, 3u), "pixels survive the first loss");
	Check(!tex->PixelsLost(), "a refilled texture is not reported as blank");
	Check(Lose(tex, warp, ctx) && GpuHolds(warp, ctx, tex->D3DTex(), c, 3u), "and the second one");

	IDirect3DSurface9 *surface = nullptr;
	if (SUCCEEDED(tex->GetSurfaceLevel(0, &surface))) {
		auto *s = static_cast<D11Surface9 *>(surface);
		Check(s->Backup().Valid(), "the top level is saved");
		s->MarkGpuWritten();
		Check(!s->Backup().Valid(), "pixels drawn by the GPU make the saved copy stale");
		surface->Release();
	}
	Lose(tex, warp, ctx); // Clears the GPU-written mark, which would ask for a readback below.
	for (UINT level = 0; level < kLevels; ++level) Write(tex, c, level, 90u);
	Check(Lose(tex, warp, ctx) && GpuHolds(warp, ctx, tex->D3DTex(), c, 90u), "a rewritten texture restores its new pixels");
	tex->Release();

	// A read-only lock before the trim used to throw the buffer away without saving it.
	if ((tex = Create(dev, c, 41u)) != nullptr) {
		for (UINT level = 0; level < kLevels; ++level) {
			D3DLOCKED_RECT lr{};
			if (SUCCEEDED(tex->LockRect(level, &lr, nullptr, D3DLOCK_READONLY))) tex->UnlockRect(level);
		}
		Trim(tex);
		Check(Lose(tex, warp, ctx) && GpuHolds(warp, ctx, tex->D3DTex(), c, 41u), "a read-only lock keeps the pixels");
		tex->Release();
	}
	mc::g_cfg.textureBackup = false;
}

// One thread restores a backup while another one drops and rewrites it, and a third reuses the freed blocks.
void TestRace()
{
	constexpr size_t kBytes = 20000u;
	TextureBackup shared;
	std::atomic<bool> stop{ false };
	std::atomic<int> loads{ 0 }, wrong{ 0 };
	std::thread writer([&] {
		std::vector<uint8_t> pixels(kBytes);
		for (int i = 0; i < 60000; ++i) {
			memset(pixels.data(), 1 + i % 100, kBytes);
			StoreTextureBackup(shared, pixels.data(), kBytes);
			FreeTextureBackup(shared);
		}
		stop = true;
	});
	std::thread other([&] {
		const std::vector<uint8_t> pixels(kBytes, 0xEEu);
		while (!stop) {
			TextureBackup own[4];
			for (auto &b : own) StoreTextureBackup(b, pixels.data(), kBytes);
			for (auto &b : own) FreeTextureBackup(b);
		}
	});
	std::vector<uint8_t> out(kBytes);
	while (!stop) {
		if (!LoadTextureBackup(shared, out.data(), kBytes)) continue;
		++loads;
		// Whole pixels of one write, never those of the other owner.
		if (out[0] == 0xEEu || memcmp(out.data(), out.data() + 1, kBytes - 1u) != 0) ++wrong;
	}
	writer.join();
	other.join();
	std::printf("loads=%d wrong=%d\n", loads.load(), wrong.load());
	Check(loads > 0 && wrong == 0, "a restore racing with a drop returns whole pixels or nothing");
	Check(!shared.Valid() && !LoadTextureBackup(shared, out.data(), kBytes), "a dropped backup restores nothing");
}

void MeasureStore()
{
	LARGE_INTEGER freq{}, a{}, b{};
	QueryPerformanceFrequency(&freq);
	for (const size_t bytes : { size_t{ 8192 }, size_t{ 32768 }, size_t{ 131072 }, size_t{ 524288 }, size_t{ 2097152 } }) {
		const std::vector<uint8_t> pixels(bytes, 7u);
		std::vector<TextureBackup> all(64u * 1048576u / bytes);
		QueryPerformanceCounter(&a);
		for (auto &backup : all) StoreTextureBackup(backup, pixels.data(), bytes);
		QueryPerformanceCounter(&b);
		const double us = static_cast<double>(b.QuadPart - a.QuadPart) * 1e6 / static_cast<double>(freq.QuadPart);
		for (auto &backup : all) FreeTextureBackup(backup);
		std::printf("[PERF] bookkeeping %zu KB levels: %.1f us each, %.2f ms per MB\n", bytes / 1024u,
		            us / static_cast<double>(all.size()), us / 64000.0);
	}
}

void TestStorage()
{
	std::vector<uint8_t> in(200000u), out(in.size());
	for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<uint8_t>(i * 31u + (i >> 8));
	const size_t before = TextureBackupReservedBytes();
	bool ok = true;
	for (int i = 0; ok && i < 200; ++i) {
		TextureBackup b;
		ok = StoreTextureBackup(b, in.data(), in.size()) && LoadTextureBackup(b, out.data(), out.size()) && in == out;
		FreeTextureBackup(b);
		ok &= !b.Valid();
	}
	Check(ok, "store, load and free");
	Check(TextureBackupReservedBytes() - before <= 4u * 1024u * 1024u, "freed blocks are reused");

	// More chunks than cached views.
	TextureBackup many[40];
	for (size_t i = 0; i < 40u; ++i) {
		in[0] = static_cast<uint8_t>(i);
		ok &= StoreTextureBackup(many[i], in.data(), in.size());
	}
	for (size_t i = 0; i < 40u; ++i) ok &= LoadTextureBackup(many[i], out.data(), out.size()) && out[0] == i && out[199999] == in[199999];
	Check(ok, "blocks in different chunks stay apart");
	Check(!LoadTextureBackup(many[0], out.data(), out.size() - 1u), "a size mismatch is refused");
	for (auto &b : many) FreeTextureBackup(b);
	std::vector<uint8_t> big(5u * 1024u * 1024u);
	TextureBackup tooBig;
	Check(!StoreTextureBackup(tooBig, big.data(), big.size()) && !tooBig.Valid(), "levels over 4 MB are skipped");

	// PatchTextureBackup: partial sub-range writes preserve earlier slices and zero untouched bytes.
	TextureBackup patched;
	std::vector<uint8_t> partA(4096u, 0x3Au), partB(4096u, 0x7Cu), expect(12288u, 0u), got(12288u, 0xFFu);
	memcpy(expect.data(), partA.data(), partA.size());
	memcpy(expect.data() + 8192u, partB.data(), partB.size());
	Check(PatchTextureBackup(patched, 12288u, 0u, partA.data(), partA.size()) &&
	      PatchTextureBackup(patched, 12288u, 8192u, partB.data(), partB.size()) &&
	      LoadTextureBackup(patched, got.data(), got.size()) && got == expect,
	      "patch preserves earlier slices and zeroes untouched middle");
	Check(!PatchTextureBackup(patched, 12288u, 12000u, partA.data(), 1024u), "out-of-bounds patch is refused");
	FreeTextureBackup(patched);

	// Fault containment: inaccessible source/dest pages must fail cleanly without crashing or leaking blocks (#567423).
	if (void *badPage = VirtualAlloc(nullptr, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS)) {
		TextureBackup faultB;
		Check(!StoreTextureBackup(faultB, badPage, 4096u) && !faultB.Valid(),
		      "StoreTextureBackup contains unreadable source faults");
		Check(!PatchTextureBackup(faultB, 4096u, 0u, badPage, 4096u) && !faultB.Valid(),
		      "PatchTextureBackup contains unreadable source faults");
		Check(StoreTextureBackup(faultB, partA.data(), partA.size()) && faultB.Valid(),
		      "valid store succeeds after contained fault");
		Check(!LoadTextureBackup(faultB, badPage, partA.size()),
		      "LoadTextureBackup contains unwritable destination faults");
		Check(!PatchTextureBackup(faultB, static_cast<uint32_t>(partA.size()), 0u, badPage, partA.size()) && !faultB.Valid(),
		      "PatchTextureBackup drops reused backup cleanly on source fault");
		FreeTextureBackup(faultB);
		VirtualFree(badPage, 0u, MEM_RELEASE);
	}

	// Policy checks: RAM-scaled cap, dedicated buffer reserve, and 4-step sub-octave size classes.
	constexpr uint64_t kGiB = 1024ull * 1024ull * 1024ull;
	Check(ComputeTextureBackupMaxChunks(4u * kGiB, 8u * kGiB) == 192u, "4 GB RAM stays at 768 MB floor");
	Check(ComputeTextureBackupMaxChunks(8u * kGiB, 8u * kGiB) == 341u, "8 GB RAM scales to ~1364 MB");
	Check(ComputeTextureBackupMaxChunks(16u * kGiB, 16u * kGiB) == 512u, "16 GB RAM scales to 2048 MB cap");
	Check(ComputeTextureBackupMaxChunks(16u * kGiB, 2u * kGiB) == 256u, "pagefile availability caps chunks safely");
	Check(ComputeTextureBackupBufferReserve(512u) == 64u && ComputeTextureBackupBufferReserve(192u) == 48u,
	      "buffer reserve guarantees dedicated geometry chunks");
	uint32_t capA = 0u, capB = 0u;
	const uint32_t cls127 = QuantizeBackupClass(127u, capA), cls128 = QuantizeBackupClass(128u, capB);
	Check(cls127 == cls128 && capA == 128u && capB == 128u, "octave boundary maps 127 and 128 to same class");
	uint32_t cap4mA = 0u, cap4mB = 0u;
	Check(QuantizeBackupClass(4u * 1024u * 1024u - 1u, cap4mA) == QuantizeBackupClass(4u * 1024u * 1024u, cap4mB) &&
	      cap4mA == 4u * 1024u * 1024u && cap4mB == 4u * 1024u * 1024u, "4 MB ceiling maps cleanly to top class");
	uint32_t capNonPow2 = 0u;
	QuantizeBackupClass(131088u, capNonPow2);
	Check(capNonPow2 == 163840u, "sub-octave quantization avoids 2x power-of-two waste");

	// Tight packing + separate Buffer pool: mixed tiny + 512 KB blocks fit in one 4 MB chunk without alignment holes.
	const size_t beforePack = TextureBackupReservedBytes();
	std::vector<uint8_t> smallBlk(64u, 0x5Au), bigBlk(524288u, 0xA5u), gotBig(524288u, 0u);
	TextureBackup packSmall[6], packBig[6];
	bool packOk = true;
	for (int i = 0; i < 6; ++i) {
		packOk &= StoreTextureBackup(packSmall[i], smallBlk.data(), smallBlk.size(), TextureBackupKind::Buffer);
		packOk &= StoreTextureBackup(packBig[i], bigBlk.data(), bigBlk.size(), TextureBackupKind::Buffer);
	}
	for (int i = 0; i < 6; ++i)
		packOk &= LoadTextureBackup(packBig[i], gotBig.data(), gotBig.size()) && gotBig == bigBlk;
	Check(packOk && (TextureBackupReservedBytes() - beforePack) <= 4u * 1024u * 1024u,
	      "buffer pool packs mixed tiny and 512 KB blocks without alignment holes");
	for (int i = 0; i < 6; ++i) { FreeTextureBackup(packSmall[i]); FreeTextureBackup(packBig[i]); }

	// #469: Hot-view chunk affinity prevents MapViewOfFile/UnmapViewOfFile thrashing when free-list blocks
	// are interleaved across >3 chunks (simulating long streaming sessions on 8 GB laptops).
	{
		constexpr size_t kSlotBytes = 128u * 1024u; // 32 slots per 4 MB chunk
		constexpr size_t kNumChunks = 8u;
		constexpr size_t kPerChunk  = 32u;
		constexpr size_t kTotal     = kNumChunks * kPerChunk;
		std::vector<uint8_t> payload(kSlotBytes, 0x3Cu);
		std::vector<TextureBackup> slots(kTotal);
		bool okAlloc = true;
		for (size_t i = 0; i < kTotal; ++i)
			okAlloc &= StoreTextureBackup(slots[i], payload.data(), payload.size(), TextureBackupKind::Texture);
		// Interleave frees across all 8 chunks in round-robin order (worst case for a naive LIFO free-list).
		for (size_t s = 0; s < kPerChunk; ++s)
			for (size_t c = 0; c < kNumChunks; ++c)
				FreeTextureBackup(slots[c * kPerChunk + s]);
		const uint64_t mapsBefore = TextureBackupMapViewCount();
		for (size_t i = 0; i < kTotal; ++i)
			okAlloc &= StoreTextureBackup(slots[i], payload.data(), payload.size(), TextureBackupKind::Texture);
		const uint64_t mapsDelta = TextureBackupMapViewCount() - mapsBefore;
		std::printf("Hot-view affinity: %zu interleaved 128 KB saves needed %llu MapViewOfFile calls (naive ~256)\n",
		            kTotal, static_cast<unsigned long long>(mapsDelta));
		Check(okAlloc && mapsDelta <= kNumChunks + 2u,
		      "hot-view chunk affinity keeps interleaved saves inside mapped chunks (#469)");
		for (size_t i = 0; i < kTotal; ++i) FreeTextureBackup(slots[i]);
	}

	mc::g_cfg.textureBackup = false;
	Check(!TextureBackupEnabled(), "off by default");
	Check(AdapterNeedsTextureBackup(0x8086u, 128u), "128 MB Intel iGPUs start with it");
	Check(!AdapterNeedsTextureBackup(0x8086u, 8192u) && !AdapterNeedsTextureBackup(0x1002u, 128u) &&
	      !AdapterNeedsTextureBackup(0x10DEu, 3072u), "other adapters wait for a loss");
	Check(ShouldAutoEnableTextureBackup(0x1002u, 3072u, false, true),
	      "Amazing Online starts with pagefile backup on discrete GPUs (#319)");
	Check(ShouldAutoEnableTextureBackup(0x10DEu, 3072u, false, false, true),
	      "Arizona RP starts with pagefile backup on discrete GPUs (#524/#669132)");
	Check(ShouldAutoEnableTextureBackup(0x10DEu, 3072u, true, false),
	      "ExclusiveFullscreen starts with pagefile backup");
	Check(!ShouldAutoEnableTextureBackup(0x1002u, 3072u, false, false, false),
	      "non-Amazing/non-Arizona windowed discrete GPUs wait for VA pressure or device loss");
	EnableTextureBackup();
	Check(TextureBackupEnabled(), "a device loss turns it on");
}
}

int main()
{
	ID3D11Device *warp = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &warp, nullptr, &ctx))) return 2;
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Attach(Fixture{}, *dev, warp, cmd);

	TestFormat(*dev, warp, ctx, { D3DFMT_DXT1, 8u }, "DXT1");
	// Async backup path (TryTrimCpuBufIfTransient(false) -> off-SimThread pagefile write + gen invalidation, #469/#516784).
	{
		mc::g_cfg.textureBackup = true;
		const Case c{ D3DFMT_DXT1, 8u };
		D11Texture9 *asyncTex = Create(*dev, c, 77u);
		bool trimmed = asyncTex != nullptr;
		for (UINT level = 0; trimmed && level < kLevels; ++level) {
			IDirect3DSurface9 *surface = nullptr;
			if (FAILED(asyncTex->GetSurfaceLevel(level, &surface))) { trimmed = false; break; }
			auto *s = static_cast<D11Surface9 *>(surface);
			trimmed &= s->TryTrimCpuBufIfTransient(false) && s->CpuBuf().empty();
			surface->Release();
		}
		Check(trimmed, "async transient trim detaches CPU buffers immediately");
		Check(asyncTex && Lose(asyncTex, warp, ctx) && GpuHolds(warp, ctx, asyncTex->D3DTex(), c, 77u),
		      "device loss drains async backups and restores exact pixels (#469)");
		if (asyncTex) asyncTex->Release();

		// Stale async job whose surface was modified/dropped before completion must not resurrect old backup.
		D11Texture9 *dropTex = Create(*dev, c, 19u);
		if (dropTex) {
			IDirect3DSurface9 *surface = nullptr;
			if (SUCCEEDED(dropTex->GetSurfaceLevel(0, &surface))) {
				auto *s = static_cast<D11Surface9 *>(surface);
				Check(s->TryTrimCpuBufIfTransient(false), "queue async backup before drop");
				s->DropBackup();
				DrainTextureBackupAsync();
				Check(!s->Backup().Valid(), "DropBackup generation guard prevents stale async write");
				surface->Release();
			}
			dropTex->Release();
		}
		// Queue byte cap rejects oversized jobs cleanly.
		TextureBackup dummy{};
		std::atomic<uint32_t> dummyGen{ 0u };
		uint8_t tiny[64]{};
		AsyncTextureBackupJob capped{};
		capped.dst = &dummy; capped.gen = &dummyGen; capped.expectedGen = 0u;
		capped.data = tiny; capped.bytes = sizeof(tiny);
		Check(!QueueTextureBackupAsync(capped, 16u), "async backup queue enforces maxQueueBytes cap");
		// #469/#520081: Soft VA pressure (450-550 MB free on Arizona) must keep MapTextureReserve alive
		// and allow a 64 MiB async backup queue, while critical VA (<260 MB) disables both safely.
		Check(!MapTextureReserve::ShouldDisableForVa(true, 479u, 260u),
		      "soft VA trim (479 MB) keeps MapTextureReserve alive (#520081)");
		Check(MapTextureReserve::ShouldDisableForVa(true, 220u, 260u),
		      "critical VA trim (<260 MB) disables MapTextureReserve");
		Check(!MapTextureReserve::ShouldDisableForVa(false, 220u, 260u),
		      "no trim flag never disables MapTextureReserve");
		// #497: UMA iGPUs (vram <= 512 MB, shared >= 2048 MB) share the 450 MB VA pause threshold so
		// MapTextureReserve drains its 128 MB UMA reserve before 32-bit VA plunges below 260 MB.
		const uint32_t umaPauseMb = ComputeTexArrayPoolPauseThresholdMb(128u, 3967u, 260u);
		Check(MapTextureReserve::ShouldDisableForVa(true, 310u, umaPauseMb),
		      "UMA 310 MB VA trim drains MapTextureReserve below 450 MB (#497)");
		Check(!MapTextureReserve::ShouldDisableForVa(true, 479u, umaPauseMb),
		      "UMA 479 MB VA trim keeps MapTextureReserve alive");
		Check(!MapTextureReserve::ShouldResumeForVa(513u, umaPauseMb) &&
		      MapTextureReserve::ShouldResumeForVa(514u, umaPauseMb),
		      "UMA MapTextureReserve resumes with 64 MB hysteresis at 514 MB (#497)");
		Check(ComputeAsyncBackupQueueBudget(479u, 260u) == 64u * 1024u * 1024u &&
		      ComputeAsyncBackupQueueBudget(320u, 260u) == 16u * 1024u * 1024u &&
		      ComputeAsyncBackupQueueBudget(220u, 260u) == 0u,
		      "async backup queue scales safely across healthy/tight/critical VA (#520081)");

		// #469/#517792: Dekker race between async worker publishing a backup and SimThread DropBackup().
		{
			constexpr size_t kIter = 256u;
			std::vector<uint8_t> payload(65536u, 0xABu);
			std::vector<TextureBackup> slots(kIter);
			std::vector<std::atomic<uint32_t>> gens(kIter);
			for (size_t i = 0; i < kIter; ++i) gens[i].store(1u, std::memory_order_relaxed);
			for (size_t i = 0; i < kIter; ++i) {
				AsyncTextureBackupJob j{};
				j.dst = &slots[i];
				j.gen = &gens[i];
				j.expectedGen = 1u;
				j.data = payload.data();
				j.bytes = payload.size();
				QueueTextureBackupAsync(j, 32u * 1024u * 1024u);
			}
			// Drop all slots concurrently while the worker is actively mapping and memcpy-ing.
			for (size_t i = 0; i < kIter; ++i) {
				gens[i].fetch_add(1u, std::memory_order_seq_cst);
				FreeTextureBackup(slots[i]);
			}
			DrainTextureBackupAsync();
			size_t survived = 0u;
			for (size_t i = 0; i < kIter; ++i)
				if (slots[i].Valid()) ++survived;
			Check(survived == 0u, "Dekker gen + ValidAtomic prevents stale async backups under concurrent drops (#517792)");
		}

		// #469/#517792: Unlocked pagefile memcpy + ValidAtomic fast-path keep FreeTextureBackup non-blocking
		// while the async worker streams heavy 512 KB backups.
		{
			constexpr size_t kHeavy = 48u;
			std::vector<uint8_t> bigPayload(512u * 1024u, 0x5Cu);
			std::vector<TextureBackup> heavy(kHeavy);
			std::vector<std::atomic<uint32_t>> hGens(kHeavy);
			for (size_t i = 0; i < kHeavy; ++i) hGens[i].store(1u, std::memory_order_relaxed);
			for (size_t i = 0; i < kHeavy; ++i) {
				AsyncTextureBackupJob j{};
				j.dst = &heavy[i];
				j.gen = &hGens[i];
				j.expectedGen = 1u;
				j.data = bigPayload.data();
				j.bytes = bigPayload.size();
				QueueTextureBackupAsync(j, 32u * 1024u * 1024u);
			}
			TextureBackup emptyB{};
			LARGE_INTEGER freq{}, t0{}, t1{};
			QueryPerformanceFrequency(&freq);
			QueryPerformanceCounter(&t0);
			for (int i = 0; i < 10000; ++i) FreeTextureBackup(emptyB);
			QueryPerformanceCounter(&t1);
			const double emptyMs = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
			DrainTextureBackupAsync();
			for (size_t i = 0; i < kHeavy; ++i) FreeTextureBackup(heavy[i]);
			std::printf("Empty FreeTextureBackup x10000 under async load: %.3f ms\n", emptyMs);
			Check(emptyMs < 50.0, "empty FreeTextureBackup does not stall on g_lock while async worker copies (#517792)");
		}
		mc::g_cfg.textureBackup = false;
	}
	TestStorage();
	TestRace();
	MeasureStore();
	ShutdownTextureBackupAsync();

	cmd->ReleaseRetained();
	Attach(Fixture{}, *dev, nullptr, nullptr);
	delete cmd;
	dev->Release();
	ctx->Release();
	warp->Release();
	std::printf("texture_backup failures=%d\n", g_failures);
	return g_failures != 0;
}
