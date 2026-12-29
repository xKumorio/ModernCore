// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>

namespace mc::gfx {

// One shared GDI scratch DIB rasterizes every glyph, so it has to cover the largest ID3DXFont in use.
// The old 384x256 cap rejected the big 3D-label fonts and sent them into 16-21 ms TextShaping/GDI
// fallbacks; 1024x1024 (4 MB, allocated only when such a font asks for it) covers them instead.
inline constexpr int kGlyphScratchMinW = 128;
inline constexpr int kGlyphScratchMinH = 128;
inline constexpr int kGlyphScratchMaxW = 1024;
inline constexpr int kGlyphScratchMaxH = 1024;

struct GlyphScratchSize {
	int  w    = 0;
	int  h    = 0;
	bool fits = false; // false: the request is past the cap, so the caller must reject instead of clipping
};

// Shared by the glyph cache and the DIB allocator so a request is never silently cut to a smaller raster.
inline GlyphScratchSize GlyphScratchFor(int needW, int needH) noexcept
{
	GlyphScratchSize out{};
	out.fits = needW > 0 && needH > 0 && needW <= kGlyphScratchMaxW && needH <= kGlyphScratchMaxH;
	out.w    = (std::clamp)(needW, kGlyphScratchMinW, kGlyphScratchMaxW);
	out.h    = (std::clamp)(needH, kGlyphScratchMinH, kGlyphScratchMaxH);
	return out;
}

// Monotonic per-axis growth for the shared DIB: preserves existing dimensions when alternating
// between wide-short and narrow-tall fonts so CreateDIBSection does not thrash.
inline GlyphScratchSize GlyphScratchGrow(int curW, int curH, int needW, int needH) noexcept
{
	GlyphScratchSize out = GlyphScratchFor(needW, needH);
	if (!out.fits) return out;
	out.w = (std::clamp)((std::max)(curW, out.w), kGlyphScratchMinW, kGlyphScratchMaxW);
	out.h = (std::clamp)((std::max)(curH, out.h), kGlyphScratchMinH, kGlyphScratchMaxH);
	return out;
}

} // namespace mc::gfx
