// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_presenter.h"
#include "readback_policy.h"
#include "../core/config.h"
#include "../core/sentinel.h"

#include <algorithm>
#include <string.h>

namespace mc::gfx {

namespace {

int64_t ReadbackNowQpc()
{
	LARGE_INTEGER now{};
	QueryPerformanceCounter(&now);
	return now.QuadPart;
}

} // namespace

bool D3D11Presenter::ExecuteReadbackNow(ID3D11Device *dev, ID3D11DeviceContext *dctx,
                                        ID3D11Texture2D *tex, uint32_t subres, uint32_t w, uint32_t h,
                                        uint8_t *dst, uint32_t dstPitch, ReadbackTimes *times,
                                        bool allowInterleave)
{
	if (!dev || !dctx || !tex || !dst || w == 0 || h == 0 || IsDeviceRemoved())
		return false;
	D3D11_TEXTURE2D_DESC td{};
	tex->GetDesc(&td);
	if (td.MipLevels == 0u || subres / td.MipLevels >= td.ArraySize)
		return false;
	const UINT level = subres % td.MipLevels;
	if (w != (std::max)(1u, td.Width >> level) || h != (std::max)(1u, td.Height >> level))
		return false;
	const auto mip = GetReadbackFootprint(td.Format, w, h);
	if (!m_rbStaging.Ensure(dev, td.Format, mip)) { NoteReadbackFailure(dev, S_OK); return false; }
	auto *staging = m_rbStaging.Get();
	LARGE_INTEGER stamp{};
	if (times && QueryPerformanceCounter(&stamp)) times->beforeCopy = stamp.QuadPart;
	if (td.SampleDesc.Count > 1u) {
		auto *resolved = m_rbStaging.AcquireResolveTarget(dev, td.Format, td.Width, td.Height);
		if (!resolved) { NoteReadbackFailure(dev, S_OK); return false; }
		dctx->ResolveSubresource(resolved, 0, tex, subres, td.Format);
		tex = resolved;
		subres = 0u;
	}
	if (times && m_readbackSubmit.execEnd) {
		times->submit = m_readbackSubmit;
		times->submit.copyStart = ReadbackNowQpc();
	}
	dctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, subres, nullptr);
	LARGE_INTEGER rbT0{};
	QueryPerformanceCounter(&rbT0);
	const bool inReadbackBurst = m_rbHoldoff.InBurst(rbT0.QuadPart, m_lastPresentQpc, m_qpcFreq);
	const bool canInterleave = allowInterleave && ReadMayInterleaveReplay(w, h) && !inReadbackBurst && (m_lastGpuMs <= 12.0f) &&
	                           (m_replaySlot >= 0) && m_cachedFocused && g_cfg.decoupledTick &&
	                           g_cfg.cameraInterp && (GetMaxFps() == 0u || GetMaxFps() > g_cfg.simHz) &&
	                           SentinelLevel() >= DegradeLevel::kL4UniversalUltra &&
	                           !m_deviceRemoved.load(std::memory_order_acquire);
	D3D11_MAPPED_SUBRESOURCE ms{};
	HRESULT hr = E_FAIL;
	// Wall time to mapped pixels includes any replay interleaved while the GPU is busy.
	if (times && QueryPerformanceCounter(&stamp)) times->mapBegin = stamp.QuadPart;
	if (canInterleave) {
		dctx->Flush();
		LARGE_INTEGER rbNow{};
		const int64_t fastPollLimit = (m_qpcFreq * 2LL) / 1000LL; // 2.0 ms fast-poll before interleaving a live Replay frame
		int64_t nextReplayQpc = rbT0.QuadPart + fastPollLimit;
		uint32_t interleaved = 0u;
		for (;;) {
			if (IsDeviceRemoved()) return false;
			hr = dctx->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
			if (hr != DXGI_ERROR_WAS_STILL_DRAWING) break;
			QueryPerformanceCounter(&rbNow);
			if (rbNow.QuadPart < nextReplayQpc) {
				YieldProcessor();
				continue;
			}
			RenderHeartbeat();
			// Cap to at most 1 interleaved Replay per readback so busy GPUs never starve SimHz.
			if (interleaved >= 1u || m_stop.load(std::memory_order_acquire) || !ExecuteDecoupledReplay(false)) {
				if (IsDeviceRemoved()) return false;
				hr = dctx->Map(staging, 0, D3D11_MAP_READ, 0, &ms);
				break;
			}
			++interleaved;
			QueryPerformanceCounter(&rbNow);
			nextReplayQpc = rbNow.QuadPart + fastPollLimit;
		}
	} else {
		hr = dctx->Map(staging, 0, D3D11_MAP_READ, 0, &ms);
	}
	if (times && QueryPerformanceCounter(&stamp)) times->mapEnd = stamp.QuadPart;
	if (FAILED(hr)) {
		NoteReadbackFailure(dev, hr);
		return false;
	}
	const uint32_t copyRow = (std::min)(dstPitch, static_cast<uint32_t>(ms.RowPitch));
	for (uint32_t y = 0; y < mip.rows; ++y) {
		memcpy(dst + static_cast<size_t>(y) * dstPitch,
		       static_cast<const uint8_t *>(ms.pData) + static_cast<size_t>(y) * ms.RowPitch,
		       copyRow);
	}
	dctx->Unmap(staging, 0);
	RecordReadbackDone();
	return true;
}

