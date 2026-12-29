// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// CreateIndexBuffer used to accept any D3DFORMAT: CreateIndexBuffer(..., D3DFMT_A8R8G8B8, ...) succeeded
// and produced a buffer whose DXGI layout was R16_UINT (D11IndexBuffer9::DxgiFormat), i.e. 32-bit indices
// written by the caller were read as 16-bit pairs and the mesh was drawn with garbage indices, while
// GetDesc() reported the bogus format back and no error ever surfaced.

#include "gfx/d3d9_index_format.h"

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

	// The two formats D3D9 accepts.
	CHECK(IsD3D9IndexFormat(kD3DFmtIndex16));
	CHECK(IsD3D9IndexFormat(kD3DFmtIndex32));

	// Everything else must be refused instead of silently becoming a 16-bit index buffer.
	CHECK(!IsD3D9IndexFormat(0u));   // D3DFMT_UNKNOWN
	CHECK(!IsD3D9IndexFormat(21u));  // D3DFMT_A8R8G8B8
	CHECK(!IsD3D9IndexFormat(22u));  // D3DFMT_X8R8G8B8
	CHECK(!IsD3D9IndexFormat(23u));  // D3DFMT_R5G6B5
	CHECK(!IsD3D9IndexFormat(28u));  // D3DFMT_A8
	CHECK(!IsD3D9IndexFormat(50u));  // D3DFMT_L8
	CHECK(!IsD3D9IndexFormat(75u));  // D3DFMT_D24S8
	CHECK(!IsD3D9IndexFormat(100u)); // D3DFMT_VERTEXDATA
	CHECK(!IsD3D9IndexFormat(103u)); // first id past INDEX32
	CHECK(!IsD3D9IndexFormat(0xFFFFFFFFu));

	// The element size must follow the validated format, not fall back to 16-bit for anything else.
	CHECK(D3D9IndexElementSize(kD3DFmtIndex16) == 2u);
	CHECK(D3D9IndexElementSize(kD3DFmtIndex32) == 4u);

	if (g_fails == 0) printf("d3d9_index_format: OK\n");
	return g_fails == 0 ? 0 : 1;
}
