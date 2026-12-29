// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DMULTISAMPLE_NONE, numeric so this header stays usable without d3d9types.h (the regression test
// builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DMultisampleNone = 0u;

// D3DMULTISAMPLE_TYPE's values are the sample counts themselves (D3DMULTISAMPLE_4_SAMPLES == 4), and a
// single-sample surface reports D3DMULTISAMPLE_NONE. Surfaces used to report the *requested* type after
// ResolveMsaaSampleCount silently reduced it, so GetDesc() claimed 8 samples for a 4-sample surface.
inline uint32_t D3DMultisampleTypeFromCount(uint32_t sampleCount) noexcept
{
	return sampleCount > 1u ? sampleCount : kD3DMultisampleNone;
}

} // namespace mc::gfx