bool D3D11Presenter::ExecuteBufReadbackNow(ID3D11Device *dev, ID3D11DeviceContext *dctx,
                                           ID3D11Buffer *buf, uint32_t size, uint8_t *dst,
                                           ReadbackTimes *times)
{
	if (!dev || !dctx || !buf || !dst || size == 0u || IsDeviceRemoved())
		return false;
	D3D11_BUFFER_DESC srcDesc{};
	buf->GetDesc(&srcDesc);
	const uint32_t copyBytes = (std::min)(size, srcDesc.ByteWidth);
	if (copyBytes == 0u || !m_rbBufStaging.Ensure(dev, copyBytes)) {
		if (copyBytes > 0u) NoteReadbackFailure(dev, S_OK);
		return false;
	}
	ID3D11Buffer *stg = m_rbBufStaging.Get();
	D3D11_BOX srcBox{ 0u, 0u, 0u, copyBytes, 1u, 1u };
	LARGE_INTEGER t{};
	if (times && QueryPerformanceCounter(&t)) times->beforeCopy = t.QuadPart;
	dctx->CopySubresourceRegion(stg, 0u, 0u, 0u, 0u, buf, 0u, &srcBox);
	D3D11_MAPPED_SUBRESOURCE ms{};
	if (times && QueryPerformanceCounter(&t)) times->mapBegin = t.QuadPart;
	const HRESULT mapped = dctx->Map(stg, 0, D3D11_MAP_READ, 0, &ms);
	if (times && QueryPerformanceCounter(&t)) times->mapEnd = t.QuadPart;
	if (FAILED(mapped) || !ms.pData) {
		NoteReadbackFailure(dev, mapped);
		return false;
	}
	memcpy(dst, ms.pData, copyBytes);
	dctx->Unmap(stg, 0);
	RecordReadbackDone();
	return true;
}

bool D3D11Presenter::ReadbackTexToCpu(ID3D11Texture2D *tex, uint32_t subres, uint32_t w, uint32_t h,
                                      uint8_t *dst, uint32_t dstPitch, bool preserveReplay, bool resolveMain, ReadbackTimes *times)
{
	if (!tex || !dst || w == 0 || h == 0 || IsDeviceRemoved())
		return false;
	struct RbCtx {
		D3D11Presenter  *self;
		ID3D11Texture2D *tex;
		uint32_t         subres, w, h, dstPitch;
		uint8_t         *dst;
		ReadbackTimes   *times;
		bool             resolveMain, ok;
	} ctx{ this, tex, subres, w, h, dstPitch, dst, times, resolveMain, false };
	RunSyncOnRenderThread([](void *u, ID3D11Device *dev, ID3D11DeviceContext *dctx) {
		auto *c = static_cast<RbCtx *>(u);
		ID3D11Texture2D *src = c->resolveMain ? c->self->ResolveMainReadbackTex(c->tex, c->w, c->h) : c->tex;
		c->ok = c->self->ExecuteReadbackNow(dev, dctx, src, (src != c->tex) ? 0u : c->subres, c->w, c->h, c->dst, c->dstPitch, c->times);
	}, &ctx, preserveReplay);
	return ctx.ok;
}

} // namespace mc::gfx
