// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// The number GetDeviceCaps reports as MaxPrimitiveCount (d3d11_device_core.cpp), written out again here
// because that file sits at the src/ line limit and the header must stay free of d3d9.h. D3D9 rejects a larger PrimitiveCount with
// D3DERR_INVALIDCALL, and the immediate-mode draws need the same bound: they size their own arena copy
// from PrimitiveCount, so an unchecked count both overflows the byte math and leaves the command stream
// asking the GPU for more vertices than were copied.
inline constexpr uint32_t kD3D9MaxPrimitiveCount = 1048575u;

inline bool IsValidPrimitiveCount(uint32_t primCnt) noexcept
{
	return primCnt <= kD3D9MaxPrimitiveCount;
}

// True when a * b fits in 32 bits, i.e. the byte count for a vertex/index blob cannot wrap.
inline bool MulFitsU32(uint32_t a, uint32_t b) noexcept
{
	return b == 0u || a <= 0xFFFFFFFFu / b;
}

} // namespace mc::gfx
