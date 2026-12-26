// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "tex_array_pool.h"
#include "../core/debug_session.h"
#include "../core/log.h"

#include <algorithm>

namespace mc::gfx {

void TexArrayPool::Init(ID3D11Device *dev, ID3D11DeviceContext *ctx, bool compact,
                        uint64_t maxBytesOverride, uint32_t maxBucketsOverride)
{
	m_dev                = dev;
	m_ctx                = ctx;
	m_compact            = compact;
	m_maxBytesOverride   = maxBytesOverride;
	m_maxBucketsOverride = maxBucketsOverride;
	// Keep the 1-grow/frame budget active from frame 1 on compact/iGPU adapters (including post-TDR recovery)
	// so Frame 1 never triggers an uncapped multi-bucket Texture2DArray VA spike (#349).
	m_frameNum = compact ? 5u : 0u;
}

void TexArrayPool::SetMipGenPipeline(ID3D11VertexShader *vs, ID3D11PixelShader *ps, ID3D11SamplerState *smp,
                                     ID3D11BlendState *bs, ID3D11DepthStencilState *ds, ID3D11RasterizerState *rs)
{
	m_mipVs = vs; m_mipPs = ps; m_mipSmp = smp; m_mipBs = bs; m_mipDs = ds; m_mipRs = rs;
}

void TexArrayPool::ReleaseMipScratch()
{
	if (m_mipSrv) { m_mipSrv->Release(); m_mipSrv = nullptr; }
	if (m_mipRtv) { m_mipRtv->Release(); m_mipRtv = nullptr; }
	if (m_mipTex) { m_mipTex->Release(); m_mipTex = nullptr; }
	m_mipW = m_mipH = m_mipLvls = 0u;
}

void TexArrayPool::Shutdown()
{
	ReleaseMipScratch();
	for (auto &b : m_buckets) {
		if (b.srv) { b.srv->Release(); b.srv = nullptr; }
		if (b.tex) { b.tex->Release(); b.tex = nullptr; }
	}
	m_buckets.clear();
	m_entrySlots.clear();
	m_entryUsed = m_entryTombs = 0;
	m_totalBytes = 0;
	m_mipGenBytes = 0;
	m_lastKey = 0; m_lastHandle = {};
	m_dev = nullptr;
	m_ctx = nullptr;
	m_mipVs = nullptr; m_mipPs = nullptr; m_mipSmp = nullptr; m_mipBs = nullptr; m_mipDs = nullptr; m_mipRs = nullptr;
}

void TexArrayPool::BeginFrame()
{
	m_framePromotions = 0;
	m_frameGrows      = 0;
	++m_frameNum;
}

void TexArrayPool::TrimUnused(bool aggressive)
{
	ReleaseMipScratch();
	// Switch permanently to compact bucket sizing and keep the 1-grow/frame budget active
	// so VA Guard never triggers an immediate multi-bucket 32-bit VA spike on iGPUs.
	m_compact  = true;
	m_frameNum = 5u;

	// Release empty buckets first without destroying live texture slices (avoids 5s VA trim -> re-upload storm).
	uint32_t freedEmpty = 0u;
	for (auto &b : m_buckets) {
		if (b.tex && (b.used == 0u || b.freeSlices.size() >= b.used)) {
			if (b.srv) { b.srv->Release(); b.srv = nullptr; }
			if (b.tex) { b.tex->Release(); b.tex = nullptr; }
			if (m_totalBytes >= b.bytes) m_totalBytes -= b.bytes; else m_totalBytes = 0;
			if (b.isMipGen) { if (m_mipGenBytes >= b.bytes) m_mipGenBytes -= b.bytes; else m_mipGenBytes = 0; }
			b.capacity = 0u;
			b.used = 0u;
			b.emptySinceFrame = 0u;
			b.bytes = 0u;
			b.isMipGen = false;
			b.freeSlices.clear();
			++freedEmpty;
		}
	}
	if (!aggressive) {
		if (freedEmpty > 0u)
			++m_epoch;
		return;
	}

	// Critical VA (<260 MB): release all array buckets so direct SRV fallback reclaims full Texture2DArray VA/VRAM
	// even if a single small empty bucket was also freed above (#349).
	m_entrySlots.clear();
	m_entryUsed = m_entryTombs = 0;
	m_lastKey = 0; m_lastHandle = {};
	for (auto &b : m_buckets) {
		if (b.srv) { b.srv->Release(); b.srv = nullptr; }
		if (b.tex) { b.tex->Release(); b.tex = nullptr; }
	}
	m_buckets.clear();
	m_totalBytes = 0;
	m_mipGenBytes = 0;
	++m_epoch;
}

bool TexArrayPool::AllocBucket(Bucket &b)
{
	if (!m_dev || !m_ctx)
		return false;
	const bool isBC = (b.key.fmt == DXGI_FORMAT_BC1_UNORM || b.key.fmt == DXGI_FORMAT_BC2_UNORM ||
	                   b.key.fmt == DXGI_FORMAT_BC3_UNORM);
	// Fixed-capacity sibling buckets: NEVER reallocate or copy 512-1024 slices mid-frame (eliminates 60-3100ms
	// AMD/iGPU WDDM VRAM defrag stalls caused by 2048..8192 CopySubresourceRegion calls in a single frame).
	uint32_t cap = 16u;
	if (isBC) {
		const bool isBc1 = (b.key.fmt == DXGI_FORMAT_BC1_UNORM);
		if (b.key.w <= 128u && b.key.h <= 128u)      cap = m_compact ? 128u : 512u;
		else if (b.key.w <= 256u && b.key.h <= 256u) cap = m_compact ? 64u  : 256u;
		else if (b.key.w <= 512u && b.key.h <= 512u) cap = m_compact ? 32u  : (isBc1 ? 128u : 64u);
		else                                         cap = (!m_compact && isBc1) ? 32u : 16u;
	} else {
		cap = (b.key.w <= 256u && b.key.h <= 256u) ? (m_compact ? 16u : 64u) : 16u;
	}

	LARGE_INTEGER t0{}, t1{}, fq{};
	QueryPerformanceCounter(&t0);

	D3D11_TEXTURE2D_DESC td{};
	td.Width      = b.key.w;
	td.Height     = b.key.h;
	td.MipLevels  = b.key.mips;
	td.ArraySize  = cap;
	td.Format     = b.key.fmt;
	td.SampleDesc = { 1, 0 };
	td.Usage      = D3D11_USAGE_DEFAULT;
	td.BindFlags  = D3D11_BIND_SHADER_RESOURCE;

	ID3D11Texture2D *newTex = nullptr;
	if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &newTex)) || !newTex)
		return false;

	D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
	sd.Format                         = b.key.fmt;
	sd.ViewDimension                  = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
	sd.Texture2DArray.MostDetailedMip = 0;
	sd.Texture2DArray.MipLevels       = b.key.mips;
	sd.Texture2DArray.FirstArraySlice = 0;
	sd.Texture2DArray.ArraySize       = cap;

	ID3D11ShaderResourceView *newSrv = nullptr;
	if (FAILED(m_dev->CreateShaderResourceView(newTex, &sd, &newSrv)) || !newSrv) {
		newTex->Release();
		return false;
	}

	b.tex      = newTex;
	b.srv      = newSrv;
	b.capacity = cap;
	b.bytes    = EstimateBucketBytes(b.key.fmt, b.key.w, b.key.h, b.key.mips, cap);
	QueryPerformanceCounter(&t1);
	QueryPerformanceFrequency(&fq);
	if (fq.QuadPart > 0) {
		const float ms = static_cast<float>(static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 /
		                                    static_cast<double>(fq.QuadPart));
		if (ms >= 3.0f) {
			LogInfo("TexArrayPool::AllocBucket: %ux%u mips=%u fmt=%u cap=%u took %.1fms",
			        b.key.w, b.key.h, b.key.mips, static_cast<unsigned>(b.key.fmt), cap, ms);
		}
	}
	return true;
}

