// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "d3d11_device9.h"

namespace mc::gfx {

inline void SetStateBit256(uint64_t mask[4], uint32_t idx)
{
	if (idx < 256u)
		mask[idx >> 6] |= (1ull << (idx & 63u));
}

inline bool HasStateBit256(const uint64_t mask[4], uint32_t idx)
{
	return (idx < 256u) && ((mask[idx >> 6] & (1ull << (idx & 63u))) != 0);
}

// Standard D3D9 state-block masks (D3DSBT_ALL / D3DSBT_PIXELSTATE / D3DSBT_VERTEXSTATE) as a
// pure function of the block type, so the split stays testable without a live device.
// The pixel half owns textures, the pixel sampler set and pixel render states; the vertex half
// owns streams, shaders/declaration, vertex render states, TEXCOORDINDEX/TEXTURETRANSFORMFLAGS
// and the vertex texture samplers (D3DSAMP_DMAPOFFSET included). Fog and shade mode belong to
// both halves; viewport, scissor, transforms, material, lights and streams only to D3DSBT_ALL.
namespace detail {

inline constexpr D3DRENDERSTATETYPE kVertexRs[] = {
	D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_SHADEMODE, D3DRS_CULLMODE, D3DRS_FOGENABLE,
	D3DRS_SPECULARENABLE, D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_FOGSTART,
	D3DRS_FOGEND, D3DRS_FOGDENSITY, D3DRS_RANGEFOGENABLE, D3DRS_CLIPPING, D3DRS_LIGHTING,
	D3DRS_AMBIENT, D3DRS_FOGVERTEXMODE, D3DRS_COLORVERTEX, D3DRS_LOCALVIEWER,
	D3DRS_NORMALIZENORMALS, D3DRS_DIFFUSEMATERIALSOURCE, D3DRS_SPECULARMATERIALSOURCE,
	D3DRS_AMBIENTMATERIALSOURCE, D3DRS_EMISSIVEMATERIALSOURCE, D3DRS_VERTEXBLEND,
	D3DRS_CLIPPLANEENABLE, D3DRS_POINTSIZE, D3DRS_POINTSIZE_MIN, D3DRS_POINTSPRITEENABLE,
	D3DRS_POINTSCALEENABLE, D3DRS_POINTSCALE_A, D3DRS_POINTSCALE_B, D3DRS_POINTSCALE_C,
	D3DRS_MULTISAMPLEANTIALIAS, D3DRS_MULTISAMPLEMASK, D3DRS_PATCHEDGESTYLE,
	D3DRS_POINTSIZE_MAX, D3DRS_INDEXEDVERTEXBLENDENABLE, D3DRS_TWEENFACTOR,
	D3DRS_POSITIONDEGREE, D3DRS_NORMALDEGREE, D3DRS_MINTESSELLATIONLEVEL,
	D3DRS_MAXTESSELLATIONLEVEL, D3DRS_ADAPTIVETESS_X, D3DRS_ADAPTIVETESS_Y,
	D3DRS_ADAPTIVETESS_Z, D3DRS_ADAPTIVETESS_W, D3DRS_ENABLEADAPTIVETESSELLATION,
};

inline constexpr D3DRENDERSTATETYPE kPixelRs[] = {
	D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_SHADEMODE, D3DRS_ZWRITEENABLE,
	D3DRS_ALPHATESTENABLE, D3DRS_LASTPIXEL, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ZFUNC,
	D3DRS_ALPHAREF, D3DRS_ALPHAFUNC, D3DRS_DITHERENABLE, D3DRS_ALPHABLENDENABLE,
	D3DRS_FOGENABLE, D3DRS_SPECULARENABLE, D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE,
	D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_FOGDENSITY, D3DRS_STENCILENABLE,
	D3DRS_STENCILFAIL, D3DRS_STENCILZFAIL, D3DRS_STENCILPASS, D3DRS_STENCILFUNC,
	D3DRS_STENCILREF, D3DRS_STENCILMASK, D3DRS_STENCILWRITEMASK, D3DRS_TEXTUREFACTOR,
	D3DRS_WRAP0, D3DRS_WRAP1, D3DRS_WRAP2, D3DRS_WRAP3, D3DRS_WRAP4, D3DRS_WRAP5,
	D3DRS_WRAP6, D3DRS_WRAP7, D3DRS_COLORWRITEENABLE, D3DRS_BLENDOP,
	D3DRS_SCISSORTESTENABLE, D3DRS_SLOPESCALEDEPTHBIAS, D3DRS_ANTIALIASEDLINEENABLE,
	D3DRS_TWOSIDEDSTENCILMODE, D3DRS_CCW_STENCILFAIL, D3DRS_CCW_STENCILZFAIL,
	D3DRS_CCW_STENCILPASS, D3DRS_CCW_STENCILFUNC, D3DRS_COLORWRITEENABLE1,
	D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3, D3DRS_BLENDFACTOR,
	D3DRS_SRGBWRITEENABLE, D3DRS_DEPTHBIAS, D3DRS_SEPARATEALPHABLENDENABLE,
	D3DRS_SRCBLENDALPHA, D3DRS_DESTBLENDALPHA, D3DRS_BLENDOPALPHA,
};

inline constexpr D3DTEXTURESTAGESTATETYPE kPixelTss[] = {
	D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_COLORARG0,
	D3DTSS_ALPHAOP, D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, D3DTSS_ALPHAARG0,
	D3DTSS_RESULTARG, D3DTSS_CONSTANT,
};

inline constexpr D3DSAMPLERSTATETYPE kPixelSmp[] = {
	D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV, D3DSAMP_ADDRESSW, D3DSAMP_BORDERCOLOR,
	D3DSAMP_MAGFILTER, D3DSAMP_MINFILTER, D3DSAMP_MIPFILTER,
	D3DSAMP_MIPMAPLODBIAS, D3DSAMP_MAXMIPLEVEL, D3DSAMP_MAXANISOTROPY,
	D3DSAMP_SRGBTEXTURE, D3DSAMP_ELEMENTINDEX,
};

} // namespace detail

// Stage 0..kPixelSamplerCount-1 are bound with SetTexture like any other pixel stage.
inline constexpr uint32_t kPixelTextureMask  = (1u << kPixelSamplerCount) - 1u;
inline constexpr uint32_t kVertexTextureMask = ((1u << kSamplerCount) - 1u) & ~kPixelTextureMask;

inline void BuildStandardStateMask(D3DSTATEBLOCKTYPE type, ProxyD3D11Device9::StateSnapshot &snap)
{
	if (type != D3DSBT_PIXELSTATE) {
		for (D3DRENDERSTATETYPE rs : detail::kVertexRs)
			SetStateBit256(snap.rsMask, static_cast<uint32_t>(rs));
	}
	if (type != D3DSBT_VERTEXSTATE) {
		for (D3DRENDERSTATETYPE rs : detail::kPixelRs)
			SetStateBit256(snap.rsMask, static_cast<uint32_t>(rs));
	}

	if (type != D3DSBT_VERTEXSTATE) {
		for (int s = 0; s < 4; ++s) {
			for (auto t : detail::kPixelTss) snap.tssMask[s] |= (1ull << static_cast<uint32_t>(t));
		}
		for (int s = 0; s < kPixelSamplerCount; ++s) {
			for (auto k : detail::kPixelSmp) snap.smpMask[s] |= static_cast<uint16_t>(1u << static_cast<uint32_t>(k));
		}
		// Textures are pixel state: a pixel block must save and restore the stage bindings.
		snap.texMask |= kPixelTextureMask;
		snap.hasPs = true;
		for (int i = 0; i < 4; ++i) snap.psConstMask[i] = ~0ull;
		snap.psConstBMask = 0xFFFFu;
	}
	if (type != D3DSBT_PIXELSTATE) {
		for (int s = 0; s < 4; ++s) {
			snap.tssMask[s] |= (1ull << D3DTSS_TEXCOORDINDEX) | (1ull << D3DTSS_TEXTURETRANSFORMFLAGS);
		}
		for (int s = 0; s < kPixelSamplerCount; ++s) {
			snap.smpMask[s] |= static_cast<uint16_t>(1u << D3DSAMP_DMAPOFFSET);
		}
		for (int s = kPixelSamplerCount; s < kSamplerCount; ++s)
			snap.smpMask[s] = 0xFFFFu;
		// Vertex texture samplers belong to the vertex half of the split.
		snap.texMask |= kVertexTextureMask;
		snap.hasVdecl    = true;
		snap.hasFvf      = true;
		snap.hasVs       = true;
		snap.lightMask   = 0xFFu;
		snap.lightEnMask = 0xFFu;
		for (int i = 0; i < 4; ++i) snap.vsConstMask[i] = ~0ull;
		snap.vsConstBMask = 0xFFFFu;
	}
	if (type == D3DSBT_ALL) {
		snap.vbMask      = 0x0Fu;
		snap.hasIb       = true;
		snap.hasMaterial = true;
		snap.xfMask      = 0x7Fu; // W, V, P, Tex0..3
		snap.hasVp       = true;
		snap.hasScissor  = true;
	}
}

inline void AddRefTexPrivate(IDirect3DBaseTexture9 *tex)
{
	if (!tex) return;
	const D3DRESOURCETYPE t = tex->GetType();
	if (t == D3DRTYPE_TEXTURE)          static_cast<D11Texture9 *>(tex)->AddRefPrivate();
	else if (t == D3DRTYPE_CUBETEXTURE) static_cast<D11CubeTexture9 *>(tex)->AddRefPrivate();
	else                                tex->AddRef();
}

inline void ReleaseTexPrivate(IDirect3DBaseTexture9 *tex)
{
	if (!tex) return;
	const D3DRESOURCETYPE t = tex->GetType();
	if (t == D3DRTYPE_TEXTURE)          static_cast<D11Texture9 *>(tex)->ReleasePrivate();
	else if (t == D3DRTYPE_CUBETEXTURE) static_cast<D11CubeTexture9 *>(tex)->ReleasePrivate();
	else                                tex->Release();
}

class D11StateBlock9 final : public IDirect3DStateBlock9 {
public:
	explicit D11StateBlock9(ProxyD3D11Device9 *dev);
	~D11StateBlock9();
	D11StateBlock9 *Publish();

	ProxyD3D11Device9::StateSnapshot &Snap() { return m_snap; }
	void InitStandardMask(D3DSTATEBLOCKTYPE type);

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override;
	ULONG   STDMETHODCALLTYPE AddRef() override;
	ULONG   STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **pp) override;
	HRESULT STDMETHODCALLTYPE Capture() override;
	HRESULT STDMETHODCALLTYPE Apply() override;

private:
	void ReleaseRefs();

	volatile LONG                    m_ref = 1;
	ProxyD3D11Device9               *m_dev;
	bool                             m_published = false;
	ProxyD3D11Device9::StateSnapshot m_snap{};
};

} // namespace mc::gfx
