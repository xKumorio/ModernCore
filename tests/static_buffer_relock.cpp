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
#include "core/config.h"
#include "core/debug_diag.h"
#include "gfx/d3d11_device9.h"
#include "gfx/texture_backup.h"
#include "retained/instance_prelight.h"
#include <cstdio>
#include <cstring>
#include <thread>

using namespace mc::gfx;

template<auto member> struct CmdAccess {
	friend void Bind(ProxyD3D11Device9 &dev, FrameCmdBuffer *cmd) { dev.*member = cmd; }
};
void Bind(ProxyD3D11Device9 &, FrameCmdBuffer *);
template struct CmdAccess<&ProxyD3D11Device9::m_curCmd>;

static unsigned failures;
static void Check(bool ok, const char *why)
{
	if (!ok) { ++failures; std::printf("FAIL %s\n", why); }
}

template<class T> static bool Fill(T *buf, BYTE value, DWORD flags = 0)
{
	void *dst = nullptr;
	if (FAILED(buf->Lock(0, 0, &dst, flags)) || !dst) return false;
	memset(dst, value, buf->Desc().Size);
	return SUCCEEDED(buf->Unlock());
}

template<class T> static void CheckUpdate(T *buf, BYTE value)
{
	void *p = nullptr;
	const bool ok = SUCCEEDED(buf->Lock(32, 4, &p, 0)) && p;
	Check(ok, "overlapping lock");
	if (!ok) return;
	Check(static_cast<BYTE *>(p)[0] == value, "read-modify-write preserves old bytes");
	memset(p, 17, 4);
	Check(SUCCEEDED(buf->Unlock()), "partial unlock");
	p = nullptr;
	const bool read = SUCCEEDED(buf->Lock(0, 0, &p, D3DLOCK_READONLY)) && p;
	Check(read, "read lock");
	if (!read) return;
	const auto *bytes = static_cast<const BYTE *>(p);
	Check(bytes[0] == value && bytes[32] == 17 && bytes[35] == 17 && bytes[36] == value &&
	      bytes[buf->Desc().Size - 1] == value, "latest complete data");
	Check(SUCCEEDED(buf->Unlock()), "read unlock");
}

static void CheckBudget()
{
	RecentBufferUploads pool;
	std::vector<uint8_t> data(1, 9), out;
	uint64_t expired = pool.Store(data);
	uint64_t current = 0;
	for (size_t i = 0; i < RecentBufferUploads::kSlots; ++i) {
		data.assign(1, 7);
		current = pool.Store(data);
	}
	Check(!pool.Take(expired, &out) && out.empty(), "expired ticket cannot read a reused slot");
	Check(pool.Take(current, &out) && out.size() == 1 && out.front() == 7, "last ticket still valid");
	const size_t big = RecentBufferUploads::kBudget / 2 + 1;
	data.assign(big, 1);
	uint64_t first = pool.Store(data);
	data.assign(big, 2);
	uint64_t second = pool.Store(data);
	Check(first && second && !pool.Take(first, &out), "budget evicts oldest upload");
	pool.Trim();
	Check(!pool.Take(second, &out), "VA trim invalidates outstanding copies");
	data.assign(1, 3);
	current = pool.Store(data);
	Check(pool.Take(current, &out) && out[0] == 3, "reuse after VA trim");

	// Editing the same mesh repeatedly must not age out an unrelated page in an otherwise empty cache.
	std::vector<uint8_t> page(131080, 0x3D);
	auto parked = pool.Store(page);
	for (size_t i = 0; i < RecentBufferUploads::kSlots * 2; ++i) {
		auto temp = pool.Store(out);
		Check(pool.Take(temp, &out), "temporary mesh round trip");
	}
	Check(pool.Take(parked, &page) && page.size() == 131080 && page.back() == 0x3D,
	      "empty entries must not evict live Arizona mesh data");
	uint64_t keys[RecentBufferUploads::kSlots]{};
	for (auto &key : keys) {
		data.assign(64, 2);
		key = pool.Store(data);
	}
	auto stale = keys[100];
	Check(pool.Take(keys[100], &data), "unlink a middle entry");
	auto replacement = pool.Store(data);
	Check(!pool.Take(stale, &data), "stale ticket rejected after reusing a hole");
	data.assign(64, 3);
	auto tail = pool.Store(data);
	Check(!pool.Take(keys[0], &out) && pool.Take(keys[1], &out), "real capacity evicts the oldest live entry");
	Check(pool.Take(replacement, &out) && pool.Take(tail, &out), "newest entries survive oldest eviction");
	pool.Trim();
}

