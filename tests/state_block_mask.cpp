// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: the standard state-block masks must follow the D3D9 pixel/vertex split.
// A pixel block restores textures and pixel sampler state; a vertex block restores vertex
// textures (D3DVERTEXTEXTURESAMPLER0..3), TEXCOORDINDEX / TEXTURETRANSFORMFLAGS and
// D3DSAMP_DMAPOFFSET; only D3DSBT_ALL touches streams, indices, transforms, material,
// viewport and scissor.
#include "gfx/d3d11_state_block.h"

#include <cstdio>

namespace {

using Snap = mc::gfx::ProxyD3D11Device9::StateSnapshot;

bool RsBit(const Snap &snap, D3DRENDERSTATETYPE rs)
{
    return mc::gfx::HasStateBit256(snap.rsMask, static_cast<uint32_t>(rs));
}

} // namespace

int main()
{
    int failures = 0;
    const auto check = [&](bool ok, const char *label) {
        if (!ok) { ++failures; std::printf("FAIL %s\n", label); }
    };

    constexpr uint32_t kPixelTex  = mc::gfx::kPixelTextureMask;
    constexpr uint32_t kVertexTex = mc::gfx::kVertexTextureMask;
    constexpr uint32_t kAllTex    = (1u << mc::gfx::kSamplerCount) - 1u;

    // --- D3DSBT_PIXELSTATE --------------------------------------------------
    {
        Snap pixel{};
        mc::gfx::BuildStandardStateMask(D3DSBT_PIXELSTATE, pixel);

        // Textures are pixel state: without them a pixel block cannot restore stage bindings.
        check((pixel.texMask & kPixelTex) == kPixelTex, "pixel block captures every pixel texture stage");
        check((pixel.texMask & kVertexTex) == 0u, "pixel block leaves vertex textures alone");

        check(pixel.hasPs && !pixel.hasVs, "pixel block captures the pixel shader only");
        check(!pixel.hasVdecl && !pixel.hasFvf, "pixel block skips the vertex declaration/FVF");
        check(pixel.psConstMask[0] == ~0ull && pixel.psConstMask[3] == ~0ull,
              "pixel block captures pixel shader constants");
        check(pixel.vsConstMask[0] == 0ull && pixel.vsConstMask[3] == 0ull,
              "pixel block leaves vertex shader constants alone");

        check((pixel.smpMask[0] & (1u << D3DSAMP_ADDRESSU)) != 0u, "pixel block captures sampler address mode");
        check((pixel.smpMask[0] & (1u << D3DSAMP_DMAPOFFSET)) == 0u, "pixel block skips the vertex-only DMAPOFFSET");

        check(pixel.tssMask[0] != 0ull, "pixel block captures texture stage states");
        check(mc::gfx::HasStateBit256(pixel.rsMask, D3DRS_ALPHABLENDENABLE), "pixel block captures blend state");
        check(RsBit(pixel, D3DRS_FOGENABLE), "fog is shared by both halves");
        check(RsBit(pixel, D3DRS_SHADEMODE), "shade mode is shared by both halves");

        check(pixel.vbMask == 0u && !pixel.hasIb, "pixel block leaves streams and indices alone");
        check(!pixel.hasMaterial && !pixel.hasVp && !pixel.hasScissor && pixel.xfMask == 0u,
              "pixel block leaves ALL-only state alone");
    }

    // --- D3DSBT_VERTEXSTATE -------------------------------------------------
    {
        Snap vertex{};
        mc::gfx::BuildStandardStateMask(D3DSBT_VERTEXSTATE, vertex);

        check((vertex.texMask & kVertexTex) == kVertexTex, "vertex block captures the vertex texture stages");
        check((vertex.texMask & kPixelTex) == 0u, "vertex block leaves pixel textures alone");

        check(vertex.hasVs && !vertex.hasPs, "vertex block captures the vertex shader only");
        check(vertex.hasVdecl && vertex.hasFvf, "vertex block captures declaration and FVF");
        check(vertex.vsConstMask[0] == ~0ull && vertex.psConstMask[0] == 0ull,
              "vertex block captures vertex shader constants only");
        check(vertex.vsConstBMask == 0xFFFFu && vertex.psConstBMask == 0u,
              "vertex block captures vertex bool constants only");

        check(vertex.tssMask[0] != 0ull, "vertex block captures TEXCOORDINDEX/TEXTURETRANSFORMFLAGS");
        check((vertex.smpMask[0] & (1u << D3DSAMP_DMAPOFFSET)) != 0u, "vertex block captures DMAPOFFSET");
        check(vertex.smpMask[mc::gfx::kPixelSamplerCount] == 0xFFFFu,
              "vertex block captures the vertex sampler set in full");
        check(RsBit(vertex, D3DRS_ZENABLE), "vertex block captures depth test state");

        check(vertex.vbMask == 0u && !vertex.hasIb && !vertex.hasVp && !vertex.hasScissor,
              "streams, indices, viewport and scissor need D3DSBT_ALL");
    }

    // --- D3DSBT_ALL ---------------------------------------------------------
    {
        Snap all{};
        mc::gfx::BuildStandardStateMask(D3DSBT_ALL, all);

        check((all.texMask & kAllTex) == kAllTex, "ALL captures every texture stage");
        check(all.hasVs && all.hasPs, "ALL captures both shaders");
        check(all.hasVdecl && all.hasFvf, "ALL captures declaration and FVF");
        check(all.vsConstMask[3] == ~0ull && all.psConstMask[3] == ~0ull, "ALL captures both constant banks");
        check((all.smpMask[0] & (1u << D3DSAMP_ADDRESSU)) != 0u &&
              (all.smpMask[0] & (1u << D3DSAMP_DMAPOFFSET)) != 0u,
              "ALL captures both sampler halves on stage 0");
        check(all.vbMask == 0x0Fu, "ALL captures streams 0..3");
        check(all.hasIb, "ALL captures the index buffer");
        check(all.hasMaterial, "ALL captures the material");
        check(all.hasVp && all.hasScissor, "ALL captures viewport and scissor");
        check(all.xfMask == 0x7Fu, "ALL captures world/view/projection and texture transforms");
        check(RsBit(all, D3DRS_FOGENABLE) && RsBit(all, D3DRS_ALPHABLENDENABLE),
              "ALL captures both render-state halves");
    }

    return failures != 0;
}
