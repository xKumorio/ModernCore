// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Internal implementation header included exclusively by src/gfx/font_atlas.cpp (after ID3DXFontRaw & GlyphInfo).
#pragma once

#include "glyph_scratch_size.h"

// Shared per-(device, font-descriptor) glyph atlas core: lets transient ID3DXFont bursts
// (e.g. Arizona SetObjectMaterialText creating/destroying 10-21 identical fonts per frame)
// reuse rasterized glyphs & GPU atlas with zero GDI/LockRect churn.
class FontAtlasCore {
public:
	FontAtlasCore(IDirect3DDevice9 *dev, const TEXTMETRICW &tm)
		: m_dev(dev), m_tm(tm), m_lineHeight((std::max)(1, static_cast<int>(tm.tmHeight)))
	{}

	~FontAtlasCore()
	{
		ReleaseAtlasLocked();
		for (auto &fb : m_fallbackFonts) {
			if (fb) { DeleteObject(fb); fb = nullptr; }
		}
	}

	int LineHeight() const noexcept { return m_lineHeight; }
	void MarkInvalidated() noexcept { m_atlasInvalidated.store(true, std::memory_order_relaxed); }

	bool HasLiveAtlasTex() const noexcept { return m_hasAtlasTex.load(std::memory_order_acquire); }
	size_t EstimatedAtlasBytes() const noexcept { return m_atlasBytes.load(std::memory_order_relaxed); }

	void Lock() noexcept { AcquireSRWLockExclusive(&m_lock); }
	void Unlock() noexcept { ReleaseSRWLockExclusive(&m_lock); }

	IDirect3DTexture9 *AtlasTexLocked() const noexcept { return m_atlasTex; }

	void ConsumeInvalidationLocked()
	{
		if (m_atlasInvalidated.load(std::memory_order_relaxed) &&
		    m_atlasInvalidated.exchange(false, std::memory_order_relaxed))
			ReleaseAtlasLocked();
	}

	void BeginBatchLocked()
	{
		m_pending.clear();
		m_pendingAlpha.clear();
		m_batchPenX = m_penX;
		m_batchPenY = m_penY;
		m_batchRowH = m_rowH;
	}

	const GlyphInfo *FindGlyphLocked(wchar_t ch) const noexcept
	{
		if (ch < 128u && m_fastAscii[ch]) return m_fastAscii[ch];
		if (ch >= 0x0400u && ch < 0x0460u && m_fastCyr[ch - 0x0400u])
			return m_fastCyr[ch - 0x0400u]->missing ? nullptr : m_fastCyr[ch - 0x0400u];
		auto it = m_glyphs.find(ch);
		if (it == m_glyphs.end()) return nullptr;
		return it->second.missing ? nullptr : &it->second;
	}

