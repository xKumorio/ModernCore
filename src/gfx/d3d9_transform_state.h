// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DTS_* values, duplicated as numbers so this header stays usable without d3d9types.h
// (the regression test builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DTSView        = 2u;   // D3DTS_VIEW
inline constexpr uint32_t kD3DTSProjection  = 3u;   // D3DTS_PROJECTION
inline constexpr uint32_t kD3DTSTexture0    = 16u;  // D3DTS_TEXTURE0
inline constexpr uint32_t kD3DTSTexture7    = 23u;  // D3DTS_TEXTURE7
inline constexpr uint32_t kD3DTSWorld0     = 256u;  // D3DTS_WORLD / D3DTS_WORLDMATRIX(0)
inline constexpr uint32_t kD3DTSWorld3     = 259u;  // D3DTS_WORLDMATRIX(3)
inline constexpr uint32_t kD3DTSWorld255   = 511u;  // D3DTS_WORLDMATRIX(255) (D3D9 indexed vertex blending range)

// D3D9 knows exactly these transform slots. GetTransform used to answer D3D_OK with an identity matrix
// for anything else, which is indistinguishable from a real, untouched transform, and SetTransform
// accepted the state and stored nothing. The bridge only simulates world/view/projection and the four
// FFP texture stages, but the remaining slots (D3DTS_TEXTURE4..7 and D3DTS_WORLDMATRIX(1..255)) are legal
// D3D9 arguments and must stay accepted.
inline bool IsValidTransformState(uint32_t state) noexcept
{
	if (state == kD3DTSView || state == kD3DTSProjection) return true;
	if (state >= kD3DTSTexture0 && state <= kD3DTSTexture7) return true;
	return state >= kD3DTSWorld0 && state <= kD3DTSWorld255;
}

} // namespace mc::gfx
