// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// CreateVertexBuffer/CreateIndexBuffer round the requested length up to 16 bytes for D3D11. The rounding
// used to be a plain "(len + 15) & ~15": for len >= 0xFFFFFFF1 that wraps, so the buffer was created with
// ByteWidth 0 -- or a tiny one -- while the object still claimed "len" bytes and its CPU fallback tried to
// reserve the full length. D3D9 answers D3DERR_OUTOFVIDEOMEMORY for a length it cannot represent.
inline constexpr uint32_t kMaxBufferBytes = 0xFFFFFFF0u;

// Returns false when the aligned length does not fit in 32 bits.
inline bool AlignUp16Fits(uint32_t len, uint32_t &aligned) noexcept
{
	if (len > kMaxBufferBytes) return false;
	aligned = (len + 15u) & ~15u;
	return true;
}

} // namespace mc::gfx
