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
#include "core/debug_cpu_profiler.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"
#include "gfx/world2d_reproj.h"
#include <algorithm>
#include <new>
#include <cstdio>
#include <thread>
#include "gfx/d3d11_device9.h"
using namespace mc::gfx;

// Inspect private CPU state using an explicit instantiation, without changing production headers.
template<class Tag, auto member> struct Access {
	Access() { Tag::value=member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag,member> Access<Tag,member>::inst{};
struct Cur { inline static FrameCmdBuffer *ProxyD3D11Device9::*value{}; };
static void (*Drain)(ProxyD3D11Device9 *);
template<auto method> struct DrainAccess {
	DrainAccess() { Drain = [](ProxyD3D11Device9 *dev) { (dev->*method)(); }; }
	static DrainAccess inst;
};
template<auto method> DrainAccess<method> DrainAccess<method>::inst{};
template struct DrainAccess<&ProxyD3D11Device9::DrainAsyncUploads>;
template struct Access<Cur, &ProxyD3D11Device9::m_curCmd>;
struct CmdSize { inline static size_t FrameCmdBuffer::*value{}; };
struct CmdCap { inline static size_t FrameCmdBuffer::*value{}; };
struct Discard { inline static void (ProxyD3D11Device9::*value)(){}; };
struct Refs { inline static DualRefCount D11Surface9::*value{}; };
struct Presenter { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct StaticContext { inline static ID3D11DeviceContext *D3D11Presenter::*value{}; };
struct StaticThread { inline static HANDLE D3D11Presenter::*value{}; };
struct StaticWake { inline static HANDLE D3D11Presenter::*value{}; };
struct StaticSyncDone { inline static HANDLE D3D11Presenter::*value{}; };
struct StaticSync { inline static D3D11Presenter::SyncTaskFn D3D11Presenter::*value{}; };
struct DrainStatic { inline static void (D3D11Presenter::*value)(int64_t, bool){}; };
template struct Access<CmdSize, &FrameCmdBuffer::m_cmdBytes>;
template struct Access<CmdCap, &FrameCmdBuffer::m_cmdCap>;
template struct Access<Discard, &ProxyD3D11Device9::DiscardAsyncUploads>;
template struct Access<Refs, &D11Surface9::m_refs>;
template struct Access<Presenter, &ProxyD3D11Device9::m_presenter>;
template struct Access<StaticContext, &D3D11Presenter::m_ctx>;
template struct Access<StaticThread, &D3D11Presenter::m_thread>;
template struct Access<StaticWake, &D3D11Presenter::m_evWake>;
template struct Access<StaticSyncDone, &D3D11Presenter::m_evSyncDone>;
template struct Access<StaticSync, &D3D11Presenter::m_syncFn>;
template struct Access<DrainStatic, &D3D11Presenter::DrainStaticTexUploads>;

static int failures;
static void Check(bool ok, const char *why)
{
	if (!ok) { ++failures; std::printf("FAIL %s\n", why); }
}
#pragma comment(lib, "winhttp.lib")

struct Context { inline static ID3D11DeviceContext *D3D11Executor::*value{}; };
struct Upload { inline static void (D3D11Executor::*value)(const CmdUploadTex2D &, const uint8_t *){}; };
template struct Access<Context, &D3D11Executor::m_ctx>;
template struct Access<Upload, &D3D11Executor::UploadTex2DZeroStall>;

static void TestReadback(const CmdUploadTex2D &op, const uint8_t *src, const std::vector<uint8_t> &data)
{
	ID3D11Device *gpu = nullptr;
	op.tex->GetDevice(&gpu);
	ID3D11DeviceContext *ctx = nullptr;
	gpu->GetImmediateContext(&ctx);
	D3D11_TEXTURE2D_DESC t{};
	op.tex->GetDesc(&t);
	t.Usage = D3D11_USAGE_STAGING;
	t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	t.BindFlags = 0;
	ID3D11Texture2D *staging = nullptr;
	if (SUCCEEDED(gpu->CreateTexture2D(&t, nullptr, &staging))) {
		const UINT block = (op.isBlockCompressed & 1u) ? 4u : 1u;
		const UINT unit = (op.rowPitch * block) / op.w;
		const UINT pitch = (t.Width >> op.subres) / block * unit;
		const UINT rows = (t.Height >> op.subres) / block;
		std::vector<uint8_t> image(pitch * rows, 0xAD);
		ctx->UpdateSubresource(op.tex, op.subres, nullptr, image.data(), pitch, 0);
		for (UINT y = 0; y < op.h / block; ++y)
			memcpy(image.data() + (y + op.y / block) * pitch + op.x / block * unit,
			       data.data() + y * op.rowPitch, op.rowPitch);

		// Guard the source tail even when testing a driver call that ignores the subrectangle.
		std::vector<uint8_t> padded(pitch * rows, 0);
		memcpy(padded.data(), src, data.size());
		auto *exec = new D3D11Executor;
		exec->*Context::value = ctx;
		(exec->*Upload::value)(op, padded.data());
		delete exec;
		ctx->CopyResource(staging, op.tex);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		if (SUCCEEDED(ctx->Map(staging, op.subres, D3D11_MAP_READ, 0, &mapped))) {
			bool match = true;
			for (UINT y = 0; y < rows; ++y)
				match &= !memcmp(image.data() + y * pitch, static_cast<const uint8_t *>(mapped.pData) + y * mapped.RowPitch, pitch);
			Check(match, block == 4 ? "WARP BC blocks and border" : "WARP pixels and border");
			ctx->Unmap(staging, op.subres);
		} else Check(false, "WARP map");
		staging->Release();
	} else Check(false, "WARP staging");
	ctx->Release();
	gpu->Release();
}

static void TestUpload(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd, ID3D11Texture2D *tex,
                       D3DFORMAT fmt, UINT mip, UINT inset, UINT pitch, bool bc)
{
	D3DSURFACE_DESC d{};
	d.Width = d.Height = 64u >> mip;
	d.Format = fmt;
	d.Usage = D3DUSAGE_DYNAMIC;
	auto *s = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, mip, d, false);
	const UINT w = d.Width - inset, h = d.Height - inset;
	const UINT bytes = pitch * (bc ? (h + 3u) / 4u : h);
	std::vector<uint8_t> data(bytes);
	for (UINT i = 0; i < bytes; ++i) data[i] = static_cast<uint8_t>(i + i / pitch);
	auto record = [&] { dev->RecordUploadTex2D(s, tex, mip, inset, inset, w, h, data.data(), pitch, bc); };
	for (int i = 0; i < 2; ++i) {
		cmd->Reset(i + 1);
		if (!i) record();
		else {
			std::thread worker(record);
			worker.join();
			Drain(dev);
		}
		if (cmd->CmdBytes() != sizeof(CmdHeader) + sizeof(CmdUploadTex2D)) { Check(false, "missing upload"); break; }
		CmdHeader header{};
		memcpy(&header, cmd->CmdData(), sizeof(header));
		CmdUploadTex2D op{};
		memcpy(&op, cmd->CmdData() + sizeof(header), sizeof(op));
		const UINT flags = (bc ? 1u : 0u) | (inset ? 0u : 2u) | (fmt == D3DFMT_A8R8G8B8 ? 4u : 0u);
		Check(header.op == CmdOp::UploadTex2D && op.isBlockCompressed == flags, "upload flags");
		Check(op.subres == mip && op.w == w && op.h == h && op.rowPitch == pitch, "upload layout");
		const bool intact = cmd->ArenaBytes() == bytes && op.arenaOff == 0 && !memcmp(data.data(), cmd->ArenaPtr(0), bytes);
		Check(intact, "upload bytes");
		if (intact && op.tex == tex && op.subres == mip && op.x == inset && op.y == inset &&
		    op.w == w && op.h == h && op.rowPitch == pitch && op.isBlockCompressed == flags)
			TestReadback(op, cmd->ArenaPtr(0), data);
		else Check(false, "invalid readback command");
	}
	cmd->Reset(3);
	s->Release();
}

static void TestLargeUpload(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd, ID3D11Device *warp)
{
	D3D11_TEXTURE2D_DESC t{};
	t.Width = t.Height = 128;
	t.MipLevels = t.ArraySize = t.SampleDesc.Count = 1;
	t.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	ID3D11Texture2D *tex = nullptr;
	if (FAILED(warp->CreateTexture2D(&t, nullptr, &tex))) { Check(false, "large test texture"); return; }
	D3DSURFACE_DESC d{};
	d.Width = d.Height = t.Width;
	d.Format = D3DFMT_A8R8G8B8;
	d.Usage = D3DUSAGE_DYNAMIC;
	auto *s = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, d, false);
	std::vector<uint8_t> data(65536, 0x37);
	cmd->Reset(10);
	std::thread worker([&] { dev->RecordUploadTex2D(s, tex, 0, 0, 0, 128, 128, data.data(), 512, false); });
	worker.join();
	memset(data.data(), 0, data.size());
	Drain(dev);
	if (cmd->CmdBytes() == sizeof(CmdHeader) + sizeof(CmdUploadTex2D)) {
		CmdUploadTex2D op{};
		memcpy(&op, cmd->CmdData() + sizeof(CmdHeader), sizeof(op));
		Check(!cmd->ArenaBytes() && op.extData && op.extData[0] == 0x37 && op.extData[65535] == 0x37,
		      "command retains queued storage after producer returns");
	} else Check(false, "large upload missing");
	cmd->Reset(11);
	uint8_t *frames[2]{};
	std::thread producer([&] {
		for (int i = 0; i < 2; ++i) {
			D3DLOCKED_RECT lr{};
			if (FAILED(s->LockRect(&lr, nullptr, D3DLOCK_DISCARD)) || lr.Pitch != 512) return;
			frames[i] = static_cast<uint8_t *>(lr.pBits);
			memset(lr.pBits, 0x31 + i, 65536);
			if (FAILED(s->UnlockRect())) return;
		}
	});
	producer.join();
	Check(s->CpuBuf().isShared() && frames[0] != frames[1], "worker discard must retain the locked buffer without a second copy");
	Drain(dev);
	constexpr size_t stride = sizeof(CmdHeader) + sizeof(CmdUploadTex2D);
	if (cmd->CmdBytes() == 2 * stride) {
		for (int i = 0; i < 2; ++i) {
			CmdUploadTex2D op{};
			memcpy(&op, cmd->CmdData() + i * stride + sizeof(CmdHeader), sizeof(op));
			Check(op.extData && op.extData == frames[i], "discard payload was copied");
			if (!op.extData) continue;
			std::fill(data.begin(), data.end(), static_cast<uint8_t>(0x31 + i));
			Check(!memcmp(op.extData, data.data(), data.size()), "discard overwrote previous frame");
			TestReadback(op, op.extData, data);
		}
	} else Check(false, "expected two worker discards");
	cmd->Reset(12);
	Check(!s->CpuBuf().isShared(), "frame retirement leaked a worker reference");
	s->Release();
	tex->Release();
}

// Fail only the calling thread's next non-throwing byte array allocation.
static thread_local bool g_failArray = false;
void *operator new[](size_t n, const std::nothrow_t &) noexcept
{
	if (!g_failArray) return ::operator new(n, std::nothrow);
	g_failArray = false;
	return nullptr;
}

static const uint8_t *Payload(const FrameCmdBuffer &cmd, size_t index)
{
	constexpr size_t stride = sizeof(CmdHeader) + sizeof(CmdUploadTex2D);
	if (index >= cmd.CmdBytes() / stride) return nullptr;
	CmdUploadTex2D op{};
	memcpy(&op, cmd.CmdData() + index * stride + sizeof(CmdHeader), sizeof(op));
	return op.extData ? op.extData : cmd.ArenaPtr(op.arenaOff);
}

static void TestRetry(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd, ID3D11Texture2D *tex)
{
	constexpr uint32_t expected[]{ 0x57575757u, 0x57575757u, 0xffff0000u, 0xffab4523u, 0xff2345abu };
	for (unsigned mode = 0; mode < _countof(expected); ++mode) {
		D3DSURFACE_DESC d{};
		d.Width = d.Height = 64;
		d.Format = mode == 2 ? D3DFMT_R5G6B5 : mode == 4 ? D3DFMT_X8B8G8R8 : D3DFMT_A8R8G8B8;
		d.Usage = D3DUSAGE_DYNAMIC;
		auto *surf = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, d, mode == 2);
		const RECT r{ 2, 2, 12, 18 };
		HDC dc{};
		DIBSECTION dib{};
		if (mode >= 3) {
			if (FAILED(surf->GetDC(&dc)) || !GetObject(GetCurrentObject(dc, OBJ_BITMAP), sizeof(dib), &dib) || !dib.dsBm.bmBits) {
				Check(false, "test DIB");
				surf->Release();
				continue;
			}
			std::fill_n(static_cast<uint32_t *>(dib.dsBm.bmBits), 64 * 64, 0xffab4523u);
		}
		for (unsigned i = 0; i < 2; ++i) {
			cmd->Reset(20 + mode * 2 + i);
			HRESULT result = E_FAIL;
			bool triggered = false;
			std::thread worker([&] {
				if (mode < 3) {
					D3DLOCKED_RECT mapped{};
					if (FAILED(surf->LockRect(&mapped, mode == 1 ? &r : nullptr, 0)) || !mapped.pBits) return;
					if (mode == 2) std::fill_n(static_cast<uint16_t *>(mapped.pBits), 64, static_cast<uint16_t>(0xf800u));
					else memset(mapped.pBits, 0x57, mode == 1 ? 40u : 128u);
				}
				g_failArray = i == 0;
				result = mode < 3 ? surf->UnlockRect() : surf->ReleaseDC(dc);
				triggered = !g_failArray;
			});
			worker.join();
			Drain(dev);
			if (!i) {
				Check(triggered && result == E_OUTOFMEMORY && !surf->WasUploadedOnce() && !cmd->CmdBytes(),
				      "failed queue allocation must not commit surface");
				if (mode >= 3) Check(*static_cast<uint32_t *>(dib.dsBm.bmBits) == 0xffab4523u, "GDI channels preserved");
			} else {
				const auto *bytes = Payload(*cmd, 0);
				Check(SUCCEEDED(result) && surf->WasUploadedOnce() && bytes && !memcmp(bytes, &expected[mode], 4),
				      "retry sends expected colors");
			}
		}
		cmd->Reset(31);
		surf->Release();
	}
}