	const GlyphInfo *GetOrRasterizeGlyphLocked(ID3DXFontRaw *real, wchar_t ch)
	{
		if (ch < 128u && m_fastAscii[ch])
			return m_fastAscii[ch];
		if (ch >= 0x0400u && ch < 0x0460u && m_fastCyr[ch - 0x0400u])
			return m_fastCyr[ch - 0x0400u]->missing ? nullptr : m_fastCyr[ch - 0x0400u];

		auto cacheAndReturn = [&](const GlyphInfo &val) -> const GlyphInfo * {
			const GlyphInfo *ptr = &(m_glyphs[ch] = val);
			if (ch < 128u) m_fastAscii[ch] = ptr;
			else if (ch >= 0x0400u && ch < 0x0460u) m_fastCyr[ch - 0x0400u] = ptr;
			return ptr;
		};

		auto it = m_glyphs.find(ch);
		if (it != m_glyphs.end()) {
			if (ch < 128u) m_fastAscii[ch] = &it->second;
			else if (ch >= 0x0400u && ch < 0x0460u) m_fastCyr[ch - 0x0400u] = &it->second;
			return it->second.missing ? nullptr : &it->second;
		}

		HDC realDc = real ? real->GetDC() : nullptr;
		if (!realDc) return nullptr;
		// Space / NBSP never produce inked pixels: measure advance directly on realDc without DIB/GdiFlush/atlas I/O.
		if (ch == L' ' || ch == 0x00A0u) {
			GlyphInfo gi{};
			static constexpr MAT2 kIdentMat2 = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
			GLYPHMETRICS gm{};
			ABC abc{};
			SIZE sz{};
			if (GetGlyphOutlineW(realDc, ch, GGO_METRICS, &gm, 0u, nullptr, &kIdentMat2) != GDI_ERROR && gm.gmCellIncX > 0)
				gi.advance = gm.gmCellIncX;
			else if (GetCharABCWidthsW(realDc, ch, ch, &abc))
				gi.advance = abc.abcA + static_cast<int>(abc.abcB) + abc.abcC;
			else if (GetTextExtentPoint32W(realDc, &ch, 1, &sz))
				gi.advance = sz.cx;
			return cacheAndReturn(gi);
		}
		HFONT hfont = static_cast<HFONT>(GetCurrentObject(realDc, OBJ_FONT));
		if (!hfont) return nullptr;

		const int padX  = (std::max)(10, m_lineHeight / 3);
		const int padY  = (std::max)(4,  m_lineHeight / 6);
		const int needW = (std::max)(64, static_cast<int>(m_tm.tmMaxCharWidth) + padX * 2 + 8);
		const int needH = (std::max)(64, static_cast<int>(m_tm.tmHeight) + padY * 2 + 8);
		if (!mc::gfx::GlyphScratchFor(needW, needH).fits) return nullptr;
		if (!g_sharedGlyphDib.LockAndEnsure(needW, needH)) {
			Diag().fontGdiErr.fetch_add(1u, std::memory_order_relaxed);
			return nullptr;
		}

		HDC memDc = g_sharedGlyphDib.Dc();
		HGDIOBJ prevF = SelectObject(memDc, hfont);
		if (!prevF || prevF == HGDI_ERROR) {
			g_sharedGlyphDib.Unlock();
			Diag().fontGdiErr.fetch_add(1u, std::memory_order_relaxed);
			return nullptr;
		}

		// Rasterize missing Unicode glyphs (e.g. '№', '★', '•', '➔', '₽') via a cached GDI fallback font chain
		// so they stay inside our atlas instead of triggering 16-21ms TextShaping.dll/GDI fallbacks (#390502).
		if (ch > 0x7Fu) {
			WORD gIdx = 0u;
			if (GetGlyphIndicesW(memDc, &ch, 1, &gIdx, GGI_MARK_NONEXISTING_GLYPHS) == 1u && gIdx == 0xFFFFu) {
				bool fbHasGlyph = false;
				for (size_t fi = 0u; fi < kFallbackFontCount; ++fi) {
					HFONT fb = EnsureFallbackFontLocked(fi);
					if (!fb) continue;
					SelectObject(memDc, fb);
					WORD fbIdx = 0u;
					if (GetGlyphIndicesW(memDc, &ch, 1, &fbIdx, GGI_MARK_NONEXISTING_GLYPHS) == 1u && fbIdx != 0xFFFFu) {
						fbHasGlyph = true;
						break;
					}
				}
				if (!fbHasGlyph) {
					SelectObject(memDc, prevF);
					g_sharedGlyphDib.Unlock();
					GlyphInfo miss{};
					miss.missing = true;
					cacheAndReturn(miss);
					return nullptr;
				}
			}
		}

		GlyphInfo gi{};
		static constexpr MAT2 kIdentMat2 = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
		GLYPHMETRICS gm{};
		ABC abc{};
		if (GetGlyphOutlineW(memDc, ch, GGO_METRICS, &gm, 0u, nullptr, &kIdentMat2) != GDI_ERROR && gm.gmCellIncX > 0) {
			gi.advance = gm.gmCellIncX;
		} else if (GetCharABCWidthsW(memDc, ch, ch, &abc)) {
			gi.advance = abc.abcA + static_cast<int>(abc.abcB) + abc.abcC;
		} else {
			SIZE sz{};
			if (GetTextExtentPoint32W(memDc, &ch, 1, &sz))
				gi.advance = sz.cx;
		}

		const uint32_t *dibBits = g_sharedGlyphDib.Bits();
		const int dibW  = g_sharedGlyphDib.Width();
		const int dibH  = g_sharedGlyphDib.Height();
		const int scanW = (std::min)(dibW, needW);
		const int scanH = (std::min)(dibH, needH);
		const RECT clipRect{ 0, 0, scanW, scanH };

		g_sharedGlyphDib.ClearDirtyRows();
		const BOOL drew = ExtTextOutW(memDc, padX, padY, ETO_CLIPPED, &clipRect, &ch, 1, nullptr);
		const BOOL flushed = drew && GdiFlush();
		SelectObject(memDc, prevF);
		if (!flushed) {
			g_sharedGlyphDib.Unlock();
			Diag().fontGdiErr.fetch_add(1u, std::memory_order_relaxed);
			return nullptr;
		}

		// Scan only the active [0..scanW) x [0..scanH) region so a 1024x1024 giant-font DIB
		// does not force small 12px chat/nametag glyphs to scan 4 MB of zeroed pixels.
		int minX = scanW, minY = scanH, maxX = -1, maxY = -1;
		constexpr uint64_t kRgbPairMask = 0x00FFFFFF00FFFFFFull;
		for (int y = 0; y < scanH; ++y) {
			const uint32_t *row = dibBits + static_cast<size_t>(y) * static_cast<size_t>(dibW);
			int x = 0;
			for (; x + 1 < scanW; x += 2) {
				uint64_t pair = 0;
				memcpy(&pair, row + x, sizeof(pair));
				if ((pair & kRgbPairMask) == 0u) continue;
				if ((row[x] & 0x00FFFFFFu) != 0u) {
					if (x < minX) minX = x;
					if (x > maxX) maxX = x;
					if (y < minY) minY = y;
					if (y > maxY) maxY = y;
				}
				if ((row[x + 1] & 0x00FFFFFFu) != 0u) {
					if (x + 1 < minX) minX = x + 1;
					if (x + 1 > maxX) maxX = x + 1;
					if (y < minY) minY = y;
					if (y > maxY) maxY = y;
				}
			}
			if (x < scanW && (row[x] & 0x00FFFFFFu) != 0u) {
				if (x < minX) minX = x;
				if (x > maxX) maxX = x;
				if (y < minY) minY = y;
				if (y > maxY) maxY = y;
			}
		}
		if (maxX < minX || maxY < minY) {
			g_sharedGlyphDib.Unlock();
			return cacheAndReturn(gi);
		}
		g_sharedGlyphDib.MarkDirtyRows(minY, maxY);

		const uint32_t gw = static_cast<uint32_t>(maxX - minX + 1);
		const uint32_t gh = static_cast<uint32_t>(maxY - minY + 1);
		const uint32_t pixOff = static_cast<uint32_t>(m_pendingAlpha.size());
		m_pendingAlpha.resize(static_cast<size_t>(pixOff) + static_cast<size_t>(gw) * gh);
		uint8_t *alphaDst = m_pendingAlpha.data() + pixOff;
		for (uint32_t y = 0; y < gh; ++y) {
			const uint32_t *src = dibBits + static_cast<size_t>(minY + static_cast<int>(y)) * static_cast<size_t>(dibW) + static_cast<size_t>(minX);
			uint8_t *dstRow = alphaDst + static_cast<size_t>(y) * gw;
			for (uint32_t x = 0; x < gw; ++x) {
				const uint32_t p = src[x];
				const uint32_t r = (p >> 16) & 0xFFu;
				const uint32_t g = (p >>  8) & 0xFFu;
				const uint32_t b =  p        & 0xFFu;
				dstRow[x] = static_cast<uint8_t>((77u * r + 150u * g + 29u * b + 128u) >> 8);
			}
		}
		g_sharedGlyphDib.Unlock();

		if (!EnsureAtlasLocked()) {
			m_pendingAlpha.resize(pixOff);
			return nullptr;
		}
		if (gw + 2u >= m_atlasW || gh + 2u >= m_atlasH) {
			if (!FlushPendingBatchLocked() || !GrowAtlasLocked() || gw + 2u >= m_atlasW || gh + 2u >= m_atlasH) {
				m_pendingAlpha.resize(pixOff);
				return nullptr;
			}
		}
		if (m_penX + gw + 2u >= m_atlasW) {
			m_penX = 1;
			m_penY += m_rowH + 2u;
			m_rowH = 0;
		}
		if (m_penY + gh + 2u >= m_atlasH) {
			if (!FlushPendingBatchLocked() || !GrowAtlasLocked() || m_penY + gh + 2u >= m_atlasH) {
				m_pendingAlpha.resize(pixOff);
				return nullptr;
			}
		}

		const uint32_t gx = m_penX, gy = m_penY;
		m_penX += gw + 2u;
		if (gh > m_rowH) m_rowH = gh;

		m_pending.push_back({ ch, gx, gy, gw, gh, pixOff });

		gi.u0        = static_cast<float>(gx) / static_cast<float>(m_atlasW);
		gi.v0        = static_cast<float>(gy) / static_cast<float>(m_atlasH);
		gi.u1        = static_cast<float>(gx + gw) / static_cast<float>(m_atlasW);
		gi.v1        = static_cast<float>(gy + gh) / static_cast<float>(m_atlasH);
		gi.srcRect   = { static_cast<LONG>(gx), static_cast<LONG>(gy),
		                 static_cast<LONG>(gx + gw), static_cast<LONG>(gy + gh) };
		gi.bearingX  = minX - padX;
		gi.bearingY  = minY - padY;
		gi.w         = static_cast<int>(gw);
		gi.h         = static_cast<int>(gh);
		gi.hasPixels = true;
		return cacheAndReturn(gi);
	}

