// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// SetDepthStencilSurface() and SetRenderTarget() stored whatever D3DSURFACE_DESC said, so a colour target
// passed as a depth buffer bound no DSV at all (depth testing silently off) and a plain offscreen surface
// passed as render target bound no RTV (every draw discarded), both with D3D_OK.

#include "gfx/d3d9_surface_usage.h"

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

	// Created as render target / depth stencil.
	CHECK(IsRenderTargetSurfaceUsage(kD3DUsageRenderTarget));
	CHECK(IsDepthStencilSurfaceUsage(kD3DUsageDepthStencil));

	// Usage-less surfaces (plain offscreen, texture level of a usage-0 texture) are neither.
	CHECK(!IsRenderTargetSurfaceUsage(0u));
	CHECK(!IsDepthStencilSurfaceUsage(0u));

	// The two usages never imply each other.
	CHECK(!IsDepthStencilSurfaceUsage(kD3DUsageRenderTarget));
	CHECK(!IsRenderTargetSurfaceUsage(kD3DUsageDepthStencil));

	// Unrelated usage bits (DYNAMIC, AUTOGENMIPMAP, WRITEONLY) do not turn a surface into a target.
	CHECK(!IsRenderTargetSurfaceUsage(0x00000200u | 0x00000400u | 0x00000008u));
	CHECK(!IsDepthStencilSurfaceUsage(0x00000200u | 0x00000400u | 0x00000008u));

	// DYNAMIC render target stays a render target.
	CHECK(IsRenderTargetSurfaceUsage(kD3DUsageRenderTarget | 0x00000200u));

	if (g_fails == 0) printf("d3d9_surface_usage: OK\n");
	return g_fails == 0 ? 0 : 1;
}