static void FailRecording(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd)
{
	// Exhaust the checked size arithmetic without reserving the address space of an x86 process.
	const size_t oldCap = cmd->*CmdCap::value;
	cmd->*CmdSize::value = cmd->*CmdCap::value = SIZE_MAX;
	Drain(dev);
	cmd->*CmdSize::value = 0;
	cmd->*CmdCap::value = oldCap;
	Check(!cmd->CanReplay(), "failed recording prohibits replay");
	Drain(dev);
	Check(!cmd->CmdBytes(), "no retry into the failed slot");
}

static HRESULT WriteSurface(D11Surface9 *surf, uint8_t value)
{
	D3DLOCKED_RECT lr{};
	if (FAILED(surf->LockRect(&lr, nullptr, 0)) || !lr.pBits) return E_FAIL;
	memset(lr.pBits, value, static_cast<size_t>(lr.Pitch) * surf->Desc().Height);
	return surf->UnlockRect();
}

static void TestStaticRelock(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd, ID3D11Device *warp,
                             ID3D11Texture2D *tex, bool failDetach)
{
	D3D11_TEXTURE2D_DESC td{};
	tex->GetDesc(&td);
	ID3D11Texture2D *otherTex = nullptr;
	if (FAILED(warp->CreateTexture2D(&td, nullptr, &otherTex))) { Check(false, "unrelated static texture"); return; }
	const HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	const HANDLE syncDone = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	const HANDLE start = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!wake || !syncDone || !start) {
		if (wake) CloseHandle(wake);
		if (syncDone) CloseHandle(syncDone);
		if (start) CloseHandle(start);
		otherTex->Release();
		Check(false, "static upload events");
		return;
	}
	ID3D11DeviceContext *ctx = nullptr;
	warp->GetImmediateContext(&ctx);
	auto &presenter = dev->*Presenter::value;
	presenter.*StaticContext::value = ctx;
	presenter.*StaticWake::value = wake;
	presenter.*StaticSyncDone::value = syncDone;
	std::thread render([&] {
		WaitForSingleObject(start, INFINITE);
		WaitForSingleObject(wake, INFINITE);
		(presenter.*DrainStatic::value)(0, false);
		if (const auto task = presenter.*StaticSync::value) task(nullptr, warp, ctx);
		SetEvent(syncDone);
	});
	presenter.*StaticThread::value = render.native_handle();
	D3DSURFACE_DESC d{};
	d.Width = td.Width;
	d.Height = td.Height;
	d.Format = D3DFMT_A8R8G8B8;
	d.Pool = D3DPOOL_MANAGED;
	auto *surf = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, d, false);
	auto *other = new D11Surface9(dev, nullptr, otherTex, nullptr, nullptr, nullptr, 0, d, false);
	cmd->Reset(60);
	Check(SUCCEEDED(WriteSurface(surf, 0x11)) && SUCCEEDED(WriteSurface(other, 0x22)), "queue two static uploads");
	Check(surf->HasInflightUploads() && other->HasInflightUploads(), "both static uploads share CPU storage");
	const auto *original = surf->CpuBuf().data();
	auto *queued = failDetach ? nullptr : surf->CpuBuf().retainShare();
	ResetEvent(wake);
	SetEvent(start);

	const RECT rect{ 1, 1, 2, 2 };
	D3DLOCKED_RECT lr{};
	if (failDetach) RawByteBufTrim();
	g_failArray = failDetach;
	const bool locked = SUCCEEDED(surf->LockRect(&lr, &rect, 0)) && lr.pBits;
	Check(!g_failArray, "copy-on-write allocation failure was injected");
	g_failArray = false;
	Check(locked, "relock a managed CPU-backed texture");
	if (failDetach) {
		Check(!surf->HasInflightUploads() && !other->HasInflightUploads() && surf->CpuBuf().data() == original,
		      "failed detach retires both uploads and reuses the now-exclusive CPU storage");
	} else {
		Check(surf->HasInflightUploads() && other->HasInflightUploads(), "CPU relock must leave both queued uploads pending");
	}
	if (locked) {
		std::memset(lr.pBits, 0x33, 4);
		if (!failDetach)
			Check(queued && queued->ptr[static_cast<size_t>(lr.Pitch) + 4] == 0x11, "relock must preserve the queued snapshot");
		Check(SUCCEEDED(surf->UnlockRect()), "record the new dirty rectangle");
		const auto *bytes = Payload(*cmd, 0);
		Check(bytes && bytes[0] == 0x33, "new pixels are recorded independently of the initial upload");
	}
	SetEvent(wake);
	render.join();
	Check(!surf->HasInflightUploads() && !other->HasInflightUploads(), "both snapshots retire on the render thread");
	if (const auto *bytes = Payload(*cmd, 0)) {
		CmdUploadTex2D update{};
		memcpy(&update, cmd->CmdData() + sizeof(CmdHeader), sizeof(update));
		auto *exec = new D3D11Executor;
		exec->*Context::value = ctx;
		(exec->*Upload::value)(update, bytes);
		delete exec;
		td.Usage = D3D11_USAGE_STAGING;
		td.BindFlags = 0;
		td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ID3D11Texture2D *staging = nullptr;
		if (SUCCEEDED(warp->CreateTexture2D(&td, nullptr, &staging))) {
			ctx->CopyResource(staging, tex);
			D3D11_MAPPED_SUBRESOURCE pixels{};
			if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &pixels))) {
				const auto *image = static_cast<const uint8_t *>(pixels.pData);
				Check(image[0] == 0x11 && image[pixels.RowPitch + 4] == 0x33 && image[pixels.RowPitch + 8] == 0x11,
				      "WARP keeps the initial upload around the newer dirty rectangle");
				ctx->Unmap(staging, 0);
			} else Check(false, "map static relock pixels");
			staging->Release();
		} else Check(false, "create static relock staging texture");
	}
	presenter.*StaticSync::value = nullptr;
	presenter.*StaticThread::value = nullptr;
	presenter.*StaticWake::value = nullptr;
	presenter.*StaticSyncDone::value = nullptr;
	presenter.*StaticContext::value = nullptr;
	CloseHandle(start);
	CloseHandle(syncDone);
	CloseHandle(wake);
	ctx->Release();
	if (queued) queued->Release();
	cmd->Reset(61);
	surf->Release();
	other->Release();
	otherTex->Release();
}

