// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "glyph_scratch_size.h"

namespace mc::gfx {

struct FontAtlasKey {
	const void *dev             = nullptr;
	int32_t     height          = 0;
	uint32_t    width           = 0;
	uint32_t    weight          = 0;
	uint8_t     italic          = 0;
	uint8_t     charSet         = 0;
	uint8_t     outputPrecision = 0;
	uint8_t     quality         = 0;
	uint8_t     pitchAndFamily  = 0;
	wchar_t     faceName[32]    = {};

	bool operator==(const FontAtlasKey &o) const noexcept
	{
		return dev == o.dev && height == o.height && width == o.width && weight == o.weight &&
		       italic == o.italic && charSet == o.charSet && outputPrecision == o.outputPrecision &&
		       quality == o.quality && pitchAndFamily == o.pitchAndFamily &&
		       memcmp(faceName, o.faceName, sizeof(faceName)) == 0;
	}
};

struct FontAtlasKeyHash {
	size_t operator()(const FontAtlasKey &k) const noexcept
	{
		uint64_t h = 14695981039346656037ull;
		const auto mix = [&](const void *p, size_t n) {
			const auto *b = static_cast<const uint8_t *>(p);
			for (size_t i = 0; i < n; ++i) {
				h ^= b[i];
				h *= 1099511628211ull;
			}
		};
		mix(&k.dev, sizeof(k.dev));
		mix(&k.height, sizeof(k.height));
		mix(&k.width, sizeof(k.width));
		mix(&k.weight, sizeof(k.weight));
		mix(&k.italic, sizeof(k.italic));
		mix(&k.charSet, sizeof(k.charSet));
		mix(&k.outputPrecision, sizeof(k.outputPrecision));
		mix(&k.quality, sizeof(k.quality));
		mix(&k.pitchAndFamily, sizeof(k.pitchAndFamily));
		mix(k.faceName, sizeof(k.faceName));
		return static_cast<size_t>(h ^ (h >> 32u));
	}
};

inline void NormalizeFontFaceLower(wchar_t (&dst)[32], const wchar_t *src) noexcept
{
	memset(dst, 0, sizeof(dst));
	if (!src) return;
	for (size_t i = 0; i < 31u && src[i] != L'\0'; ++i) {
		wchar_t c = src[i];
		if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + (L'a' - L'A'));
		dst[i] = c;
	}
}

// Single process-wide reusable GDI scratch DIB for glyph rasterization (eliminates per-font
// CreateCompatibleDC + CreateDIBSection kernel churn during transient ID3DXFont bursts).
class SharedGlyphDib {
public:
	bool LockAndEnsure(int needW, int needH) noexcept
	{
		// Past the cap the glyph cache rejects the request; never rasterize into a smaller DIB than asked.
		if (!GlyphScratchFor(needW, needH).fits) return false;
		AcquireSRWLockExclusive(&m_lock);
		if (m_dc && m_dib && m_bits && m_w >= needW && m_h >= needH)
			return true;
		const GlyphScratchSize grown = GlyphScratchGrow(m_w, m_h, needW, needH);
		ReleaseLocked();
		const int allocW = grown.w;
		const int allocH = grown.h;
		m_dc = CreateCompatibleDC(nullptr);
		if (!m_dc) {
			ReleaseSRWLockExclusive(&m_lock);
			return false;
		}
		BITMAPINFO bmi{};
		bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
		bmi.bmiHeader.biWidth       = allocW;
		bmi.bmiHeader.biHeight      = -allocH; // top-down
		bmi.bmiHeader.biPlanes      = 1;
		bmi.bmiHeader.biBitCount    = 32;
		bmi.bmiHeader.biCompression = BI_RGB;
		void *bits = nullptr;
		m_dib = CreateDIBSection(m_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (!m_dib || !bits) {
			ReleaseLocked();
			ReleaseSRWLockExclusive(&m_lock);
			return false;
		}
		m_oldDib = SelectObject(m_dc, m_dib);
		m_bits   = static_cast<uint32_t *>(bits);
		m_w      = allocW;
		m_h      = allocH;
		m_dirtyY0 = 0;
		m_dirtyY1 = -1;
		SetBkMode(m_dc, TRANSPARENT);
		SetTextColor(m_dc, RGB(255, 255, 255));
		SetBkColor(m_dc, RGB(0, 0, 0));
		SetTextAlign(m_dc, TA_TOP | TA_LEFT);
		return true;
	}

	void ClearDirtyRows() noexcept
	{
		if (m_dirtyY1 >= m_dirtyY0 && m_bits && m_w > 0 && m_h > 0) {
			const int cy0 = (std::max)(0, m_dirtyY0);
			const int cy1 = (std::min)(m_h - 1, m_dirtyY1);
			if (cy1 >= cy0) {
				memset(m_bits + static_cast<size_t>(cy0) * static_cast<size_t>(m_w), 0,
				       static_cast<size_t>(cy1 - cy0 + 1) * static_cast<size_t>(m_w) * 4u);
			}
			m_dirtyY0 = 0;
			m_dirtyY1 = -1;
		}
	}

	void MarkDirtyRows(int y0, int y1) noexcept { m_dirtyY0 = y0; m_dirtyY1 = y1; }
	void Unlock() noexcept { ReleaseSRWLockExclusive(&m_lock); }

	void ReleaseAll() noexcept
	{
		AcquireSRWLockExclusive(&m_lock);
		ReleaseLocked();
		ReleaseSRWLockExclusive(&m_lock);
	}

	HDC       Dc() const noexcept { return m_dc; }
	uint32_t *Bits() const noexcept { return m_bits; }
	int       Width() const noexcept { return m_w; }
	int       Height() const noexcept { return m_h; }

private:
	void ReleaseLocked() noexcept
	{
		if (m_dc) {
			if (m_oldDib) SelectObject(m_dc, m_oldDib);
			DeleteDC(m_dc);
			m_dc = nullptr;
		}
		if (m_dib) {
			DeleteObject(m_dib);
			m_dib = nullptr;
		}
		m_oldDib  = nullptr;
		m_bits    = nullptr;
		m_w       = 0;
		m_h       = 0;
		m_dirtyY0 = 0;
		m_dirtyY1 = -1;
	}

	SRWLOCK   m_lock    = SRWLOCK_INIT;
	HDC       m_dc      = nullptr;
	HBITMAP   m_dib     = nullptr;
	HGDIOBJ   m_oldDib  = nullptr;
	uint32_t *m_bits    = nullptr;
	int       m_w       = 0;
	int       m_h       = 0;
	int       m_dirtyY0 = 0;
	int       m_dirtyY1 = -1;
};

} // namespace mc::gfx
