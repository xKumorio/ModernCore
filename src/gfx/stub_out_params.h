// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc::gfx {

// Getters in the D3D9 bridge that always succeed must still write their out-parameter: a caller
// that reads the buffer would otherwise read uninitialised stack, and the same call returns white
// one run and garbage the next. The bridge stores nothing behind these getters, so the defined
// answer is "everything zero", and the ranges are the D3D9 maxima so a bad count from a mod cannot
// walk past the caps.
inline constexpr uint32_t kMaxVertexShaderConst = 256u; // D3D9 D3DVS20CAPS / MaxVertexShaderConst
inline constexpr uint32_t kMaxPixelShaderConst  = 224u; // D3D9 D3DPS20CAPS / MaxPixelShaderConst
inline constexpr uint32_t kPaletteEntries       = 256u; // a D3D9 palette is exactly 256 entries
inline constexpr uint32_t kClipPlanes           = 6u;   // D3DCS_MAXUSERCLIPPLANES

// Vector count a shader-constant read may touch: never more than the device can legitimately hold.
inline uint32_t ClampVectorCount(uint32_t requested, uint32_t cap)
{
	return requested > cap ? cap : requested;
}

// Bytes to zero for a shader-constant read. Entries are 4 x int / 4 x BOOL, so one vector is 16 B.
inline size_t ShaderConstantBytes(uint32_t requested, uint32_t cap)
{
	return static_cast<size_t>(ClampVectorCount(requested, cap)) * 16u;
}

} // namespace mc::gfx