struct SyncUser { inline static void *D3D11Presenter::*value{}; };
struct Uploaded { inline static bool D11Surface9::*value{}; };
template struct Access<SyncUser, &D3D11Presenter::m_syncUser>;
template struct Access<Uploaded, &D11Surface9::m_uploadedOnce>;

static void TestReadbackFailure(ProxyD3D11Device9 *dev, ID3D11Device *warp)
{
	D3D11_TEXTURE2D_DESC td{512, 512, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, 0, 0, 0};
	std::vector<uint32_t> image(td.Width * td.Height, 0xff3485a6u);
	D3D11_SUBRESOURCE_DATA data{image.data(), td.Width * 4, 0};
	ID3D11Texture2D *tex = nullptr;
	if (FAILED(warp->CreateTexture2D(&td, &data, &tex))) {
		Check(false, "create readback texture");
		return;
	}
	D3DSURFACE_DESC desc{D3DFMT_A8R8G8B8, D3DRTYPE_SURFACE, 0, D3DPOOL_SYSTEMMEM, D3DMULTISAMPLE_NONE, 0, td.Width, td.Height};
	for (bool cached : {false, true}) {
		auto *surface = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, desc, false);
		if (cached && surface->EnsureCpuBuf())
			memset(surface->CpuBuf().data(), 0x5a, surface->CpuBuf().size());
		surface->MarkGpuWritten();
		for (DWORD flags : {DWORD(D3DLOCK_READONLY), 0ul}) {
			D3DLOCKED_RECT lr{1, image.data()};
			Check(FAILED(surface->LockRect(&lr, nullptr, flags)) && !lr.pBits && !lr.Pitch,
			      "missing render worker must not expose stale or zero pixels");
			Check(surface->IsGpuWritten(), "readback failure leaves GPU authoritative");
		}
		surface->Release();
	}

	// A newly allocated CPU copy must not make an evicted texture look resident after a failed restore.
	desc.Pool = D3DPOOL_MANAGED;
	auto *surface = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, desc, false);
	surface->*Uploaded::value = true;
	D3DLOCKED_RECT lr{};
	const RECT rect{3, 5, 4, 6};
	Check(FAILED(surface->LockRect(&lr, &rect, 0)) && !lr.pBits && surface->CpuBuf().empty(),
	      "failed partial restore remains evicted");
	auto &p = dev->*Presenter::value;
	HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (wake && done) {
		p.*StaticWake::value = wake;
		p.*StaticSyncDone::value = done;
		ID3D11DeviceContext *ctx = nullptr;
		warp->GetImmediateContext(&ctx);
		std::thread worker([&] {
			WaitForSingleObject(wake, INFINITE);
			if (auto fn = p.*StaticSync::value) fn(p.*SyncUser::value, warp, ctx);
			SetEvent(done);
		});
		p.*StaticThread::value = worker.native_handle();
		const HRESULT hr = surface->LockRect(&lr, nullptr, D3DLOCK_READONLY);
		SetEvent(wake);
		worker.join();
		Check(SUCCEEDED(hr) && lr.pBits && lr.Pitch == 2048 &&
		      !memcmp(lr.pBits, image.data(), image.size() * sizeof(uint32_t)), "retry restores real WARP pixels");
		if (SUCCEEDED(hr)) surface->UnlockRect();
		p.*StaticThread::value = nullptr;
		p.*StaticWake::value = nullptr;
		p.*StaticSyncDone::value = nullptr;
		p.*StaticSync::value = nullptr;
		p.*SyncUser::value = nullptr;
		ctx->Release();
	} else Check(false, "create readback events");
	if (wake) CloseHandle(wake);
	if (done) CloseHandle(done);
	surface->Release();
	tex->Release();
}


