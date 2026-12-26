// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// User-side texture quality overrides. Both stay off by default (0), so a default install renders exactly
// what the game asked for; they only raise what RenderWare requests, never lower it.
inline constexpr uint32_t kMaxAnisotropyTier = 16u;  // D3D11 SamplerState.MaxAnisotropy limit
inline constexpr int32_t  kMipBiasQ4Limit    = 8;    // +/-2.0 mip levels, in quarter steps

// Snap a requested minimum anisotropy to a legal tier (1, 2, 4, 8, 16) instead of passing a value the
// sampler state does not accept.
inline uint32_t SnapAnisotropyTier(uint32_t requested) noexcept
{
	uint32_t tier = 1u;
	while (tier < kMaxAnisotropyTier && tier < requested) tier <<= 1u;
	return tier;
}

// Mip LOD bias written as quarter steps, clamped to the range the sampler cache quantizes to.
inline int32_t ClampMipBiasQ4(int32_t q4) noexcept
{
	if (q4 < -kMipBiasQ4Limit) return -kMipBiasQ4Limit;
	if (q4 >  kMipBiasQ4Limit) return  kMipBiasQ4Limit;
	return q4;
}

} // namespace mc::gfx