	bool FlushPendingBatchLocked()
	{
		if (m_pending.empty()) return true;
		if (!m_atlasTex) {
			RollbackPendingBatchLocked();
			return false;
		}
		LONG minX = static_cast<LONG>(m_atlasW), minY = static_cast<LONG>(m_atlasH);
		LONG maxX = 0, maxY = 0;
		for (const auto &g : m_pending) {
			minX = (std::min)(minX, static_cast<LONG>(g.x - 1u));
			minY = (std::min)(minY, static_cast<LONG>(g.y - 1u));
			maxX = (std::max)(maxX, static_cast<LONG>(g.x + g.w + 1u));
			maxY = (std::max)(maxY, static_cast<LONG>(g.y + g.h + 1u));
		}
		const RECT box{ minX, minY, maxX, maxY };
		const bool ok = WriteAtlasRegionLocked(box, [&](const D3DLOCKED_RECT &lr) {
			auto *base = static_cast<uint8_t *>(lr.pBits);
			for (const auto &g : m_pending) {
				const LONG ox = static_cast<LONG>(g.x - 1u) - box.left;
				const LONG oy = static_cast<LONG>(g.y - 1u) - box.top;
				const size_t padRowBytes = static_cast<size_t>(g.w + 2u) * 4u;
				auto rowPtr = [&](LONG ry) -> uint32_t * {
					return reinterpret_cast<uint32_t *>(base + static_cast<size_t>(oy + ry) * static_cast<size_t>(lr.Pitch)) + ox;
				};
				memset(rowPtr(0), 0, padRowBytes);
				memset(rowPtr(static_cast<LONG>(g.h + 1u)), 0, padRowBytes);
				const uint8_t *alphaSrc = m_pendingAlpha.data() + g.pixOff;
				for (uint32_t y = 0; y < g.h; ++y) {
					uint32_t *dst = rowPtr(static_cast<LONG>(y + 1u));
					const uint8_t *aRow = alphaSrc + static_cast<size_t>(y) * g.w;
					dst[0] = 0u;
					for (uint32_t x = 0; x < g.w; ++x)
						dst[x + 1u] = (static_cast<uint32_t>(aRow[x]) << 24u) | 0x00FFFFFFu;
					dst[g.w + 1u] = 0u;
					if (!m_atlasCpu.empty()) {
						memcpy(m_atlasCpu.data() + static_cast<size_t>(g.y + y) * m_atlasW + g.x,
						       dst + 1u, static_cast<size_t>(g.w) * 4u);
					}
				}
			}
		});
		if (!ok) {
			RollbackPendingBatchLocked();
			return false;
		}
		m_pending.clear();
		m_pendingAlpha.clear();
		m_batchPenX = m_penX;
		m_batchPenY = m_penY;
		m_batchRowH = m_rowH;
		return true;
	}

