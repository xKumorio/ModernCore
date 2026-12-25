// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// The texture palette index is a WORD in the D3D9 interface (GetCurrentTexturePalette hands it back as a
// UINT, but only 0..65535 exist); anything larger can never be selected.
inline constexpr uint32_t kMaxTexturePaletteIndex = 65535u;

inline bool IsValidTexturePaletteIndex(uint32_t index) noexcept
{
	return index <= kMaxTexturePaletteIndex;
}

} // namespace mc::gfx
