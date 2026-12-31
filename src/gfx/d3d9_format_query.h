// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DUSAGE_*/D3DRESOURCETYPE values, numeric so this header stays usable without d3d9types.h (the
// regression test builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3DUsageRenderTarget = 0x00000001u;
inline constexpr uint32_t kD3DUsageDepthStencil = 0x00000002u;
inline constexpr uint32_t kD3DUsageAutoGenMipMap = 0x00000400u;
inline constexpr uint32_t kD3DRTypeTexture      = 3u;
inline constexpr uint32_t kD3DRTypeVolumeTexture = 4u;
inline constexpr uint32_t kD3DRTypeCubeTexture  = 5u;

// True when CheckDeviceFormat must refuse D3DUSAGE_AUTOGENMIPMAP.
// D3D11 supports GenerateMips only on non-block-compressed, non-depth formats that have an RTV format
// (matching CreateTexture's isGen rule). Refusing AUTOGENMIPMAP for all non-depth formats broke
// D3DXCreateTexture(..., D3DUSAGE_RENDERTARGET | D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, ...) in
// plugins like sampvoice.asi (BlurEffect / PluginMenu, #518).
inline bool ShouldRejectAutoGenMipMapQuery(uint32_t usage, bool isDepth, bool isBlockCompressed, bool hasRtvFormat) noexcept
{
	return !isDepth && (usage & kD3DUsageAutoGenMipMap) != 0u && (isBlockCompressed || !hasRtvFormat);
}

// True when a CheckDeviceFormat query is about sampling a texture. CreateTexture refuses exactly this
// combination for the formats RequiresUnsupportedSampledTextureDecoding() lists, while the query used to
// forward the real driver's "supported" answer, so a mod was told yes and then got D3DERR_INVALIDCALL.
inline bool IsSampledTextureFormatQuery(uint32_t usage, uint32_t resourceType) noexcept
{
	if (usage & (kD3DUsageRenderTarget | kD3DUsageDepthStencil)) return false;
	return resourceType == kD3DRTypeTexture || resourceType == kD3DRTypeVolumeTexture ||
	       resourceType == kD3DRTypeCubeTexture;
}

} // namespace mc::gfx