void TexArrayPool::CopyMipsToSlice(const Bucket &b, uint16_t slice, ID3D11Texture2D *srcTex)
{
	if (!b.tex || !srcTex || !m_ctx)
		return;
	for (uint32_t mip = 0; mip < b.key.mips; ++mip) {
		const UINT dstSub = D3D11CalcSubresource(mip, slice, b.key.mips);
		m_ctx->CopySubresourceRegion(b.tex, dstSub, 0, 0, 0, srcTex, mip, nullptr);
	}
}

bool TexArrayPool::CopyWithGpuMipGen(const Bucket &b, uint16_t slice, ID3D11Texture2D *srcTex, DXGI_FORMAT srcFmt)
{
	if (!m_dev || !m_ctx || !b.tex || !srcTex || !m_mipVs || !m_mipPs || !m_mipSmp || !m_mipBs || !m_mipDs || !m_mipRs)
		return false;
	if (!m_mipTex || m_mipW != b.key.w || m_mipH != b.key.h || m_mipLvls != b.key.mips) {
		ReleaseMipScratch();
		D3D11_TEXTURE2D_DESC td{};
		td.Width      = b.key.w;
		td.Height     = b.key.h;
		td.MipLevels  = b.key.mips;
		td.ArraySize  = 1u;
		td.Format     = DXGI_FORMAT_B8G8R8A8_UNORM;
		td.SampleDesc = { 1u, 0u };
		td.Usage      = D3D11_USAGE_DEFAULT;
		td.BindFlags  = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		td.MiscFlags  = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		D3D11_RENDER_TARGET_VIEW_DESC rtd{};
		rtd.Format             = DXGI_FORMAT_B8G8R8A8_UNORM;
		rtd.ViewDimension      = D3D11_RTV_DIMENSION_TEXTURE2D;
		rtd.Texture2D.MipSlice = 0u;
		D3D11_SHADER_RESOURCE_VIEW_DESC srd{};
		srd.Format                    = DXGI_FORMAT_B8G8R8A8_UNORM;
		srd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
		srd.Texture2D.MostDetailedMip = 0u;
		srd.Texture2D.MipLevels       = b.key.mips;
		if (FAILED(m_dev->CreateTexture2D(&td, nullptr, &m_mipTex)) || !m_mipTex ||
		    FAILED(m_dev->CreateRenderTargetView(m_mipTex, &rtd, &m_mipRtv)) || !m_mipRtv ||
		    FAILED(m_dev->CreateShaderResourceView(m_mipTex, &srd, &m_mipSrv)) || !m_mipSrv) {
			ReleaseMipScratch();
			return false;
		}
		m_mipW = b.key.w; m_mipH = b.key.h; m_mipLvls = b.key.mips;
	}
	D3D11_SHADER_RESOURCE_VIEW_DESC ssd{};
	ssd.Format                    = srcFmt;
	ssd.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
	ssd.Texture2D.MostDetailedMip = 0u;
	ssd.Texture2D.MipLevels       = 1u;
	ID3D11ShaderResourceView *srcSrv = nullptr;
	if (FAILED(m_dev->CreateShaderResourceView(srcTex, &ssd, &srcSrv)) || !srcSrv)
		return false;
	RenderMipChain(srcSrv, m_mipRtv, m_mipSrv, b.key.w, b.key.h, [&]() { CopyMipsToSlice(b, slice, m_mipTex); });
	srcSrv->Release();
	return true;
}

