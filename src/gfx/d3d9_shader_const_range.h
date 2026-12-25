// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// The bridge records a 256 register float constant file per shader stage, like D3D9 does.
inline constexpr uint32_t kShaderConstVec4Slots = 256u;

// How many vec4 registers one call can touch from startReg, i.e. the request trimmed to the file.
inline uint32_t ShaderConstSpan(uint32_t startReg, uint32_t requested) noexcept
{
	if (startReg >= kShaderConstVec4Slots || requested == 0u) return 0u;
	const uint32_t left = kShaderConstVec4Slots - startReg;
	return requested < left ? requested : left;
}

// A read is complete only when the whole range fits. Get*ShaderConstantF used to copy the part that
// fit, leave the rest of the caller's buffer untouched and still return D3D_OK, so the caller used
// uninitialised registers as if the device had returned them.
inline bool ShaderConstRangeFits(uint32_t startReg, uint32_t requested) noexcept
{
	return requested != 0u && startReg < kShaderConstVec4Slots && requested <= kShaderConstVec4Slots - startReg;
}

} // namespace mc::gfx