	void RollbackPendingBatchLocked()
	{
		for (const auto &g : m_pending) {
			if (g.ch < 128u) m_fastAscii[g.ch] = nullptr;
			else if (g.ch >= 0x0400u && g.ch < 0x0460u) m_fastCyr[g.ch - 0x0400u] = nullptr;
			m_glyphs.erase(g.ch);
		}
		m_pending.clear();
		m_pendingAlpha.clear();
		m_penX = m_batchPenX;
		m_penY = m_batchPenY;
		m_rowH = m_batchRowH;
	}

private:
	struct PendingGlyph {
		wchar_t  ch;
		uint32_t x, y, w, h;
		uint32_t pixOff;
	};

	HFONT EnsureFallbackFontLocked(size_t idx)
	{
		if (idx >= kFallbackFontCount) return nullptr;
		if (m_fallbackFonts[idx] || m_fallbackTried[idx]) return m_fallbackFonts[idx];
		m_fallbackTried[idx] = true;
		static constexpr const wchar_t *kFallbackFaces[kFallbackFontCount] = {
			L"Segoe UI", L"Segoe UI Symbol", L"Arial", L"Cambria Math"
		};
		const int h = (m_tm.tmHeight > 0) ? -static_cast<int>(m_tm.tmHeight - m_tm.tmInternalLeading) : -14;
		const int w = (m_tm.tmWeight > 0) ? static_cast<int>(m_tm.tmWeight) : FW_NORMAL;
		m_fallbackFonts[idx] = CreateFontW(h, 0, 0, 0, w, m_tm.tmItalic ? TRUE : FALSE, FALSE, FALSE,
		                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                                   ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, kFallbackFaces[idx]);
		return m_fallbackFonts[idx];
	}

