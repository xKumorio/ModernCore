// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DCAPS9.MaxTextureWidth/Height as reported by GetDeviceCaps (src/gfx/d3d11_caps_fill.cpp).
// A D3D9 runtime rejects a surface outside its own advertised caps, and every caller is written
// against that contract, so silently accepting a bigger one is not a feature: CreateOffscreenPlainSurface
// with such a size used to hand back a surface whose CPU buffer alone would be gigabytes.
inline constexpr uint32_t kMaxTextureDim = 8192u;

// Full contract, including the zero case D3D9 also refuses. Callers that keep their historical
// "0 means 1" clamp call IsOversizeDim after clamping instead, so a sloppy 0 cannot become an error.
inline bool IsValidSurfaceDim(uint32_t w, uint32_t h) noexcept
{
	return w >= 1u && h >= 1u && w <= kMaxTextureDim && h <= kMaxTextureDim;
}

inline bool IsOversizeDim(uint32_t w, uint32_t h) noexcept
{
	return w > kMaxTextureDim || h > kMaxTextureDim;
}

} // namespace mc::gfx
