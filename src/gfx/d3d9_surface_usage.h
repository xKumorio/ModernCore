// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DUSAGE_* values, numeric so this header stays usable without d3d9types.h (the regression test builds
// on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DUsageRenderTarget = 0x00000001u;
inline constexpr uint32_t kD3DUsageDepthStencil = 0x00000002u;

// D3D9 only binds a depth-stencil surface that was created with D3DUSAGE_DEPTHSTENCIL; a colour target,
// a plain offscreen surface or a usage-less texture level is refused with D3DERR_INVALIDCALL.
inline bool IsDepthStencilSurfaceUsage(uint32_t usage) noexcept
{
	return (usage & kD3DUsageDepthStencil) != 0u;
}

// Same rule for render targets: created with D3DUSAGE_RENDERTARGET or it cannot be a render target.
inline bool IsRenderTargetSurfaceUsage(uint32_t usage) noexcept
{
	return (usage & kD3DUsageRenderTarget) != 0u;
}

} // namespace mc::gfx