	void ReleaseAtlasLocked()
	{
		if (m_atlasTex) { m_atlasTex->Release(); m_atlasTex = nullptr; }
		m_hasAtlasTex.store(false, std::memory_order_release);
		m_atlasBytes.store(0u, std::memory_order_relaxed);
		std::vector<uint32_t>().swap(m_atlasCpu);
		m_atlasW = 0; m_atlasH = 0;
		m_glyphs.clear();
		memset(m_fastAscii, 0, sizeof(m_fastAscii));
		memset(m_fastCyr, 0, sizeof(m_fastCyr));
		m_pending.clear();
		m_pendingAlpha.clear();
		m_penX = 1; m_penY = 1; m_rowH = 0;
		m_batchPenX = 1; m_batchPenY = 1; m_batchRowH = 0;
	}

	uint32_t InitialAtlasDim() const noexcept
	{
		if (m_lineHeight <= 36) return 256u;
		if (m_lineHeight <= 72) return 512u;
		return kMaxAtlasDim;
	}

	bool EnsureAtlasLocked()
	{
		if (m_atlasTex) return true;
		if (!m_dev) return false;
		const uint32_t dim = InitialAtlasDim();
		if (FAILED(m_dev->CreateTexture(dim, dim, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &m_atlasTex, nullptr)))
			return false;
		m_atlasW = dim;
		m_atlasH = dim;
		m_hasAtlasTex.store(true, std::memory_order_release);
		m_atlasBytes.store(static_cast<size_t>(dim) * dim * 4u, std::memory_order_relaxed);
		if (dim < kMaxAtlasDim) m_atlasCpu.assign(static_cast<size_t>(dim) * dim, 0u);
		else std::vector<uint32_t>().swap(m_atlasCpu);
		return true;
	}

