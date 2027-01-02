// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// Keep in sync with FillFallbackD3D9Caps (d3d11_caps_fill.cpp); this header stays free of d3d9.h for
// portable tests. D3D9 rejects larger counts. Every draw entry point needs the same bound: CPU copies and
// fan expansion size their work from PrimitiveCount, so unchecked values can wrap the byte math.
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

// True when [startIndex, startIndex + indexCount) fits in a 16/32-bit index buffer.
// Subtraction keeps the range check safe even when the caller's index count is large.
inline bool IndexedRangeFits(uint32_t startIndex, uint64_t indexCount, uint32_t elemSize,
                             uint32_t indexBufferBytes) noexcept
{
	if (elemSize != 2u && elemSize != 4u) return false;
	const uint64_t bufferIndices = indexBufferBytes / elemSize;
	const uint64_t start = startIndex;
	return start <= bufferIndices && indexCount <= bufferIndices - start;
}

// Validate both byte ranges before the CPU fan expander forms pointers or allocates its destination.
inline bool IndexedFanRangeFits(uint32_t startIndex, uint32_t primCount, uint32_t elemSize,
                                uint32_t indexBufferBytes, uint32_t &expandedBytes) noexcept
{
	expandedBytes = 0u;
	if (primCount == 0u || (elemSize != 2u && elemSize != 4u)) return false;
	const uint64_t sourceBytes = (static_cast<uint64_t>(startIndex) + primCount + 2u) * elemSize;
	const uint64_t expanded = static_cast<uint64_t>(primCount) * elemSize * 3u;
	if (sourceBytes > indexBufferBytes || expanded > 0xFFFFFFFFu) return false;
	expandedBytes = static_cast<uint32_t>(expanded);
	return true;
}

} // namespace mc::gfx