template <typename AfterMips>
void TexArrayPool::RenderMipChain(ID3D11ShaderResourceView *srcSrv, ID3D11RenderTargetView *rtv, ID3D11ShaderResourceView *mipSrv,
                                  uint32_t w, uint32_t h, AfterMips &&afterMips)
{
	// Save & restore immediate-context pipeline state so mid-frame promotion is 100% transparent to D3D11Executor.
	ID3D11RenderTargetView *svRtv[1] = {}; ID3D11DepthStencilView *svDsv = nullptr;
	m_ctx->OMGetRenderTargets(1u, svRtv, &svDsv);
	D3D11_VIEWPORT svVp[1] = {}; UINT svVpCnt = 1u;
	m_ctx->RSGetViewports(&svVpCnt, svVp);
	ID3D11VertexShader *svVs = nullptr; ID3D11PixelShader *svPs = nullptr;
	m_ctx->VSGetShader(&svVs, nullptr, nullptr);
	m_ctx->PSGetShader(&svPs, nullptr, nullptr);
	ID3D11ShaderResourceView *svSrv = nullptr; ID3D11SamplerState *svSmp = nullptr;
	m_ctx->PSGetShaderResources(0u, 1u, &svSrv);
	m_ctx->PSGetSamplers(0u, 1u, &svSmp);
	ID3D11BlendState *svBs = nullptr; FLOAT svBf[4]{}; UINT svSm = 0xFFFFFFFFu;
	m_ctx->OMGetBlendState(&svBs, svBf, &svSm);
	ID3D11DepthStencilState *svDs = nullptr; UINT svSr = 0u;
	m_ctx->OMGetDepthStencilState(&svDs, &svSr);
	ID3D11RasterizerState *svRs = nullptr;
	m_ctx->RSGetState(&svRs);
	ID3D11InputLayout *svIl = nullptr; D3D11_PRIMITIVE_TOPOLOGY svTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
	m_ctx->IAGetInputLayout(&svIl);
	m_ctx->IAGetPrimitiveTopology(&svTopo);

	ID3D11ShaderResourceView *nullSrv = nullptr;
	m_ctx->PSSetShaderResources(0u, 1u, &nullSrv);
	m_ctx->OMSetRenderTargets(1u, &rtv, nullptr);
	D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f };
	m_ctx->RSSetViewports(1u, &vp);
	m_ctx->IASetInputLayout(nullptr);
	m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_ctx->VSSetShader(m_mipVs, nullptr, 0u);
	m_ctx->PSSetShader(m_mipPs, nullptr, 0u);
	m_ctx->PSSetShaderResources(0u, 1u, &srcSrv);
	m_ctx->PSSetSamplers(0u, 1u, &m_mipSmp);
	const float zbf[4] = {};
	m_ctx->OMSetBlendState(m_mipBs, zbf, 0xFFFFFFFFu);
	m_ctx->OMSetDepthStencilState(m_mipDs, 0u);
	m_ctx->RSSetState(m_mipRs);
	m_ctx->Draw(3u, 0u);
	m_ctx->PSSetShaderResources(0u, 1u, &nullSrv);
	ID3D11RenderTargetView *nullRtv = nullptr;
	m_ctx->OMSetRenderTargets(1u, &nullRtv, nullptr);
	m_ctx->GenerateMips(mipSrv);
	afterMips();

	m_ctx->OMSetRenderTargets(svRtv[0] ? 1u : 0u, svRtv[0] ? svRtv : nullptr, svDsv);
	if (svVpCnt > 0u) m_ctx->RSSetViewports(svVpCnt, svVp);
	m_ctx->VSSetShader(svVs, nullptr, 0u);
	m_ctx->PSSetShader(svPs, nullptr, 0u);
	m_ctx->PSSetShaderResources(0u, 1u, &svSrv);
	m_ctx->PSSetSamplers(0u, 1u, &svSmp);
	m_ctx->OMSetBlendState(svBs, svBf, svSm);
	m_ctx->OMSetDepthStencilState(svDs, svSr);
	m_ctx->RSSetState(svRs);
	m_ctx->IASetInputLayout(svIl);
	m_ctx->IASetPrimitiveTopology(svTopo);
	if (svRtv[0]) svRtv[0]->Release(); if (svDsv) svDsv->Release();
	if (svVs) svVs->Release(); if (svPs) svPs->Release();
	if (svSrv) svSrv->Release(); if (svSmp) svSmp->Release();
	if (svBs) svBs->Release(); if (svDs) svDs->Release();
	if (svRs) svRs->Release(); if (svIl) svIl->Release();
}

