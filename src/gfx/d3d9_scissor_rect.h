// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3D9 rejects a scissor rectangle that does not describe a non-empty area: right must be greater
// than left and bottom greater than top, otherwise SetScissorRect returns D3DERR_INVALIDCALL.
// The bridge stored it anyway, and an inverted rect reached D3D11 as a zero-area scissor, which
// silently clipped every subsequent draw instead of failing the one bad call.
inline bool IsValidScissorRect(int32_t left, int32_t top, int32_t right, int32_t bottom) noexcept
{
	return right > left && bottom > top;
}

// Area of the rectangle in pixels, 0 when the rectangle is invalid or empty.
inline int64_t ScissorRectArea(int32_t left, int32_t top, int32_t right, int32_t bottom) noexcept
{
	if (!IsValidScissorRect(left, top, right, bottom)) return 0;
	return static_cast<int64_t>(right - left) * static_cast<int64_t>(bottom - top);
}

} // namespace mc::gfx
