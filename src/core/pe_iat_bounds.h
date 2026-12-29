// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

struct PeImportDirBounds {
	uint32_t imageSize      = 0u;
	uint32_t dirRva         = 0u;
	uint32_t dirSize        = 0u;
	uint32_t maxDescriptors = 0u;
	bool     valid          = false;
};

constexpr uint32_t kPeMaxImportDescriptors = 512u;
constexpr uint32_t kPeMaxImportThunks      = 4096u;

inline bool PeRvaRangeValid(uint32_t imageSize, uint32_t rva, uint32_t len) noexcept
{
	if (len == 0u || rva == 0u || rva >= imageSize)
		return false;
	return len <= (imageSize - rva);
}

// Validate an array without forming rva + count * elemSize in wrapping uint32_t arithmetic.
// A byte count that does not fit uint32_t cannot fit an image whose size is also uint32_t.
inline bool PeRvaArrayRangeValid(uint32_t imageSize, uint32_t rva, uint32_t count, uint32_t elemSize) noexcept
{
	if (elemSize == 0u || count > 0xFFFFFFFFu / elemSize)
		return false;
	return PeRvaRangeValid(imageSize, rva, count * elemSize);
}

inline PeImportDirBounds ComputePeImportDirBounds(uint32_t imageSize, uint32_t dirRva, uint32_t dirSize,
                                                  uint32_t descSize = 20u) noexcept
{
	PeImportDirBounds out{};
	if (descSize == 0u || imageSize == 0u || dirRva == 0u || dirRva >= imageSize)
		return out;
	const uint32_t avail   = imageSize - dirRva;
	const uint32_t effSize = (dirSize > 0u && dirSize < avail) ? dirSize : avail;
	if (effSize < descSize)
		return out;
	uint32_t maxDesc = effSize / descSize;
	if (maxDesc > kPeMaxImportDescriptors)
		maxDesc = kPeMaxImportDescriptors;
	out.imageSize      = imageSize;
	out.dirRva         = dirRva;
	out.dirSize        = effSize;
	out.maxDescriptors = maxDesc;
	out.valid          = (maxDesc > 0u);
	return out;
}

} // namespace mc
