// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {

// 1.0 US: SurfaceInfos_c holds TOTAL_NUM_SURFACE_TYPES = 179 entries, indices 0..178.
inline constexpr uint8_t kSurfaceTypeCount = 179;

// A collision file can store any byte as the material. The game does not check it, and the table
// after the last entry is other game data, so an index past the end must not be read.
inline constexpr bool SurfaceIndexValid(uint8_t mat) noexcept
{
	return mat < kSurfaceTypeCount;
}

} // namespace mc::sim