static void TestSequence(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd, ID3D11Texture2D *tex)
{
	D3DSURFACE_DESC d{};
	d.Width = d.Height = 64;
	d.Format = D3DFMT_A8R8G8B8;
	d.Usage = D3DUSAGE_DYNAMIC;
	auto *surf = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, d, false);
	cmd->Reset(35);
	Check(cmd->AllocArena(nullptr, 129u * 1024u * 1024u) == FrameCmdBuffer::kInvalidArenaOff, "unrelated arena failure");
	Check(SUCCEEDED(WriteSurface(surf, 0x34)) && cmd->CmdBytes() && !cmd->CanReplay(), "independent upload succeeds");
	for (unsigned mode = 0; mode < 3; ++mode) {
		cmd->Reset(40 + mode * 2);
		HRESULT first{}, second{}, third{};
		std::thread producer([&] { first = WriteSurface(surf, 0x11); second = WriteSurface(surf, 0x22); });
		producer.join();
		if (mode) {
			FailRecording(dev, cmd);
			cmd->Reset(41 + mode * 2);
		}
		if (mode == 2) {
			std::thread next([&] { third = WriteSurface(surf, 0x33); });
			next.join();
		} else third = WriteSurface(surf, 0x33);
		Check(SUCCEEDED(first) && SUCCEEDED(second) && SUCCEEDED(third), "three updates accepted");
		Drain(dev);
		Check(cmd->CmdBytes() == 3 * (sizeof(CmdHeader) + sizeof(CmdUploadTex2D)), "three updates recorded");
		for (unsigned i = 0; i < 3; ++i) {
			const auto *bytes = Payload(*cmd, i);
			Check(bytes && *bytes == 0x11u * (i + 1), "older worker updates must precede newer writes");
		}
		cmd->Reset(50);
		Drain(dev);
		Check(!cmd->CmdBytes(), "no duplicate updates");
	}
	surf->Release();
}

