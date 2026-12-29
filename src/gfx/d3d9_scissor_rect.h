// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// Real D3D9 rejects inverted scissor rectangles (right < left or bottom < top) with
// D3DERR_INVALIDCALL, while accepting empty rectangles (right == left or bottom == top)
// that UI libraries such as ImGui/mimgui emit for collapsed clip rects.
inline bool IsValidScissorRect(int32_t left, int32_t top, int32_t right, int32_t bottom) noexcept
{
	return right >= left && bottom >= top;
}

// Area of the rectangle in pixels, 0 when the rectangle is invalid or empty.
inline int64_t ScissorRectArea(int32_t left, int32_t top, int32_t right, int32_t bottom) noexcept
{
	if (!IsValidScissorRect(left, top, right, bottom)) return 0;
	const int64_t w = static_cast<int64_t>(right) - static_cast<int64_t>(left);
	const int64_t h = static_cast<int64_t>(bottom) - static_cast<int64_t>(top);
	return w * h;
}

} // namespace mc::gfx
