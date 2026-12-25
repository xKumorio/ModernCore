// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DPRIMITIVETYPE values, numeric so this header stays usable without d3d9types.h (the regression test
// builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DPtPointList     = 1u;
inline constexpr uint32_t kD3DPtLineList      = 2u;
inline constexpr uint32_t kD3DPtLineStrip     = 3u;
inline constexpr uint32_t kD3DPtTriangleList  = 4u;
inline constexpr uint32_t kD3DPtTriangleStrip = 5u;
inline constexpr uint32_t kD3DPtTriangleFan   = 6u;

// PrimToVertCount() returns 0 for a primitive type it does not know, and the draw entry points treat a
// zero vertex count as "nothing to do" and return D3D_OK, so a mistyped D3DPRIMITIVETYPE silently drew
// nothing at all. D3D9 answers D3DERR_INVALIDCALL for a type outside this range.
inline bool IsValidPrimitiveType(uint32_t pt) noexcept
{
	return pt >= kD3DPtPointList && pt <= kD3DPtTriangleFan;
}

} // namespace mc::gfx
