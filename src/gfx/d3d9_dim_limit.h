// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// Upper bound matching D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION (16384 on FL 11.0+ GPUs) and clamped in
// ApplyBridgeCapsOverrides so GetDeviceCaps and surface creation always agree while still rejecting
// gigabyte/overflow dimensions (e.g. 20000x20000 or 65536x65540).
inline constexpr uint32_t kMaxTextureDim = 16384u;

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