int main()
{
	CheckBudget();
	ID3D11Device *gpu = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &gpu, nullptr, nullptr))) return 2;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, D3DCREATE_MULTITHREADED);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Bind(*dev, cmd);
	constexpr UINT size = 131096;
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = size;
	desc.BindFlags = D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER;
	auto create = [&]() {
		ID3D11Buffer *buf = nullptr;
		Check(SUCCEEDED(gpu->CreateBuffer(&desc, nullptr, &buf)), "WARP buffer");
		return buf;
	};

	// A real repeated size and burst count from Amazing. No render worker can service a readback here.
	D11VertexBuffer9 *vb[30]{};
	const auto before = mc::Diag().readbackCnt.load();
	for (unsigned i = 0; i < 30; ++i) {
		auto *buf = create();
		vb[i] = new D11VertexBuffer9(dev, buf, size, 0, 0, D3DPOOL_MANAGED);
		buf->Release();
		if (i == 0) {
			mc::rw::RwRGBA live{15, 15, 15, 255}, overridden{108, 108, 108, 255};
			mc::rw::RpGeometry geom{};
			geom.preLitLum = &live;
			mc::retained::InstancePrelightProbe probe(geom);
			geom.preLitLum = &overridden;
			Check(Fill(vb[i], BYTE(i + 1)), "external instance upload");
			geom.preLitLum = &live;
			Check(probe.Changed(), "lost client override between VB unlock and render");
		} else {
			Check(!g_vertexWriteObserver.notify, "probe escaped instance scope");
			Check(Fill(vb[i], BYTE(i + 1)), "full VB write");
		}
	}
	cmd->Reset(2);
	for (unsigned i = 0; i < 30; ++i) CheckUpdate(vb[i], BYTE(i + 1));
	const auto burst = mc::Diag().readbackCnt.load() - before;
	std::printf("30 static VB relocks, GPU readbacks=%u\n", unsigned(burst));
	Check(!burst, "no GPU synchronization for complete uploads");

	auto *buf = create();
	auto *ib = new D11IndexBuffer9(dev, buf, size, 0, D3DFMT_INDEX16, D3DPOOL_DEFAULT);
	buf->Release();
	Check(Fill(ib, 29), "full IB write");
	Check(Fill(ib, 71, D3DLOCK_DISCARD), "discard previous IB data");
	CheckUpdate(ib, 71);
	cmd->Reset(3);
	auto *other = create();
	auto *worker = new D11VertexBuffer9(dev, other, size, 0, 0, D3DPOOL_DEFAULT);
	other->Release();
	{
		mc::rw::RpGeometry geom{};
		mc::rw::RwRGBA otherSource{};
		mc::retained::InstancePrelightProbe probe(geom);
		geom.preLitLum = &otherSource;
		std::thread upload([&] { Check(Fill(worker, 85), "worker VB write"); });
		upload.join();
		Check(!probe.Changed(), "worker upload contaminated the simulation thread probe");
	}
	CheckUpdate(worker, 85);
	Check(mc::Diag().readbackCnt.load() == before, "IB and worker avoid readbacks");
	const auto *hdr = reinterpret_cast<const CmdHeader *>(cmd->CmdData());
	Check(cmd->CmdBytes() >= 2u * (sizeof(CmdHeader) + sizeof(CmdUploadBuffer)) &&
	      hdr->op == CmdOp::UploadBuffer && reinterpret_cast<const CmdUploadBuffer *>(hdr + 1)->size == size,
	      "worker upload recorded before partial update");
	worker->Release();

	// Arizona #180513 uses 131080-byte shared buffers. A range lock may cover only a single mesh.
	constexpr UINT pageBytes = 131080;
	desc.ByteWidth = pageBytes;
	auto *pageGpu = create();
	auto *page = new D11VertexBuffer9(dev, pageGpu, pageBytes, 0, 0, D3DPOOL_MANAGED);
	pageGpu->Release();
	auto writePart = [&](UINT off, UINT len, BYTE val) {
		void *p = nullptr;
		if (FAILED(page->Lock(off, len, &p, 0)) || !p) return false;
		memset(p, val, len);
		return SUCCEEDED(page->Unlock());
	};
	auto readPart = [&](UINT off, UINT len, BYTE first, BYTE last) {
		void *p = nullptr;
		if (FAILED(page->Lock(off, len, &p, D3DLOCK_READONLY)) || !p) return false;
		const auto *b = static_cast<const BYTE *>(p);
		const bool ok = b[0] == first && b[len - 1] == last;
		return SUCCEEDED(page->Unlock()) && ok;
	};
	const auto startReads = mc::Diag().readbackCnt.load();
	Check(writePart(40, 800, 11), "partial mesh write");
	Check(readPart(60, 80, 11, 11), "resident mesh subrange");
	Check(readPart(40, 800, 11, 11), "second partial read");
	Check(writePart(840, 400, 22) && readPart(40, 1200, 11, 22), "adjacent mesh page");
	Check(writePart(20, 20, 33) && readPart(20, 1220, 33, 22), "prepend mesh page");
	Check(writePart(60, 40, 44) && readPart(60, 80, 44, 11), "partial edit preserves neighbors");
	const auto meshReads = mc::Diag().readbackCnt.load() - startReads;
	printf("Arizona mesh reads from GPU=%u\n", unsigned(meshReads));
	Check(!meshReads, "resident mesh range must not synchronize");
	Check(writePart(4000, 120, 55), "non-adjacent mesh write");
	Check(!readPart(20, 4100, 33, 55), "hole in the page requires GPU contents");
	page->Release();
	pageGpu = create();
	page = new D11VertexBuffer9(dev, pageGpu, pageBytes, 0, 0, D3DPOOL_DEFAULT);
	pageGpu->Release();
	Check(writePart(100, 100, 20) && writePart(300, 100, 80), "disjoint mesh pages");
	Check(!writePart(100, 200, 11), "adjacent edit needs uncached bytes from earlier writes");
	page->Release();
	desc.ByteWidth = size;

	auto *partialGpu = create();
	auto *partial = new D11VertexBuffer9(dev, partialGpu, size, 0, 0, D3DPOOL_MANAGED);
	partialGpu->Release();
	void *ptr = nullptr;
	Check(SUCCEEDED(partial->Lock(4, 4, &ptr, 0)) && ptr, "partial first write");
	Check(SUCCEEDED(partial->Unlock()), "partial first unlock");
	const auto reads = mc::Diag().readbackCnt.load();
	// Without a render worker the fallback must report failure and retry instead of exposing zeros.
	for (unsigned i = 0; i < 2; ++i) {
		ptr = partial;
		Check(FAILED(partial->Lock(0, 0, &ptr, D3DLOCK_READONLY)) && !ptr, "incomplete upload cannot supply a full shadow");
	}
	Check(mc::Diag().readbackCnt.load() == reads + 2, "readback retries after failure");
	partial->Release();

	// #469/#518987: When TextureBackup is active, re-locking a static VB/IB still resident in hot RAM
	// (m_recentUploads) must NOT discard the RAM copy to fault pages back from the cold pagefile.
	{
		mc::g_cfg.textureBackup = true;
		auto *hotVbGpu = create();
		auto *hotVb = new D11VertexBuffer9(dev, hotVbGpu, size, 0, 0, D3DPOOL_MANAGED);
		hotVbGpu->Release();
		auto *hotIbGpu = create();
		auto *hotIb = new D11IndexBuffer9(dev, hotIbGpu, size, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED);
		hotIbGpu->Release();
		Check(Fill(hotVb, 0x4Du) && Fill(hotIb, 0x6Bu), "fill static VB and IB with TextureBackup enabled");

		// Evict the VB/IB backup chunk out of the 3-slot MapViewOfFile cache using unrelated 4 MB chunks.
		std::vector<uint8_t> churnBuf(3u * 1024u * 1024u, 0x11u);
		TextureBackup churn[4];
		for (auto &c : churn) StoreTextureBackup(c, churnBuf.data(), churnBuf.size(), TextureBackupKind::Texture);

		const uint64_t mapsBefore = TextureBackupMapViewCount();
		CheckUpdate(hotVb, 0x4Du);
		CheckUpdate(hotIb, 0x6Bu);
		const uint64_t mapsDelta = TextureBackupMapViewCount() - mapsBefore;
		std::printf("Hot RAM relock with TextureBackup=1: MapViewOfFile delta=%llu\n",
		            static_cast<unsigned long long>(mapsDelta));
		// Unlock() may patch the backup once (1 view per buffer), but Lock() itself must hit hot RAM,
		// not fault in the cold backup twice. Better: check Lock() alone right after a fresh Fill().
		hotVb->Release();
		hotIb->Release();

		auto *hotReadGpu = create();
		auto *hotReadVb = new D11VertexBuffer9(dev, hotReadGpu, size, 0, 0, D3DPOOL_MANAGED);
		hotReadGpu->Release();
		Check(Fill(hotReadVb, 0x5Au), "fill VB for read-only hot RAM relock");
		for (auto &c : churn) StoreTextureBackup(c, churnBuf.data(), churnBuf.size(), TextureBackupKind::Texture);
		const uint64_t readMapsBefore = TextureBackupMapViewCount();
		void *rp = nullptr;
		Check(SUCCEEDED(hotReadVb->Lock(0, 0, &rp, D3DLOCK_READONLY)) && rp &&
		      static_cast<const BYTE *>(rp)[0] == 0x5Au && static_cast<const BYTE *>(rp)[size - 1] == 0x5Au,
		      "read-only relock gets exact hot RAM bytes");
		Check(SUCCEEDED(hotReadVb->Unlock()), "read-only relock unlock");
		const uint64_t readMapsDelta = TextureBackupMapViewCount() - readMapsBefore;
		std::printf("Hot RAM read-only relock MapViewOfFile delta=%llu\n",
		            static_cast<unsigned long long>(readMapsDelta));
		Check(readMapsDelta == 0u, "static VB relock prefers hot m_recentUploads over cold pagefile backup (#518987)");
		hotReadVb->Release();
		for (auto &c : churn) FreeTextureBackup(c);
		mc::g_cfg.textureBackup = false;
	}

	ib->Release();
	for (auto *v : vb) v->Release();
	cmd->Reset(4);
	Bind(*dev, nullptr);
	delete cmd;
	dev->Release();
	gpu->Release();
	std::printf("static_buffer_relock failures=%u\n", failures);
	return failures ? 1 : 0;
}
