// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3D9 index-buffer formats, duplicated as numbers so this header stays usable without d3d9types.h
// (the regression test builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DFmtIndex16 = 101u; // D3DFMT_INDEX16
inline constexpr uint32_t kD3DFmtIndex32 = 102u; // D3DFMT_INDEX32

// CreateIndexBuffer accepted every D3DFORMAT and then mapped anything except INDEX32 to R16_UINT, so a
// mistyped format produced a 16-bit buffer the caller filled with 32-bit indices while GetDesc() echoed
// the bogus format back - the game had no way to notice. D3D9 rejects such a format outright.
inline bool IsD3D9IndexFormat(uint32_t fmt) noexcept
{
	return fmt == kD3DFmtIndex16 || fmt == kD3DFmtIndex32;
}

// Element size of a validated index format, mirroring D11IndexBuffer9::DxgiFormat().
inline uint32_t D3D9IndexElementSize(uint32_t fmt) noexcept
{
	return fmt == kD3DFmtIndex32 ? 4u : 2u;
}

} // namespace mc::gfx
