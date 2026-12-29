// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <d3d11.h>
#include <math.h>
#include <stdint.h>
#include <unordered_map>
#include <vector>

namespace mc::gfx {

// CLabel text from SA-MP RPC 36 uses a 4096-byte buffer including its terminator.
inline constexpr uint32_t kWorldLabelTextCapacity = 4096u;

struct WorldTextAnchor {
	float    pos[3];
	float    negDeltaPos[3]; // prevPos - currPos (sub-tick nametag/label interpolation)
	uint32_t color;          // D3DCOLOR 0xAARRGGBB
	uint8_t  flags;          // bit0=shadow, bit1=nametag, bit2=healthbar, bit3=localVeh, bit4=localPed
	uint8_t  liveBoneIdx;    // bone index when kWorldTextFlagLocalPed is set
	uint8_t  pad[2];
	float    health;         // valid when kWorldTextFlagHealthBar is set (0..100)
	float    armor;          // valid when kWorldTextFlagHealthBar is set (0..100)
	uint32_t labelTextOffset; // relative to the batch's label strings in the frame arena
	char     text[160];      // inline nametag text
};
static_assert(sizeof(WorldTextAnchor) == 204u);

static constexpr uint8_t kWorldTextFlagShadow    = 0x01u;
static constexpr uint8_t kWorldTextFlagNameTag   = 0x02u;
static constexpr uint8_t kWorldTextFlagHealthBar = 0x04u;
static constexpr uint8_t kWorldTextFlagLocalVeh  = 0x08u;
static constexpr uint8_t kWorldTextFlagLocalPed  = 0x10u;
static constexpr uint8_t kWorldTextFlagAfkIcon   = 0x20u; // SA-MP AFK hourglass icon (CPlayerTags::DrawLabel status == 2)

struct WorldTextLiveMotion {
	bool  hasVeh = false;
	float vehPivot[3]{};
	float vehDeltaPos[3]{};
	float vehDeltaQuat[4]{ 0.0f, 0.0f, 0.0f, 1.0f };
	bool  hasPed = false;
	float pedBoneDeltas[4][3]{};
};

// Matches vanilla samp.dll CPlayerTags::DrawHealthBar (0.3.7-R1 0x068ACD / 0.3.7-R3-1 0x06CA3D):
// skips only health < 0.0f (plus non-finite guard) so alive players with truncated byteHealth == 0
// still render their empty HP bar and armor bar instead of vanishing.
inline bool IsValidHealthBarValue(float health)
{
	return isfinite(health) && health >= 0.0f;
}

// Matches vanilla samp.dll CPlayerTags::DrawLabel (0.3.7-R1 0x0686C0): draws the SAMPAUX3
// hourglass icon only when bDrawStatus != 0 and status == 2 (player paused / AFK).
inline constexpr bool ShouldDrawNameTagAfkIcon(int bDrawStatus, int status) noexcept
{
	return (bDrawStatus != 0) && (status == 2);
}

// GPU-reprojected 1000+ Hz 3D world-text & nametag renderer (Pass 4).
// Owned strictly by D3D11Executor on [RenderThread]. Zero GTA memory reads.
class WorldTextGpuRenderer {
public:
	static constexpr uint32_t kAtlasSize         = 1024u;
	static constexpr uint32_t kMaxGlyphInsts     = 32768u;
	static constexpr uint32_t kMaxGlyphInstsVirt = 8192u;

	bool Init(ID3D11Device *dev, bool isVirtualGpu = false);
	void Shutdown();

	// Draws all anchors in 1 single GPU-reprojected instanced draw call using the live View & Proj matrices.
	void Draw(ID3D11DeviceContext *ctx, const D3DMATRIX &view, const D3DMATRIX &proj,
	          uint32_t vpW, uint32_t vpH,
	          const WorldTextAnchor *anchors, uint32_t anchorCount,
	          float subTickBackAlpha = 0.0f,
	          uint64_t frameSeq = 0u, bool recordingCl = false,
	          bool *outClUsed = nullptr, bool *outClAbort = nullptr,
	          const char *labelText = nullptr,
	          const WorldTextLiveMotion *liveMotion = nullptr);

	void UpdateReplayClCb(ID3D11DeviceContext *immCtx, const D3DMATRIX &view, const D3DMATRIX &proj,
	                      uint32_t vpW, uint32_t vpH, float subTickBackAlpha,
	                      uint32_t *outMaps = nullptr,
	                      const WorldTextLiveMotion *liveMotion = nullptr);

	uint32_t PedBoneSlots(uint8_t outBones[4]) const;

private:
	struct GlyphInfo {
		float   u0, v0, u1, v1;
		float   w, h;
		float   bearingX, bearingY;
		float   advance;
		bool    hasBitmap;
	};

