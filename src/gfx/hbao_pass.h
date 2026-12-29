// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <d3d11.h>
#include <stdint.h>

namespace mc::gfx {

// Clean-room D3D11 Compute GTAO with 4-mip harmonic Linear-Z pyramid (single dispatch),
// 2nd-order inverse-depth normal reconstruction, 5x5 geodesic LDS edge-stopping denoiser,
// MSAA nearest-depth resolve, and depth-aware bilateral upsampling. Zero VRAM when OFF.
class HbaoPass {
public:
	static constexpr uint32_t kLinZMips = 4u; // Mips 0..3 built in a single 16x16 CS dispatch.

	bool Init(ID3D11Device *dev);
	void Shutdown();
	void ReleaseRuntimeTargets() { ReleaseTargets(); }

	// Medium runs half-resolution 3x3 GTAO + LDS denoise + full-res bilateral upsample.
	// High runs full-resolution 3x3 GTAO + LDS denoise + direct 1-tap multiply composite.
	void Apply(ID3D11DeviceContext *ctx, ID3D11RenderTargetView *colorRtv,
	           ID3D11DepthStencilView *curDsv, ID3D11ShaderResourceView *depthSrv,
	           const D3DVIEWPORT9 &vp, uint32_t rtW, uint32_t rtH,
	           const D3DMATRIX &proj, float projScale, uint32_t quality, float fogEnd = 0.0f,
	           bool recordingCl = false, bool *outClUsed = nullptr, bool *outClAbort = nullptr,
	           bool dumpDiag = false);

	void UpdateReplayClCbs(ID3D11DeviceContext *immCtx, float projScale, bool firstUpload,
	                       uint32_t *outMaps = nullptr);

private:
	bool EnsureShaders();
	bool EnsureTargets(uint32_t rtW, uint32_t rtH, uint32_t aoW, uint32_t aoH);
	void ReleaseAoTargets();
	void ReleaseTargets();

	ID3D11Device              *m_dev          = nullptr;
	bool                       m_shadersOk    = false;
	bool                       m_shaderErr    = false;

	ID3D11VertexShader        *m_vsFull        = nullptr;
	ID3D11ComputeShader       *m_csPrefilter   = nullptr;
	ID3D11ComputeShader       *m_csPrefilterMs = nullptr;
	ID3D11ComputeShader       *m_csGtao        = nullptr;
	ID3D11ComputeShader       *m_csDenoise     = nullptr;
	ID3D11PixelShader         *m_psApply       = nullptr;
	ID3D11Buffer              *m_cb           = nullptr;
	ID3D11BlendState          *m_blendMul     = nullptr;
	ID3D11DepthStencilState   *m_dsOff        = nullptr;
	ID3D11RasterizerState     *m_rsNoCull     = nullptr;

	ID3D11Texture2D           *m_linZTex      = nullptr;
	ID3D11ShaderResourceView  *m_linZFullSrv  = nullptr;
	ID3D11UnorderedAccessView *m_linZMipUav[kLinZMips] = {};
	uint32_t                   m_linZW        = 0;
	uint32_t                   m_linZH        = 0;

	ID3D11Texture2D           *m_aoTexA       = nullptr; // R8G8_UNORM: .r=raw AO, .g=packed 4x2-bit edges
	ID3D11ShaderResourceView  *m_aoSrvA       = nullptr;
	ID3D11UnorderedAccessView *m_aoUavA       = nullptr;
	ID3D11Texture2D           *m_aoTexB       = nullptr; // R8_UNORM: denoised AO
	ID3D11ShaderResourceView  *m_aoSrvB       = nullptr;
	ID3D11UnorderedAccessView *m_aoUavB       = nullptr;
	uint32_t                   m_aoW          = 0;
	uint32_t                   m_aoH          = 0;

	D3DVIEWPORT9               m_clVp{};
	uint32_t                   m_clRtW           = 0;
	uint32_t                   m_clRtH           = 0;
	uint32_t                   m_clQuality       = 0;
	D3DMATRIX                  m_clProj{};
	float                      m_clFogEnd        = 0.0f;
	float                      m_clLastProjScale = -1.0f;
};

} // namespace mc::gfx
