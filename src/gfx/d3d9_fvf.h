// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DFVF_POSITION_MASK, numeric so this header stays usable without d3d9types.h (the regression test
// builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DFvfPositionMask = 0x00Eu;

// D3D9 requires an FVF to name a position (D3DFVF_XYZ, XYZRHW, XYZB1..5 or XYZW). BuildFvfDeclElements
// sent the "no position bits" case through its generic branch and invented a POSITION float3, so a
// positionless FVF produced a declaration that read the first 12 bytes of every vertex as a position and
// still answered D3D_OK.
inline bool IsValidFvf(uint32_t fvf) noexcept
{
	return (fvf & kD3DFvfPositionMask) != 0u;
}

} // namespace mc::gfx
