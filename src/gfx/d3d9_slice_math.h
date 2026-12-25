// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "d3d9_dim_limit.h"

#include <stdint.h>

namespace mc::gfx {

// The largest CPU-backed surface this renderer is expected to hold, derived from the texture cap instead of
// restating it: the widest surface the caps allow is kMaxTextureDim and the widest texel is 4 bytes
// (A8R8G8B8), so 16384 x 16384 BGRA = 1 073 741 824 bytes. The literal 256 MiB that used to sit here was
// already wrong one commit after it was written - the cap moved to FL11's 16384, and a perfectly legal
// 12000 x 12000 offscreen surface (576 MB) could no longer be given a CPU buffer, so every LockRect and
// readback on it failed. The value stays below 4 GiB, so the 32-bit out parameter below is still safe.
inline constexpr uint64_t kMaxCpuSliceBytes = 4ull * kMaxTextureDim * kMaxTextureDim;

// pitch * rows used to be computed in 32 bits, which wrapped: a 65536 x 65540 A8R8G8B8 surface asks for
// 17 180 000 256 bytes, got 1 048 576, and LockRect still reported a 65536-pixel-wide row -- so the caller
// wrote off the end of the buffer. Returns false when the slice cannot be represented.
inline bool SliceBytesFits(uint32_t pitch, uint32_t rows, uint32_t &outBytes) noexcept
{
	const uint64_t total = static_cast<uint64_t>(pitch) * static_cast<uint64_t>(rows);
	if (total > kMaxCpuSliceBytes) return false;
	outBytes = static_cast<uint32_t>(total);
	return true;
}

} // namespace mc::gfx