	struct GlyphInstance {
		float    worldPos[3];
		uint32_t colorRgba;
		float    pxOffset[2];
		float    pxSize[2];
		float    uvRect[4];
		uint32_t flags; // bit0=shadow, bit1=localVeh, bit2=localPed, bits8..9=pedBoneSlot
		float    negDeltaPos[3];
	};
	static_assert(sizeof(GlyphInstance) == 64u);

	struct CachedBatch {
		const WorldTextAnchor *ptr         = nullptr;
		uint32_t               anchorCount = 0u;
		uint32_t               startInst   = 0u;
		uint32_t               instCount   = 0u;
	};
	static constexpr uint32_t kMaxCachedBatches = 16u;
	// Four virtual-GPU buffers at this limit consume 32 MiB in the x86 process.
	static constexpr uint32_t kGlyphInstanceLimit = 131072u;

	bool EnsureResources(uint32_t vpH);
	bool CreateGpuResources();
	bool CreateInstanceBuffers(uint32_t capacity);
	void ReleaseGpuResources();
	bool RebuildFont(int32_t lfHeight, uint32_t weight, uint8_t italic, uint8_t charSet,
	                 uint8_t quality, uint8_t pitchAndFamily, const wchar_t *faceName, uint32_t fontGen);
	const GlyphInfo &GetOrRasterizeGlyph(wchar_t ch, bool &dirtyOut);
	const GlyphInfo &GetOrRasterizeAfkIcon(bool inner, bool &dirtyOut);
	void UploadAtlas(ID3D11DeviceContext *ctx);
	void AppendAnchorInstances(const WorldTextAnchor &a, const char *text);

	ID3D11Device             *m_dev               = nullptr;
	bool                      m_initOk            = false;
	bool                      m_useDefaultInstBuf = false;
	bool                      m_canAppendInst    = false;
	uint32_t                  m_maxGlyphInsts     = kMaxGlyphInsts;
	ID3D11VertexShader       *m_vs           = nullptr;
	ID3D11PixelShader        *m_psOutline    = nullptr;
	ID3D11PixelShader        *m_ps           = nullptr;
	ID3D11InputLayout        *m_il           = nullptr;
	ID3D11Buffer             *m_identIdsVb   = nullptr;
	static constexpr uint32_t kInstRing = 4u;
	ID3D11Buffer             *m_cb           = nullptr;
	ID3D11Buffer             *m_instBuf[kInstRing] = {};
	ID3D11ShaderResourceView *m_instSrv[kInstRing] = {};
	uint32_t                  m_instRingIdx        = 0u;
	ID3D11Texture2D          *m_atlasTex     = nullptr;
	ID3D11ShaderResourceView *m_atlasSrv     = nullptr;
	ID3D11SamplerState       *m_sampler      = nullptr;
	ID3D11BlendState         *m_blend        = nullptr;
	ID3D11DepthStencilState  *m_dsOff        = nullptr;
	ID3D11RasterizerState    *m_rsNoCull     = nullptr;

	// GDI glyph rasterizer (created lazily on RenderThread)
	void                     *m_hdc          = nullptr; // HDC
	void                     *m_hfont        = nullptr; // HFONT
	void                     *m_dib          = nullptr; // HBITMAP (64x64 top-down DIBSection)
	void                     *m_oldDib       = nullptr; // HGDIOBJ
	uint32_t                 *m_dibBits      = nullptr;
	int                       m_fontPx       = 0;
	uint32_t                  m_fontWeight   = FW_BOLD;
	uint8_t                   m_fontItalic   = 0u;
	uint8_t                   m_fontQuality  = ANTIALIASED_QUALITY;
	uint32_t                  m_fontGen      = 0u;
	wchar_t                   m_fontFace[32] = L"Arial";
	float                     m_lineHeight   = 16.0f;
	float                     m_ascent       = 12.0f;
	uint32_t                  m_shelfX       = 1u;
	uint32_t                  m_shelfY       = 1u;
	uint32_t                  m_shelfH       = 0u;
	bool                      m_atlasDirty   = false;
	bool                      m_triedSampAux = false;
	uint32_t                  m_dirtyY0      = 0u;
	uint32_t                  m_dirtyY1      = 0u;
	std::vector<uint8_t>      m_atlasCpu;
	std::vector<uint8_t>      m_scratchBmp;
	std::unordered_map<uint32_t, GlyphInfo> m_glyphs;
	std::vector<GlyphInstance> m_insts;
	wchar_t                    m_labelScratch[kWorldLabelTextCapacity]; // [RenderThread]
	uint64_t                  m_cachedFrameSeq   = 0u;
	uint32_t                  m_cachedInstCount  = 0u;
	uint32_t                  m_cachedVpH        = 0u;
	uint32_t                  m_cachedBatchCount = 0u;
	CachedBatch               m_cachedBatches[kMaxCachedBatches]{};
	uint8_t                   m_pedBoneSlots[4]{};
	uint32_t                  m_pedBoneSlotCount = 0u;
	uint8_t                   AllocPedBoneSlot(uint8_t boneIdx);
};

} // namespace mc::gfx
