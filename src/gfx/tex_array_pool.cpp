// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "tex_array_pool.h"
#include "../core/debug_session.h"
#include "../core/log.h"
#include "../core/render_debug.h"

#include <algorithm>

namespace mc::gfx {

void TexArrayPool::Init(ID3D11Device *dev, ID3D11DeviceContext *ctx, bool compact)
{
	m_dev     = dev;
	m_ctx     = ctx;
	m_compact = compact;
}

void TexArrayPool::Shutdown()
{
	for (auto &b : m_buckets) {
		if (b.srv) { b.srv->Release(); b.srv = nullptr; }
		if (b.tex) { b.tex->Release(); b.tex = nullptr; }
	}
	m_buckets.clear();
	m_entries.clear();
	m_dev = nullptr;
	m_ctx = nullptr;
}

void TexArrayPool::BeginFrame()
{
	m_framePromotions = 0;
	m_frameGrows      = 0;
	++m_frameNum;
}

void TexArrayPool::TrimUnused()
{
	m_entries.clear();
	for (auto &b : m_buckets) {
		if (b.srv) { b.srv->Release(); b.srv = nullptr; }
		if (b.tex) { b.tex->Release(); b.tex = nullptr; }
	}
	m_buckets.clear();
	m_frameNum = 0;
	++m_epoch;
	if (mc::IsRenderDebugRecording()) {
		LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
		mc::RenderDebugRecordPoolEvent({ q.QuadPart, 0u, m_epoch, 0u, 0u, 5u });
	}
}

bool TexArrayPool::IsBucketable(const D3D11_TEXTURE2D_DESC &d)
{
	if (d.ArraySize != 1u || d.SampleDesc.Count != 1u)
		return false;
	// Render targets and dynamic textures change frequently -> route to direct SRV fallback bucket.
	if ((d.BindFlags & D3D11_BIND_RENDER_TARGET) != 0 || d.Usage == D3D11_USAGE_DYNAMIC)
		return false;
	if (d.Width < 16u || d.Height < 16u || d.Width > 1024u || d.Height > 1024u)
		return false;
	if ((d.Width & (d.Width - 1u)) != 0 || (d.Height & (d.Height - 1u)) != 0)
		return false;
	switch (d.Format) {
	case DXGI_FORMAT_BC1_UNORM:
	case DXGI_FORMAT_BC2_UNORM:
	case DXGI_FORMAT_BC3_UNORM:
		return true;
	case DXGI_FORMAT_B8G8R8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM:
		// Keep uncompressed >512x512 textures in direct SRV fallback to avoid >100 MB 32-bit VA array spikes.
		return d.Width <= 512u && d.Height <= 512u;
	default:
		return false;
	}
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
		if (b.key.w <= 128u && b.key.h <= 128u)      cap = m_compact ? 256u : 512u;
		else if (b.key.w <= 256u && b.key.h <= 256u) cap = m_compact ? 128u : 256u;
		else if (b.key.w <= 512u && b.key.h <= 512u) cap = m_compact ? 32u  : 64u;
		else                                         cap = 16u;
	} else {
		cap = (b.key.w <= 256u && b.key.h <= 256u) ? (m_compact ? 32u : 64u) : 16u;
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
	if (mc::IsRenderDebugRecording()) {
		LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
		mc::RenderDebugRecordPoolEvent({ q.QuadPart, 0u, b.key.w, b.key.h, cap, 1u });
	}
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

TexArrayHandle TexArrayPool::ResolveOrUpload(ID3D11Texture2D *srcTex, uint64_t uniqueKey, uint32_t contentRev, uint32_t validMips)
{
	if (!srcTex || !m_dev || !m_ctx)
		return {};

	// Fast path: check cache BEFORE srcTex->GetDesc(&td) to avoid ~1,700 COM calls per Sim frame.
	auto it = m_entries.find(uniqueKey);
	if (it != m_entries.end()) {
		if (it->second.handle.Valid() && it->second.handle.bucketId < m_buckets.size()) {
			const uint16_t cachedMips = it->second.texMips;
			const uint16_t useMips = (validMips > 0u && validMips < cachedMips)
				? static_cast<uint16_t>(validMips)
				: cachedMips;
			if (m_buckets[it->second.handle.bucketId].key.mips != useMips) {
				// Valid mip count changed (e.g., mip 1..N uploaded later) -> migrate to matching mip bucket.
				if (mc::IsRenderDebugRecording()) {
					LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
					mc::RenderDebugRecordPoolEvent({ q.QuadPart, uniqueKey, m_buckets[it->second.handle.bucketId].key.mips, useMips, 0u, 2u });
				}
				m_buckets[it->second.handle.bucketId].freeSlices.push_back(it->second.handle.sliceIdx);
				m_entries.erase(it);
				++m_epoch;
				mc::DebugSessionRecordTexPoolEvent(3u);
			} else {
				if (it->second.rev != contentRev) {
					if (mc::IsRenderDebugRecording()) {
						LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
						mc::RenderDebugRecordPoolEvent({ q.QuadPart, uniqueKey, it->second.rev, contentRev, 0u, 3u });
					}
					CopyMipsToSlice(m_buckets[it->second.handle.bucketId], it->second.handle.sliceIdx, srcTex);
					it->second.rev = contentRev;
					mc::DebugSessionRecordTexPoolEvent(2u);
				} else {
					mc::DebugSessionRecordTexPoolEvent(0u);
				}
				return it->second.handle;
			}
		} else {
			return it->second.handle;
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

	if (!IsBucketable(td)) {
		m_entries[uniqueKey] = { {}, contentRev, texMips, 0 };
		mc::DebugSessionRecordTexPoolEvent(6u);
		return {};
	}

	const BucketKey bk{ td.Format, static_cast<uint16_t>(td.Width),
	                    static_cast<uint16_t>(td.Height), useMips, 0 };

	uint16_t bucketId = TexArrayHandle::kInvalidBucket;
	for (size_t i = 0; i < m_buckets.size(); ++i) {
		if (m_buckets[i].key == bk && (!m_buckets[i].freeSlices.empty() || m_buckets[i].used < m_buckets[i].capacity)) {
			bucketId = static_cast<uint16_t>(i);
			break;
		}
	}
	if (bucketId == TexArrayHandle::kInvalidBucket) {
		if (m_buckets.size() >= kMaxBuckets || (enforceBudget && m_frameGrows >= kMaxGrowsPerFrame)) {
			mc::DebugSessionRecordTexPoolEvent(5u);
			return {};
		}
		Bucket nb{};
		nb.key = bk;
		if (!AllocBucket(nb)) {
			mc::DebugSessionRecordTexPoolEvent(7u);
			return {};
		}
		++m_frameGrows;
		bucketId = static_cast<uint16_t>(m_buckets.size());
		m_buckets.push_back(std::move(nb));
	}

	Bucket &b = m_buckets[bucketId];
	uint16_t slice = 0;
	if (!b.freeSlices.empty()) {
		slice = b.freeSlices.back();
		b.freeSlices.pop_back();
	} else {
		slice = static_cast<uint16_t>(b.used++);
	}

	CopyMipsToSlice(b, slice, srcTex);
	++m_framePromotions;
	mc::DebugSessionRecordTexPoolEvent(1u);
	const TexArrayHandle h{ bucketId, slice };
	m_entries[uniqueKey] = { h, contentRev, texMips, 0 };
	return h;
}

void TexArrayPool::Evict(uint64_t uniqueKey)
{
	auto it = m_entries.find(uniqueKey);
	if (it == m_entries.end())
		return;
	if (it->second.handle.Valid() && it->second.handle.bucketId < m_buckets.size())
		m_buckets[it->second.handle.bucketId].freeSlices.push_back(it->second.handle.sliceIdx);
	m_entries.erase(it);
	++m_epoch;
	mc::DebugSessionRecordTexPoolEvent(4u);
	if (mc::IsRenderDebugRecording()) {
		LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
		mc::RenderDebugRecordPoolEvent({ q.QuadPart, uniqueKey, m_epoch, 0u, 0u, 4u });
	}
}

ID3D11ShaderResourceView *TexArrayPool::BucketSrv(uint32_t bucketId) const
{
	return (bucketId < m_buckets.size()) ? m_buckets[bucketId].srv : nullptr;
}

uint32_t TexArrayPool::TotalSlicesUsed() const
{
	uint32_t total = 0;
	for (const auto &b : m_buckets)
		total += b.used - static_cast<uint32_t>(b.freeSlices.size());
	return total;
}

} // namespace mc::gfx
