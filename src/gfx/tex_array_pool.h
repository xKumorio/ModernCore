// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d11.h>
#include <stdint.h>
#include <vector>

namespace mc::gfx {

// Bucketing policy, namespace-scope so it can be tested without a device (tests/tex_array_pool_policy.cpp).
// Render targets, dynamic textures, arrays/MSAA, sizes outside 4..1024 and formats that cannot be
// copied into a shared array stay on the direct-SRV fallback.
// Sizes of single-level world textures that get their own mips. The game builds every line of a road sign as 128x16.
inline bool IsMipGenSize(uint32_t w, uint32_t h)
{
	return w >= 16u && h >= 16u && w <= 512u && h <= 512u && (w & (w - 1u)) == 0u && (h & (h - 1u)) == 0u;
}

inline bool IsBucketableDesc(const D3D11_TEXTURE2D_DESC &d)
{
	if (d.ArraySize != 1u || d.SampleDesc.Count != 1u)
		return false;
	if ((d.BindFlags & D3D11_BIND_RENDER_TARGET) != 0 || d.Usage == D3D11_USAGE_DYNAMIC)
		return false;
	if (d.Width < 4u || d.Height < 4u || d.Width > 1024u || d.Height > 1024u)
		return false;
	const bool isPow2 = ((d.Width & (d.Width - 1u)) == 0) && ((d.Height & (d.Height - 1u)) == 0);
	switch (d.Format) {
	case DXGI_FORMAT_BC1_UNORM:
	case DXGI_FORMAT_BC2_UNORM:
	case DXGI_FORMAT_BC3_UNORM:
		// Allow all 4px-aligned BC sizes up to 1024x1024 (including 8x32 and custom 768x768 server textures).
		return (d.Width & 3u) == 0u && (d.Height & 3u) == 0u;
	case DXGI_FORMAT_B8G8R8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM:
		// Keep uncompressed >512x512 textures in direct SRV fallback to avoid >100 MB 32-bit VA array spikes.
		return isPow2 && d.Width >= 16u && d.Height >= 16u && d.Width <= 512u && d.Height <= 512u;
	default:
		return false;
	}
}

inline uint64_t EstimateTexPoolBucketBytes(DXGI_FORMAT fmt, uint32_t w, uint32_t h, uint32_t mips, uint32_t cap) noexcept
{
	const uint64_t px = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
	uint64_t lvl0 = px * 4ull;
	if (fmt == DXGI_FORMAT_BC1_UNORM) lvl0 = (px + 1ull) / 2ull;
	else if (fmt == DXGI_FORMAT_BC2_UNORM || fmt == DXGI_FORMAT_BC3_UNORM) lvl0 = px;
	const uint64_t perSlice = (mips > 1u) ? (lvl0 + lvl0 / 3ull) : lvl0;
	return perSlice * static_cast<uint64_t>(cap);
}

// Sizes fixed-capacity sibling Texture2DArray buckets without letting 1-2 large 512/1024px buckets
// monopolize a compact/low-VRAM pool (e.g. 64 MB on GT 730, #251/#458155). Returns 0 if even the
// minimum slice count exceeds the per-bucket share (caller keeps that texture on direct-SRV fallback).
inline uint32_t ComputeTexPoolBucketCap(DXGI_FORMAT fmt, uint32_t w, uint32_t h, uint32_t mips,
                                        bool compact, uint64_t maxPoolBytes) noexcept
{
	const bool isBC = (fmt == DXGI_FORMAT_BC1_UNORM || fmt == DXGI_FORMAT_BC2_UNORM ||
	                   fmt == DXGI_FORMAT_BC3_UNORM);
	uint32_t cap = 16u;
	if (isBC) {
		const bool isBc1 = (fmt == DXGI_FORMAT_BC1_UNORM);
		if (w <= 128u && h <= 128u)      cap = compact ? 128u : 512u;
		else if (w <= 256u && h <= 256u) cap = compact ? 64u  : 256u;
		else if (w <= 512u && h <= 512u) cap = compact ? 32u  : (isBc1 ? 128u : 64u);
		else                             cap = (!compact && isBc1) ? 32u : 16u;
	} else {
		cap = (w <= 256u && h <= 256u) ? (compact ? 16u : 64u) : 16u;
	}

	constexpr uint64_t kDefaultPool = 512ull * 1024ull * 1024ull;
	constexpr uint64_t kCompactPool = 128ull * 1024ull * 1024ull;
	if (compact || (maxPoolBytes > 0ull && maxPoolBytes < kDefaultPool)) {
		const uint64_t poolCap = (maxPoolBytes > 0ull) ? maxPoolBytes : kCompactPool;
		const uint64_t share   = poolCap / 8ull;
		const uint64_t maxBucketBytes = (share > (2ull * 1024ull * 1024ull)) ? share : (2ull * 1024ull * 1024ull);
		const uint32_t minCap  = isBC ? 4u : 2u;
		const uint64_t perSlice = EstimateTexPoolBucketBytes(fmt, w, h, mips, 1u);
		while (cap > minCap && perSlice * static_cast<uint64_t>(cap) > maxBucketBytes)
			cap >>= 1u;
		if (perSlice * static_cast<uint64_t>(cap) > maxBucketBytes)
			return 0u;
	}
	return cap;
}

struct TexArrayHandle {
	static constexpr uint16_t kInvalidBucket = 0xFFFFu;
	uint16_t bucketId = kInvalidBucket;
	uint16_t sliceIdx = 0;

