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
#include "gfx/d3d11_cmd_stream.h"
#include <cstring>
#include <cstdio>

using namespace mc::gfx;

template<class Tag, auto member> struct Access {
	Access() { Tag::value = member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag, member> Access<Tag, member>::inst{};
struct Upload { inline static void (D3D11Executor::*value)(const FrameCmdBuffer &, const CmdUploadBuffer &,
                                                           bool, bool, bool, uint64_t &, uint32_t &){}; };
struct Recording { inline static bool D3D11Executor::*value{}; };
struct Aborted { inline static bool D3D11Executor::*value{}; };
struct Native { inline static bool D3D11Executor::*value{}; };
struct Device { inline static ID3D11Device *D3D11Executor::*value{}; };
struct Context { inline static ID3D11DeviceContext *D3D11Executor::*value{}; };
struct Deferred { inline static ID3D11DeviceContext *D3D11Executor::*value{}; };
struct Stats { inline static std::vector<DynBufReplayInfo> D3D11Executor::*value{}; };
struct CapturePre { inline static void (D3D11Executor::*value)(){}; };
struct RestorePre { inline static void (D3D11Executor::*value)(){}; };
struct ReleasePre { inline static void (D3D11Executor::*value)(){}; };
template struct Access<Upload, &D3D11Executor::HandleUploadBuffer>;
template struct Access<Recording, &D3D11Executor::m_recordingReplayCl>;
template struct Access<Aborted, &D3D11Executor::m_clAbort>;
template struct Access<Native, &D3D11Executor::m_driverCmdLists>;
template struct Access<Device, &D3D11Executor::m_dev>;
template struct Access<Context, &D3D11Executor::m_ctx>;
template struct Access<Deferred, &D3D11Executor::m_defCtx>;
template struct Access<Stats, &D3D11Executor::m_dynBufStats>;
template struct Access<CapturePre, &D3D11Executor::CapturePreFrameBufBackups>;
template struct Access<RestorePre, &D3D11Executor::RestorePreFrameBufBackups>;
template struct Access<ReleasePre, &D3D11Executor::ReleasePreFrameBufBackups>;

static int failures;
static void Check(bool ok, const char *msg)
{
	if (!ok) { ++failures; std::printf("FAIL %s\n", msg); }
}

static bool ReadWords(ID3D11DeviceContext *ctx, ID3D11Buffer *stage, ID3D11Buffer *src, uint32_t a, uint32_t b)
{
	ctx->CopyResource(stage, src);
	D3D11_MAPPED_SUBRESOURCE m{};
	if (FAILED(ctx->Map(stage, 0, D3D11_MAP_READ, 0, &m))) return false;
	const auto *words = static_cast<const uint32_t *>(m.pData);
	const bool ok = words[0] == a && words[1] == b;
	ctx->Unmap(stage, 0);
	return ok;
}

int main()
{
	static D3D11Executor ex;
	static FrameCmdBuffer frame;
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *imm = nullptr, *def = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                            D3D11_SDK_VERSION, &dev, nullptr, &imm)) ||
	    FAILED(dev->CreateDeferredContext(0, &def))) return 2;
	D3D11_FEATURE_DATA_THREADING threading{};
	if (FAILED(dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof(threading)))) return 2;
	std::printf("native driver command lists=%d\n", threading.DriverCommandLists);
	ex.*Native::value = true;
	ex.*Context::value = ex.*Deferred::value = def;
	ex.*Recording::value = true;
	frame.Reset(11);
	const uint32_t words[] = {10, 20, 30, 40};
	const uint32_t src = frame.AllocArena(words, sizeof(words));
	if (src == FrameCmdBuffer::kInvalidArenaOff) return 2;
	ID3D11Buffer *stage = nullptr, *first = nullptr, *last = nullptr;
	D3D11_BUFFER_DESC bd{8, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
	if (FAILED(dev->CreateBuffer(&bd, nullptr, &stage))) return 2;
	bd.Usage = D3D11_USAGE_DEFAULT;
	bd.CPUAccessFlags = 0;
	bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	if (FAILED(dev->CreateBuffer(&bd, nullptr, &first)) || FAILED(dev->CreateBuffer(&bd, nullptr, &last))) return 2;

	for (bool dynamic : {false, true}) {
		ID3D11Buffer *buf = nullptr;
		bd.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
		bd.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0u;
		bd.BindFlags = dynamic ? D3D11_BIND_INDEX_BUFFER : D3D11_BIND_VERTEX_BUFFER;
		if (FAILED(dev->CreateBuffer(&bd, nullptr, &buf))) return 2;
		auto &stats = ex.*Stats::value;
		stats.clear();
		auto &info = stats.emplace_back();
		info.buf = buf;
		info.uploadCount = 3;
		info.isDynamic = dynamic;
		info.discardCount = dynamic ? 2u : 0u;
		info.hasUnpromotedReplayDraw = true;
		auto write = [&](uint32_t dst, uint32_t off, uint32_t bytes, bool discard) {
			const CmdUploadBuffer cmd{buf, dst, src + off, bytes, uint8_t(dynamic), uint8_t(discard)};
			uint64_t time = 0;
			uint32_t count = 0;
			(ex.*Upload::value)(frame, cmd, true, false, false, time, count);
		};
		ex.*Aborted::value = false;
		if (dynamic) {
			write(4, 4, 4, false);
			Check(ex.*Aborted::value, "first NO_OVERWRITE accepted without a discard");
			ex.*Aborted::value = false;
		}
		write(0, 0, dynamic ? 4 : 8, dynamic);
		if (dynamic) write(4, 4, 4, false);
		def->CopyResource(first, buf);
		if (dynamic) write(0, 8, 8, true);
		else if (threading.DriverCommandLists) write(4, 12, 4, false);
		else write(0, 12, 4, false); // Software command lists cannot reliably emulate nonzero box offsets.
		def->CopyResource(last, buf);
		ID3D11CommandList *cl = nullptr;
		if (FAILED(def->FinishCommandList(FALSE, &cl)) || !cl) return 2;
		Check(!(ex.*Aborted::value), dynamic ? "dynamic upload aborted replay" : "static upload aborted replay");
		if (!(ex.*Aborted::value)) {
			for (int pass = 0; pass < 2; ++pass) {
				imm->UpdateSubresource(first, 0, nullptr, words + 2, 0, 0);
				imm->UpdateSubresource(last, 0, nullptr, words, 0, 0);
				imm->ExecuteCommandList(cl, FALSE);
				Check(ReadWords(imm, stage, first, 10, 20), "first buffer version lost");
				const bool prefix = !dynamic && !threading.DriverCommandLists;
				Check(ReadWords(imm, stage, last, dynamic ? 30 : (prefix ? 40 : 10), prefix ? 20 : 40), "second buffer version lost");
			}
		}
		cl->Release();
		ex.*Native::value = false;
		ex.*Aborted::value = false;
		write(0, 0, 8, dynamic);
		Check(ex.*Aborted::value, "unsupported driver lost fallback");
		ex.*Native::value = true;
		ex.*Aborted::value = false;
		write(6, 0, 4, dynamic);
		Check(ex.*Aborted::value, "oversized buffer write accepted");
		stats.clear();
		buf->Release();
	}
	stage->Release();
	first->Release();
	last->Release();

	// Regression (#319): unpromoted multi-discard buffers and static draw-before-upload buffers must replay exact versions.
	{
		ex.*Recording::value = false;
		ex.*Device::value = dev;
		ex.*Context::value = imm;
		ID3D11Buffer *stBuf = nullptr, *stStage = nullptr;
		D3D11_BUFFER_DESC sbd{ 8, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
		D3D11_BUFFER_DESC rbd{ 8, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
		if (FAILED(dev->CreateBuffer(&sbd, nullptr, &stBuf)) || FAILED(dev->CreateBuffer(&rbd, nullptr, &stStage))) return 2;
		imm->UpdateSubresource(stBuf, 0, nullptr, words, 0, 0); // pre-frame: {10, 20}
		auto &stats = ex.*Stats::value;
		stats.clear();
		auto &info = stats.emplace_back();
		info.buf = stBuf;
		info.uploadCount = 1u;
		info.isDynamic = false;
		info.drawnBeforeUpload = true;
		(ex.*CapturePre::value)();
		// Sim mid-frame upload overwrites stBuf with {30, 40}.
		imm->UpdateSubresource(stBuf, 0, nullptr, words + 2, 0, 0);
		Check(ReadWords(imm, stStage, stBuf, 30, 40), "sim overwrite failed");
		// Replay start restores pre-frame {10, 20}, then mid-frame HandleUploadBuffer re-applies {30, 40}.
		(ex.*RestorePre::value)();
		Check(ReadWords(imm, stStage, stBuf, 10, 20), "static draw-before-upload pre-frame restore failed");
		uint64_t t = 0; uint32_t cnt = 0;
		const CmdUploadBuffer up{ stBuf, 0u, src + 8u, 8u, 0u, 0u };
		(ex.*Upload::value)(frame, up, true, false, false, t, cnt);
		Check(ReadWords(imm, stStage, stBuf, 30, 40), "static draw-before-upload replay re-upload skipped");
		// Unpromoted multi-discard buffer (everPromoted=false, hasUnpromotedReplayDraw=false) must NOT be skipped on Replay.
		ID3D11Buffer *dynBuf = nullptr;
		D3D11_BUFFER_DESC dbd{ 8, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
		if (FAILED(dev->CreateBuffer(&dbd, nullptr, &dynBuf))) return 2;
		D3D11_MAPPED_SUBRESOURCE dm{};
		if (SUCCEEDED(imm->Map(dynBuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &dm))) {
			std::memcpy(dm.pData, words + 2, 8);
			imm->Unmap(dynBuf, 0);
		}
		stats.clear();
		auto &dinfo = stats.emplace_back();
		dinfo.buf = dynBuf;
		dinfo.uploadCount = 2u;
		dinfo.discardCount = 2u;
		dinfo.isDynamic = true;
		dinfo.everPromoted = false;
		dinfo.hasUnpromotedReplayDraw = false;
		const CmdUploadBuffer dup{ dynBuf, 0u, src, 8u, 1u, 1u };
		(ex.*Upload::value)(frame, dup, true, false, false, t, cnt);
		Check(ReadWords(imm, stStage, dynBuf, 10, 20), "unpromoted multi-discard dynamic upload skipped on replay");
		(ex.*ReleasePre::value)();
		stats.clear();
		dynBuf->Release();
		stBuf->Release();
		stStage->Release();
		ex.*Device::value = nullptr;
	}
	ex.*Context::value = ex.*Deferred::value = nullptr;
	def->Release();
	imm->Release();
	dev->Release();
	std::printf("replay_uploads failures=%d\n", failures);
	return failures ? 1 : 0;
}
