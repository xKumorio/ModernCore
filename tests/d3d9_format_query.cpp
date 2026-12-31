// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// CheckDeviceFormat forwarded the real driver's answer for formats the bridge can only store in its
// compatibility layout (P8/A8P8/YUY2/UYVY/L6V5U5/Q16W16V16U16), while CreateTexture refuses to sample
// exactly those with D3DERR_INVALIDCALL - the documented "query, then create" flow got yes and then no.

#include "gfx/d3d9_format_query.h"

#include <stdio.h>

namespace {

int g_fails = 0;

void Check(bool cond, const char *what, int line)
{
	if (cond) return;
	printf("FAIL line %d: %s\n", line, what);
	++g_fails;
}

} // namespace

#define CHECK(expr) Check((expr), #expr, __LINE__)

int main()
{
	using namespace mc::gfx;

	// Sampling a texture, volume texture or cube texture.
	CHECK(IsSampledTextureFormatQuery(0u, kD3DRTypeTexture));
	CHECK(IsSampledTextureFormatQuery(0x00000200u, kD3DRTypeTexture)); // DYNAMIC
	CHECK(IsSampledTextureFormatQuery(0x00000400u, kD3DRTypeTexture)); // AUTOGENMIPMAP
	CHECK(IsSampledTextureFormatQuery(0u, kD3DRTypeCubeTexture));
	CHECK(IsSampledTextureFormatQuery(0u, kD3DRTypeVolumeTexture));

	// Not sampling: render targets and depth-stencil surfaces keep their compatibility path.
	CHECK(!IsSampledTextureFormatQuery(kD3DUsageRenderTarget, kD3DRTypeTexture));
	CHECK(!IsSampledTextureFormatQuery(kD3DUsageDepthStencil, kD3DRTypeTexture));
	CHECK(!IsSampledTextureFormatQuery(kD3DUsageRenderTarget | kD3DUsageDepthStencil, kD3DRTypeTexture));

	// Not textures at all.
	CHECK(!IsSampledTextureFormatQuery(0u, 1u)); // D3DRTYPE_SURFACE
	CHECK(!IsSampledTextureFormatQuery(0u, 2u)); // D3DRTYPE_VOLUME
	CHECK(!IsSampledTextureFormatQuery(0u, 6u)); // D3DRTYPE_VERTEXBUFFER
	CHECK(!IsSampledTextureFormatQuery(0u, 7u)); // D3DRTYPE_INDEXBUFFER

	// D3DUSAGE_AUTOGENMIPMAP: allow render-target-capable color formats (A8R8G8B8, sampvoice BlurEffect #518),
	// refuse block-compressed (DXT1..5, ATI1/2) and non-RTV formats (A8/L8).
	CHECK(!ShouldRejectAutoGenMipMapQuery(kD3DUsageRenderTarget | kD3DUsageAutoGenMipMap, false, false, true));
	CHECK(!ShouldRejectAutoGenMipMapQuery(kD3DUsageAutoGenMipMap, false, false, true));
	CHECK(ShouldRejectAutoGenMipMapQuery(kD3DUsageAutoGenMipMap, false, true, false));
	CHECK(ShouldRejectAutoGenMipMapQuery(kD3DUsageAutoGenMipMap, false, false, false));
	CHECK(!ShouldRejectAutoGenMipMapQuery(kD3DUsageRenderTarget, false, true, false));
	CHECK(!ShouldRejectAutoGenMipMapQuery(kD3DUsageAutoGenMipMap, true, false, false));

	if (g_fails == 0) printf("d3d9_format_query: OK\n");
	return g_fails == 0 ? 0 : 1;
}