static void TestPressure(ProxyD3D11Device9 *dev, FrameCmdBuffer *cmd, ID3D11Device *warp)
{
	D3D11_TEXTURE2D_DESC t{};
	t.Width = t.Height = 512;
	t.MipLevels = t.ArraySize = t.SampleDesc.Count = 1;
	t.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	ID3D11Texture2D *tex = nullptr;
	if (FAILED(warp->CreateTexture2D(&t, nullptr, &tex))) { Check(false, "pressure texture"); return; }
	D3DSURFACE_DESC d{};
	d.Width = d.Height = t.Width;
	d.Format = D3DFMT_A8R8G8B8;
	d.Usage = D3DUSAGE_DYNAMIC;
	auto *surf = new D11Surface9(dev, nullptr, tex, nullptr, nullptr, nullptr, 0, d, false);
	const auto initial = (surf->*Refs::value).total;
	for (unsigned round = 0; round < 2; ++round) {
		cmd->Reset(100 + round * 2);
		HRESULT hr{};
		std::thread first([&] { hr = WriteSurface(surf, 0x11); });
		first.join();
		Check(SUCCEEDED(hr), "first queued texture");
		FailRecording(dev, cmd);
		unsigned accepted = 0, rejected = 0;
		std::thread producer([&] {
			for (unsigned i = 0; i < 48; ++i) {
				const auto result = WriteSurface(surf, static_cast<uint8_t>(0x20 + i));
				if (SUCCEEDED(result)) ++accepted;
				else if (result == E_OUTOFMEMORY) ++rejected;
			}
		});
		producer.join();
		cmd->Reset(101 + round * 2);
		const auto held = (surf->*Refs::value).total - initial;
		Check(accepted && accepted <= 32 && accepted + rejected == 48, "bounded texture backlog during failure");
		Check(held == static_cast<LONG>(accepted + 1), "no reference retained for refused uploads");
		if (!round) {
			Drain(dev);
			const size_t stride = sizeof(CmdHeader) + sizeof(CmdUploadTex2D);
			Check(cmd->CmdBytes() == (accepted + 1) * stride, "all accepted textures restored");
			for (unsigned i = 0; i <= accepted; ++i) {
				const auto *bytes = Payload(*cmd, i);
				if (!bytes || *bytes != (i ? 0x20 + i - 1 : 0x11)) {
					Check(false, "backlog order and data");
					break;
				}
			}
		} else {
			(dev->*Discard::value)();
			(dev->*Discard::value)();
		}
		cmd->Reset(200 + round);
		Check((surf->*Refs::value).total == initial, "recovery or discard releases references");
		std::thread restored([&] { hr = WriteSurface(surf, 0x99); });
		restored.join();
		Drain(dev);
		Check(SUCCEEDED(hr) && cmd->CmdBytes(), "recording resumes");
		cmd->Reset(300 + round);
		Check((surf->*Refs::value).total == initial, "no leaked references after resume");
	}
	surf->Release();
	tex->Release();
}