ID3D11ShaderResourceView *TexArrayPool::BuildMippedCopy(ID3D11ShaderResourceView *srcSrv, uint32_t w, uint32_t h)
{
	if (!m_dev || !m_ctx || m_compact || !srcSrv || !m_mipVs || !m_mipPs || !m_mipSmp || !m_mipBs || !m_mipDs || !m_mipRs)
		return nullptr;
	// The sRGB view makes the hardware average light, both between levels and between texels. Averaged gamma codes make
	// a thin bright line lose about half its light whenever it falls between two pixels. The shader encodes the result back.
	const CD3D11_TEXTURE2D_DESC td(DXGI_FORMAT_B8G8R8A8_TYPELESS, w, h, 1u, 0u, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
	                               D3D11_USAGE_DEFAULT, 0u, 1u, 0u, D3D11_RESOURCE_MISC_GENERATE_MIPS);
	ID3D11Texture2D *tex = nullptr; ID3D11RenderTargetView *rtv = nullptr; ID3D11ShaderResourceView *srv = nullptr;
	if (SUCCEEDED(m_dev->CreateTexture2D(&td, nullptr, &tex)) && tex) {
		const CD3D11_RENDER_TARGET_VIEW_DESC rd(D3D11_RTV_DIMENSION_TEXTURE2D, DXGI_FORMAT_B8G8R8A8_UNORM, 0u);
		const CD3D11_SHADER_RESOURCE_VIEW_DESC vd(D3D11_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
		if (SUCCEEDED(m_dev->CreateRenderTargetView(tex, &rd, &rtv)) && rtv && SUCCEEDED(m_dev->CreateShaderResourceView(tex, &vd, &srv)) && srv)
			RenderMipChain(srcSrv, rtv, srv, w, h, []() {});
	}
	if (rtv) rtv->Release();
	if (tex) tex->Release();
	return srv;
}

TexArrayPool::EntrySlot *TexArrayPool::FindSlot(uint64_t key)
{
	if (m_entrySlots.empty()) return nullptr;
	const size_t mask = m_entrySlots.size() - 1u;
	size_t idx = HashKey(key) & mask;
	for (;;) {
		EntrySlot &s = m_entrySlots[idx];
		if (s.state == 0u) return nullptr;
		if (s.state == 1u && s.key == key) return &s;
		idx = (idx + 1u) & mask;
	}
}

void TexArrayPool::RehashEntries(size_t newCap)
{
	std::vector<EntrySlot> next(newCap);
	const size_t mask = newCap - 1u;
	for (const auto &s : m_entrySlots) {
		if (s.state != 1u) continue;
		size_t idx = HashKey(s.key) & mask;
		while (next[idx].state == 1u) idx = (idx + 1u) & mask;
		next[idx] = s;
	}
	m_entrySlots.swap(next);
	m_entryTombs = 0u;
}

void TexArrayPool::InsertEntry(uint64_t key, const Entry &e)
{
	if (m_entrySlots.empty()) {
		m_entrySlots.resize(1024u);
	} else if ((m_entryUsed + m_entryTombs + 1u) * 2u >= m_entrySlots.size()) {
		size_t nc = 1024u;
		const size_t minCap = static_cast<size_t>(m_entryUsed + 1u) * 3u;
		while (nc < minCap) nc <<= 1u;
		RehashEntries(nc);
	}
	const size_t mask = m_entrySlots.size() - 1u;
	size_t idx = HashKey(key) & mask, firstTomb = SIZE_MAX;
	for (;;) {
		EntrySlot &s = m_entrySlots[idx];
		if (s.state == 0u) {
			EntrySlot &dst = (firstTomb != SIZE_MAX) ? m_entrySlots[firstTomb] : s;
			if (firstTomb != SIZE_MAX) --m_entryTombs;
			dst.key = key; dst.val = e; dst.state = 1u;
			++m_entryUsed;
			return;
		}
		if (s.state == 1u && s.key == key) { s.val = e; return; }
		if (s.state == 2u && firstTomb == SIZE_MAX) firstTomb = idx;
		idx = (idx + 1u) & mask;
	}
}

void TexArrayPool::EraseSlot(EntrySlot *s)
{
	if (!s || s->state != 1u) return;
	if (s->key == m_lastKey) { m_lastKey = 0; m_lastHandle = {}; }
	s->state = 2u;
	--m_entryUsed;
	++m_entryTombs;
}

TexArrayHandle TexArrayPool::ResolveOrUpload(ID3D11Texture2D *srcTex, uint64_t uniqueKey, uint32_t contentRev, uint32_t validMips)
{
	if (!srcTex || !m_dev || !m_ctx)
		return {};

	// 1-entry MRU fast-path: consecutive submeshes of the same building/ped/car share the same texture.
	if (uniqueKey != 0u && uniqueKey == m_lastKey && contentRev == m_lastRev && validMips == m_lastValidMips && m_lastHandle.Valid()) {
		mc::DebugSessionRecordTexPoolEvent(0u);
		return m_lastHandle;
	}

	// Fast path: flat open-addressing cache BEFORE srcTex->GetDesc(&td) (~0 pointer-chasing!).
	Entry *negative = nullptr;
	if (EntrySlot *slot = FindSlot(uniqueKey)) {
		Entry &ent = slot->val;
		if (ent.handle.Valid() && ent.handle.bucketId < m_buckets.size()) {
			const bool promotedMips = (ent.pad != 0u);
			const uint16_t cachedMips = ent.texMips;
			const uint16_t useMips = (validMips > 0u && validMips < cachedMips)
				? static_cast<uint16_t>(validMips)
				: cachedMips;
			if (!promotedMips && m_buckets[ent.handle.bucketId].key.mips != useMips) {
				auto &oldB = m_buckets[ent.handle.bucketId];
				oldB.freeSlices.push_back(ent.handle.sliceIdx);
				if (oldB.used > 0u && oldB.freeSlices.size() >= oldB.used) oldB.emptySinceFrame = m_frameNum;
				EraseSlot(slot);
				++m_epoch;
				mc::DebugSessionRecordTexPoolEvent(3u);
			} else {
				if (ent.rev != contentRev) {
					if (promotedMips) {
						D3D11_TEXTURE2D_DESC rtd{}; srcTex->GetDesc(&rtd);
						CopyWithGpuMipGen(m_buckets[ent.handle.bucketId], ent.handle.sliceIdx, srcTex, rtd.Format);
					} else {
						CopyMipsToSlice(m_buckets[ent.handle.bucketId], ent.handle.sliceIdx, srcTex);
					}
					ent.rev = contentRev;
					mc::DebugSessionRecordTexPoolEvent(2u);
				} else {
					mc::DebugSessionRecordTexPoolEvent(0u);
				}
				m_lastKey = uniqueKey; m_lastRev = contentRev; m_lastValidMips = validMips; m_lastHandle = ent.handle;
				return ent.handle;
			}
		} else {
			// Content updates can reuse the key with a new descriptor. Only promotion changes the binding.
			if (ent.rev == contentRev) return ent.handle;
			negative = &ent;
		}
	}

	static constexpr uint32_t kMaxPromotionsPerFrame = 24u;
	static constexpr uint32_t kMaxGrowsPerFrame      = 1u;
	const bool enforceBudget = (m_frameNum > 4u);
	if (enforceBudget && m_framePromotions >= kMaxPromotionsPerFrame) {
		mc::DebugSessionRecordTexPoolEvent(5u);
		return {};
	}

	D3D11_TEXTURE2D_DESC td{};
	srcTex->GetDesc(&td);
	const uint16_t texMips = static_cast<uint16_t>(td.MipLevels);
	const uint16_t useMips = (validMips > 0u && validMips < td.MipLevels)
		? static_cast<uint16_t>(validMips)
		: texMips;

	if (!IsBucketableDesc(td)) {
		if (negative) {
			negative->rev = contentRev;
			return {};
		}
		InsertEntry(uniqueKey, { {}, contentRev, texMips, 0 });
		mc::DebugSessionRecordTexPoolEvent(6u);
		return {};
	}

	// Promote un-mipped 3D world textures (e.g. custom Evolve/server TXDs exported with levels=1)
	// into full-mip BGRA8 buckets via 1-time GPU GenerateMips, capped by kMaxMipGenBytes so heavy
	// custom-asset servers (Arizona RP, #256) cannot balloon VRAM into gigabytes of uncompressed arrays.
	const bool wantMipGen = !m_compact && m_mipVs && m_mipPs && useMips == 1u && IsMipGenSize(td.Width, td.Height) &&
	                        m_mipGenBytes < kMaxMipGenBytes;
	uint16_t bucketMips = useMips;
	DXGI_FORMAT bucketFmt = td.Format;
	if (wantMipGen) {
		bucketFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
		bucketMips = 1u;
		for (uint32_t s = (std::max)(td.Width, td.Height); s > 1u; s >>= 1u) ++bucketMips;
	}
	const BucketKey bk{ bucketFmt, static_cast<uint16_t>(td.Width),
	                    static_cast<uint16_t>(td.Height), bucketMips, 0 };

	uint16_t bucketId = TexArrayHandle::kInvalidBucket;
	for (size_t i = 0; i < m_buckets.size(); ++i) {
		if (m_buckets[i].key == bk && (!m_buckets[i].freeSlices.empty() || m_buckets[i].used < m_buckets[i].capacity)) {
			bucketId = static_cast<uint16_t>(i);
			break;
		}
	}
	if (bucketId == TexArrayHandle::kInvalidBucket) {
		const uint32_t defBuckets = m_compact ? kMaxBucketsCompact : kMaxBuckets;
		const uint64_t defBytes   = m_compact ? kMaxPoolBytesCompact : kMaxPoolBytesDefault;
		const uint32_t maxBuckets = (m_maxBucketsOverride > 0u) ? (std::min)(defBuckets, m_maxBucketsOverride) : defBuckets;
		const uint64_t maxBytes   = (m_maxBytesOverride > 0ull) ? (std::min)(defBytes, m_maxBytesOverride) : defBytes;
		if (enforceBudget && m_frameGrows >= kMaxGrowsPerFrame) {
			mc::DebugSessionRecordTexPoolEvent(5u);
			return {};
		}
		// Recycle an emptied or idle empty bucket (>=8 frames unused) before growing m_buckets or hitting the cap.
		uint16_t recycleIdx = TexArrayHandle::kInvalidBucket;
		for (size_t i = 0; i < m_buckets.size(); ++i) {
			const auto &cb = m_buckets[i];
			if (!cb.tex || (cb.emptySinceFrame != 0u && cb.used > 0u && cb.freeSlices.size() >= cb.used &&
			                m_frameNum >= cb.emptySinceFrame + 8u)) {
				recycleIdx = static_cast<uint16_t>(i);
				break;
			}
		}
		// When approaching the VRAM budget, reclaim any other idle empty buckets first (#256).
		if (m_totalBytes >= maxBytes) {
			bool reclaimedAny = false;
			for (size_t i = 0; i < m_buckets.size(); ++i) {
				if (i == recycleIdx) continue;
				auto &cb = m_buckets[i];
				if (cb.tex && cb.emptySinceFrame != 0u && cb.used > 0u && cb.freeSlices.size() >= cb.used) {
					if (cb.srv) { cb.srv->Release(); cb.srv = nullptr; }
					if (cb.tex) { cb.tex->Release(); cb.tex = nullptr; }
					if (m_totalBytes >= cb.bytes) m_totalBytes -= cb.bytes; else m_totalBytes = 0;
					if (cb.isMipGen) { if (m_mipGenBytes >= cb.bytes) m_mipGenBytes -= cb.bytes; else m_mipGenBytes = 0; }
					cb.capacity = 0u; cb.used = 0u; cb.emptySinceFrame = 0u; cb.bytes = 0u; cb.isMipGen = false;
					cb.freeSlices.clear();
					reclaimedAny = true;
				}
			}
			if (reclaimedAny) ++m_epoch;
		}
		const uint64_t recycleBytes = (recycleIdx != TexArrayHandle::kInvalidBucket) ? m_buckets[recycleIdx].bytes : 0ull;
		if (m_totalBytes >= maxBytes + recycleBytes) {
			mc::DebugSessionRecordTexPoolEvent(5u);
			return {};
		}
		if (recycleIdx != TexArrayHandle::kInvalidBucket) {
			Bucket &rb = m_buckets[recycleIdx];
			Bucket fresh{};
			fresh.key = bk;
			fresh.isMipGen = wantMipGen;
			if (!AllocBucket(fresh)) {
				mc::DebugSessionRecordTexPoolEvent(7u);
				return {};
			}
			if (m_totalBytes >= rb.bytes) m_totalBytes -= rb.bytes; else m_totalBytes = 0;
			if (rb.isMipGen) { if (m_mipGenBytes >= rb.bytes) m_mipGenBytes -= rb.bytes; else m_mipGenBytes = 0; }
			if (rb.srv) rb.srv->Release();
			if (rb.tex) rb.tex->Release();
			m_totalBytes += fresh.bytes;
			if (fresh.isMipGen) m_mipGenBytes += fresh.bytes;
			rb = std::move(fresh);
			++m_frameGrows;
			bucketId = recycleIdx;
		} else {
			if (m_buckets.size() >= maxBuckets) {
				mc::DebugSessionRecordTexPoolEvent(5u);
				return {};
			}
			Bucket nb{};
			nb.key = bk;
			nb.isMipGen = wantMipGen;
			if (!AllocBucket(nb)) {
				mc::DebugSessionRecordTexPoolEvent(7u);
				return {};
			}
			m_totalBytes += nb.bytes;
			if (nb.isMipGen) m_mipGenBytes += nb.bytes;
			++m_frameGrows;
			bucketId = static_cast<uint16_t>(m_buckets.size());
			m_buckets.push_back(std::move(nb));
		}
	}

	Bucket &b = m_buckets[bucketId];
	b.emptySinceFrame = 0u;
	uint16_t slice = 0;
	if (!b.freeSlices.empty()) {
		slice = b.freeSlices.back();
		b.freeSlices.pop_back();
	} else {
		slice = static_cast<uint16_t>(b.used++);
	}

	if (wantMipGen) {
		if (!CopyWithGpuMipGen(b, slice, srcTex, td.Format)) {
			b.freeSlices.push_back(slice);
			return {};
		}
	} else {
		CopyMipsToSlice(b, slice, srcTex);
	}
	++m_framePromotions;
	mc::DebugSessionRecordTexPoolEvent(1u);
	const TexArrayHandle h{ bucketId, slice };
	if (negative) ++m_epoch;
	InsertEntry(uniqueKey, { h, contentRev, texMips, wantMipGen ? static_cast<uint16_t>(1u) : static_cast<uint16_t>(0u) });
	return h;
}

void TexArrayPool::Evict(uint64_t uniqueKey)
{
	EntrySlot *slot = FindSlot(uniqueKey);
	if (!slot)
		return;
	if (slot->val.handle.Valid() && slot->val.handle.bucketId < m_buckets.size()) {
		auto &b = m_buckets[slot->val.handle.bucketId];
		b.freeSlices.push_back(slot->val.handle.sliceIdx);
		if (b.used > 0u && b.freeSlices.size() >= b.used) b.emptySinceFrame = m_frameNum;
	}
	EraseSlot(slot);
	++m_epoch;
	mc::DebugSessionRecordTexPoolEvent(4u);
}

ID3D11ShaderResourceView *TexArrayPool::BucketSrv(uint32_t bucketId) const
{
	return (bucketId < m_buckets.size()) ? m_buckets[bucketId].srv : nullptr;
}

} // namespace mc::gfx