	bool Valid() const { return bucketId != kInvalidBucket; }
};

// [RenderThread] Texture2DArray pool bucketing power-of-2 BC1/BC2/BC3/BGRA8 textures
// by (DXGI_FORMAT, width, height, mipCount), up to 2048 slices per D3D11 array.
class TexArrayPool {
public:
	static constexpr uint32_t kMaxBuckets        = 256u;
	static constexpr uint32_t kMaxBucketsCompact = 128u;
	static constexpr uint32_t kMaxSlices         = 512u;
	static constexpr uint64_t kMaxPoolBytesDefault = 512ull * 1024ull * 1024ull;
	static constexpr uint64_t kMaxPoolBytesCompact = 128ull * 1024ull * 1024ull;
	static constexpr uint64_t kMaxMipGenBytes      = 192ull * 1024ull * 1024ull;

	static uint64_t EstimateBucketBytes(DXGI_FORMAT fmt, uint32_t w, uint32_t h, uint32_t mips, uint32_t cap) noexcept
	{
		return EstimateTexPoolBucketBytes(fmt, w, h, mips, cap);
	}

	void Init(ID3D11Device *dev, ID3D11DeviceContext *ctx, bool compact = false,
	          uint64_t maxBytesOverride = 0ull, uint32_t maxBucketsOverride = 0u);
	void SetMipGenPipeline(ID3D11VertexShader *vs, ID3D11PixelShader *ps, ID3D11SamplerState *smp,
	                       ID3D11BlendState *bs, ID3D11DepthStencilState *ds, ID3D11RasterizerState *rs);
	void Shutdown();
	void TrimUnused(bool aggressive = false);
	void SetAllocPaused(bool paused) noexcept { m_allocPaused = paused; }
	bool IsAllocPaused() const noexcept { return m_allocPaused; }
	bool IsEmpty() const noexcept { return m_buckets.empty() && m_entryUsed == 0u; }
	void BeginFrame();

	// Copies valid uploaded texture mips GPU-side into a matching Texture2DArray bucket (or returns invalid if non-arrayable).
	TexArrayHandle ResolveOrUpload(ID3D11Texture2D *srcTex, uint64_t uniqueKey, uint32_t contentRev, uint32_t validMips = 0);
	void           Evict(uint64_t uniqueKey);
	// [RenderThread, immediate context] Full-mip BGRA8 copy of one texture for draws outside the arrays; null in compact mode.
	bool                      CanBuildMippedCopy() const { return m_dev && m_ctx && !m_compact && m_mipVs && m_mipPs && m_mipSmp && m_mipBs && m_mipDs && m_mipRs; }
	ID3D11ShaderResourceView *BuildMippedCopy(ID3D11ShaderResourceView *srcSrv, uint32_t w, uint32_t h);