int main()
{
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 2;
	D3D11_TEXTURE2D_DESC t{};
	t.Width = t.Height = 64;
	t.MipLevels = 3;
	t.ArraySize = t.SampleDesc.Count = 1;
	t.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	t.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	ID3D11Texture2D *tex = nullptr;
	if (FAILED(warp->CreateTexture2D(&t, nullptr, &tex))) return 2;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, D3DCREATE_MULTITHREADED);
	auto *cmd = new FrameCmdBuffer;
	dev->*Cur::value = cmd;
	TestReadbackFailure(dev, warp);
	TestUpload(dev, cmd, tex, D3DFMT_A8R8G8B8, 0, 0, 256, false);
	TestUpload(dev, cmd, tex, D3DFMT_A8R8G8B8, 1, 4, 112, false);
	TestUpload(dev, cmd, tex, D3DFMT_X8R8G8B8, 0, 0, 256, false);
	for (bool bc1 : { true, false }) {
		t.Format = bc1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC3_UNORM;
		ID3D11Texture2D *compressed = nullptr;
		if (FAILED(warp->CreateTexture2D(&t, nullptr, &compressed))) { Check(false, "BC texture"); continue; }
		const auto format = bc1 ? D3DFMT_DXT1 : D3DFMT_DXT5;
		TestUpload(dev, cmd, compressed, format, 0, 0, bc1 ? 128u : 256u, true);
		TestUpload(dev, cmd, compressed, format, 1, 4, bc1 ? 56u : 112u, true);
		compressed->Release();
	}
	TestLargeUpload(dev, cmd, warp);
	TestRetry(dev, cmd, tex);
	TestSequence(dev, cmd, tex);
	TestPressure(dev, cmd, warp);
	TestStaticRelock(dev, cmd, warp, tex, false);
	TestStaticRelock(dev, cmd, warp, tex, true);
	dev->*Cur::value = nullptr;
	delete cmd;
	dev->Release();
	tex->Release();
	warp->Release();
	std::printf("Async textures: %d failures\n", failures);
	return failures != 0;
}
