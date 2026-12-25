// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_caps_fill.h"
#include "d3d9_dim_limit.h"
#include "d3d9_stage_limit.h"

#include <string.h>

namespace mc::gfx {

void ApplyBridgeCapsOverrides(D3DCAPS9 &out, DWORD scanLineCap) noexcept
{
	out.Caps2                  |= D3DCAPS2_FULLSCREENGAMMA;
	out.VertexShaderVersion     = D3DVS_VERSION(3, 0);
	out.PixelShaderVersion      = D3DPS_VERSION(3, 0);
	out.MaxSimultaneousTextures = 8;
	out.MaxTextureBlendStages   = kTextureBlendStages;
	out.MaxActiveLights         = 8;
	out.NumSimultaneousRTs = 1; out.MaxStreams = 4;
	if (out.MaxTextureWidth > kMaxTextureDim)  out.MaxTextureWidth  = kMaxTextureDim;
	if (out.MaxTextureHeight > kMaxTextureDim) out.MaxTextureHeight = kMaxTextureDim;
	out.Caps = (out.Caps & ~D3DCAPS_READ_SCANLINE) | scanLineCap;
}

void FillFallbackD3D9Caps(D3DCAPS9 &out, DWORD scanLineCap) noexcept
{
	memset(&out, 0, sizeof(out));
	out.DeviceType                 = D3DDEVTYPE_HAL;
	out.Caps                       = scanLineCap;
	out.Caps2                      = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA;
	out.DevCaps                    = D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_DRAWPRIMTLVERTEX |
	                                 D3DDEVCAPS_PUREDEVICE | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY;
	out.PrimitiveMiscCaps          = D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW |
	                                 D3DPMISCCAPS_COLORWRITEENABLE | D3DPMISCCAPS_SEPARATEALPHABLEND;
	out.RasterCaps                 = D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG |
	                                 D3DPRASTERCAPS_SCISSORTEST | D3DPRASTERCAPS_MIPMAPLODBIAS;
	out.ZCmpCaps                   = 0xFFu;
	out.AlphaCmpCaps               = 0xFFu;
	out.SrcBlendCaps               = 0x3FFFu;
	out.DestBlendCaps              = 0x3FFFu;
	out.TextureCaps                = D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_CUBEMAP;
	out.TextureFilterCaps          = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
	                                 D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR |
	                                 D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR;
	out.TextureAddressCaps         = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR |
	                                 D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER;
	out.MaxTextureWidth            = kMaxTextureDim;
	out.MaxTextureHeight           = kMaxTextureDim;
	out.MaxTextureBlendStages      = kTextureBlendStages;
	out.MaxSimultaneousTextures    = 8;
	out.MaxActiveLights            = 8;
	out.MaxUserClipPlanes          = 0;
	out.MaxVertexBlendMatrices     = 0;
	out.MaxPrimitiveCount          = 1048575;
	out.MaxVertexIndex             = 1048575;
	out.MaxStreams                 = 4;
	out.MaxStreamStride            = 256;
	out.VertexShaderVersion        = D3DVS_VERSION(3, 0);
	out.MaxVertexShaderConst       = 256;
	out.PixelShaderVersion         = D3DPS_VERSION(3, 0);
	out.NumSimultaneousRTs         = 1;
	out.MaxAnisotropy              = 16;
	out.MaxPointSize               = 1.0f; // Larger points are not drawn.
}

} // namespace mc::gfx
