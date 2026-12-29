// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string.h>

namespace mc::gfx {

inline constexpr uint32_t kShaderConstIntSlots = 16u;

// Integer constants are four ints per register. The getters preserve their existing convention:
// copy registers that exist and zero-fill the rest of the caller's requested range.
inline void CopyShaderConstI(const int *constants, int *data, uint32_t start, uint32_t count) noexcept
{
	for (uint32_t i = 0u; i < count; ++i) {
		// Subtraction cannot wrap when start is past the file. Form start + i only after both
		// operands are known to fit, so an extreme start cannot wrap back into register zero.
		if (start < kShaderConstIntSlots && i < kShaderConstIntSlots - start) {
			const uint32_t reg = start + i;
			memcpy(&data[i * 4u], &constants[reg * 4u], 16u);
		} else {
			memset(&data[i * 4u], 0, 16u);
		}
	}
}

} // namespace mc::gfx