	bool GrowAtlasLocked()
	{
		if (!m_dev || !m_atlasTex || m_atlasW >= kMaxAtlasDim || m_atlasCpu.size() != static_cast<size_t>(m_atlasW) * m_atlasH)
			return false;
		const uint32_t oldW = m_atlasW, oldH = m_atlasH;
		const uint32_t newDim = (std::min)(kMaxAtlasDim, oldW * 2u);
		IDirect3DTexture9 *newTex = nullptr;
		if (FAILED(m_dev->CreateTexture(newDim, newDim, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &newTex, nullptr)))
			return false;
		const RECT copyRect{ 0, 0, static_cast<LONG>(oldW), static_cast<LONG>(oldH) };
		D3DLOCKED_RECT lr{};
		bool ok = SUCCEEDED(newTex->LockRect(0, &lr, &copyRect, 0));
		if (ok) {
			const bool writable = lr.pBits && lr.Pitch >= static_cast<INT>(oldW * 4u);
			if (writable) {
				for (uint32_t y = 0; y < oldH; ++y) {
					memcpy(static_cast<uint8_t *>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch,
					       m_atlasCpu.data() + static_cast<size_t>(y) * oldW, oldW * 4u);
				}
			}
			ok = SUCCEEDED(newTex->UnlockRect(0)) && writable;
		}
		if (!ok) {
			newTex->Release();
			return false;
		}
		m_atlasTex->Release();
		m_atlasTex = newTex;
		m_atlasBytes.store(static_cast<size_t>(newDim) * newDim * 4u, std::memory_order_relaxed);
		if (newDim < kMaxAtlasDim) {
			std::vector<uint32_t> grown(static_cast<size_t>(newDim) * newDim, 0u);
			for (uint32_t y = 0; y < oldH; ++y) {
				memcpy(grown.data() + static_cast<size_t>(y) * newDim,
				       m_atlasCpu.data() + static_cast<size_t>(y) * oldW, oldW * 4u);
			}
			m_atlasCpu.swap(grown);
		} else {
			std::vector<uint32_t>().swap(m_atlasCpu);
		}
		const float uvScale = static_cast<float>(oldW) / static_cast<float>(newDim);
		for (auto &kv : m_glyphs) {
			if (!kv.second.hasPixels) continue;
			kv.second.u0 *= uvScale; kv.second.u1 *= uvScale;
			kv.second.v0 *= uvScale; kv.second.v1 *= uvScale;
		}
		m_atlasW = newDim;
		m_atlasH = newDim;
		m_penX   = 1;
		m_penY   = oldH + 1u;
		m_rowH   = 0;
		m_batchPenX = m_penX;
		m_batchPenY = m_penY;
		m_batchRowH = m_rowH;
		return true;
	}

	template<class WritePixels>
	bool WriteAtlasRegionLocked(const RECT &rect, WritePixels write)
	{
		D3DLOCKED_RECT lr{};
		if (FAILED(m_atlasTex->LockRect(0, &lr, &rect, 0))) return false;
		const bool writable = lr.pBits && lr.Pitch >= (rect.right - rect.left) * 4;
		if (writable) write(lr);
		const HRESULT hr = m_atlasTex->UnlockRect(0);
		return writable && SUCCEEDED(hr);
	}

	SRWLOCK                                 m_lock = SRWLOCK_INIT;
	IDirect3DDevice9                       *m_dev; // non-owning; cache evicted before device destruction
	TEXTMETRICW                             m_tm{};
	int                                     m_lineHeight = 16;
	bool                                    m_fallbackTried[kFallbackFontCount]{};
	HFONT                                   m_fallbackFonts[kFallbackFontCount]{};
	IDirect3DTexture9                      *m_atlasTex   = nullptr;
	std::atomic<bool>                       m_hasAtlasTex{ false };
	std::atomic<size_t>                     m_atlasBytes{ 0u };
	std::vector<uint32_t>                   m_atlasCpu;
	uint32_t                                m_atlasW     = 0;
	uint32_t                                m_atlasH     = 0;
	uint32_t                                m_penX = 1, m_penY = 1, m_rowH = 0;
	uint32_t                                m_batchPenX = 1, m_batchPenY = 1, m_batchRowH = 0;
	std::atomic<bool>                       m_atlasInvalidated{ false }; // [Atomic: device loss callback -> draw]
	std::unordered_map<wchar_t, GlyphInfo>  m_glyphs;
	const GlyphInfo                        *m_fastAscii[128] = {};
	const GlyphInfo                        *m_fastCyr[96]    = {};
	std::vector<PendingGlyph>               m_pending;
	std::vector<uint8_t>                    m_pendingAlpha;
};
