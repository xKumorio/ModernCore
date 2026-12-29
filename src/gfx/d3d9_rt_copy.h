// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// GetRenderTargetData copies a render target into an equally sized system-memory surface; D3D9 rejects a
// destination of another size with D3DERR_INVALIDCALL. The CPU fallback used to copy
// min(srcHeight, dstHeight) rows of min(srcPitch, dstPitch) bytes and return D3D_OK, so a smaller
// destination silently received a crop of the top-left corner and a larger one kept stale rows under it.
inline bool SameSurfaceSize(uint32_t srcWidth, uint32_t srcHeight, uint32_t dstWidth, uint32_t dstHeight) noexcept
{
	return srcWidth == dstWidth && srcHeight == dstHeight;
}

} // namespace mc::gfx
