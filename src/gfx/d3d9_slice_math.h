// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// The largest CPU-backed surface this renderer is expected to hold. It is exactly what the advertised caps
// allow: 8192 x 8192 A8R8G8B8 = 268 435 456 bytes. Anything past it is not a surface a 32-bit process can
// back twice (the CPU mirror plus the upload staging copy), so it is refused instead of half-allocated.
inline constexpr uint64_t kMaxCpuSliceBytes = 256ull * 1024ull * 1024ull;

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