	uint32_t                  BucketCount() const { return static_cast<uint32_t>(m_buckets.size()); }
	uint64_t                  EstimatedBytes() const { return m_totalBytes; }
	uint64_t                  EstimatedMipGenBytes() const { return m_mipGenBytes; }
	ID3D11ShaderResourceView *BucketSrv(uint32_t bucketId) const;
	uint32_t                  Epoch() const { return m_epoch; }

private:
	struct BucketKey {
		DXGI_FORMAT fmt;
		uint16_t    w;
		uint16_t    h;
		uint16_t    mips;
		uint16_t    pad;

		bool operator==(const BucketKey &o) const
		{
			return fmt == o.fmt && w == o.w && h == o.h && mips == o.mips;
		}
	};

	struct Bucket {
		BucketKey                 key{};
		ID3D11Texture2D          *tex = nullptr;
		ID3D11ShaderResourceView *srv = nullptr;
		uint32_t                  capacity        = 0;
		uint32_t                  used            = 0;
		uint32_t                  emptySinceFrame = 0;
		uint64_t                  bytes           = 0;
		bool                      isMipGen        = false;
		std::vector<uint16_t>     freeSlices;
	};

	struct Entry {
		TexArrayHandle handle{};
		uint32_t       rev = 0;
		uint16_t       texMips = 0;
		uint16_t       pad = 0;
	};

	struct EntrySlot {
		uint64_t key   = 0;
		Entry    val{};
		uint8_t  state = 0; // 0=empty, 1=occupied, 2=tombstone
	};

	static size_t HashKey(uint64_t k)
	{
		k ^= k >> 30; k *= 0xBF58476D1CE4E5B9ull;
		k ^= k >> 27; k *= 0x94D049BB133111EBull;
		k ^= k >> 31;
		return static_cast<size_t>(k);
	}
	EntrySlot  *FindSlot(uint64_t key);
	void        InsertEntry(uint64_t key, const Entry &e);
	void        EraseSlot(EntrySlot *s);
	void        RehashEntries(size_t newCap);

	bool        AllocBucket(Bucket &b, uint32_t cap);
	void        CopyMipsToSlice(const Bucket &b, uint16_t slice, ID3D11Texture2D *srcTex);
	bool        CopyWithGpuMipGen(const Bucket &b, uint16_t slice, ID3D11Texture2D *srcTex, DXGI_FORMAT srcFmt);
	template <typename AfterMips>
	void        RenderMipChain(ID3D11ShaderResourceView *srcSrv, ID3D11RenderTargetView *rtv, ID3D11ShaderResourceView *mipSrv,
	                           uint32_t w, uint32_t h, AfterMips &&afterMips);
	void        ReleaseMipScratch();

	ID3D11Device                          *m_dev = nullptr;
	ID3D11DeviceContext                   *m_ctx = nullptr;
	ID3D11VertexShader                    *m_mipVs   = nullptr;
	ID3D11PixelShader                     *m_mipPs   = nullptr;
	ID3D11SamplerState                    *m_mipSmp  = nullptr;
	ID3D11BlendState                      *m_mipBs   = nullptr;
	ID3D11DepthStencilState               *m_mipDs   = nullptr;
	ID3D11RasterizerState                 *m_mipRs   = nullptr;
	ID3D11Texture2D                       *m_mipTex  = nullptr;
	ID3D11RenderTargetView                *m_mipRtv  = nullptr;
	ID3D11ShaderResourceView              *m_mipSrv  = nullptr;
	uint16_t                               m_mipW = 0, m_mipH = 0, m_mipLvls = 0;
	std::vector<Bucket>                    m_buckets;
	std::vector<EntrySlot>                 m_entrySlots;
	uint32_t                               m_entryUsed       = 0;
	uint32_t                               m_entryTombs      = 0;
	uint32_t                               m_epoch           = 1;
	uint32_t                               m_frameNum        = 0;
	uint32_t                               m_framePromotions = 0;
	uint32_t                               m_frameGrows      = 0;
	bool                                   m_compact         = false;
	bool                                   m_allocPaused     = false;
	uint64_t                               m_maxBytesOverride = 0;
	uint32_t                               m_maxBucketsOverride = 0;
	uint64_t                               m_totalBytes      = 0;
	uint64_t                               m_mipGenBytes     = 0;
	uint64_t                               m_lastKey         = 0;
	uint32_t                               m_lastRev         = 0;
	uint32_t                               m_lastValidMips   = 0xFFFFFFFFu;
	TexArrayHandle                         m_lastHandle{};
};

} // namespace mc::gfx
