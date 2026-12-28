// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <d3d11.h>
#include <math.h>
#include <stdint.h>
#include <vector>

namespace mc::gfx {

inline bool ProjectWorldToScreen(const float w[3], const D3DMATRIX &view, const D3DMATRIX &proj,
                                 float vpW, float vpH, float &outSx, float &outSy)
{
	const float vx = w[0] * view._11 + w[1] * view._21 + w[2] * view._31 + view._41;
	const float vy = w[0] * view._12 + w[1] * view._22 + w[2] * view._32 + view._42;
	const float vz = w[0] * view._13 + w[1] * view._23 + w[2] * view._33 + view._43;
	const float vw = w[0] * view._14 + w[1] * view._24 + w[2] * view._34 + view._44;
	const float cx = vx * proj._11 + vy * proj._21 + vz * proj._31 + vw * proj._41;
	const float cy = vx * proj._12 + vy * proj._22 + vz * proj._32 + vw * proj._42;
	const float cw = vx * proj._14 + vy * proj._24 + vz * proj._34 + vw * proj._44;
	if (!isfinite(cx) || !isfinite(cy) || !isfinite(cw) || cw <= 0.05f)
		return false;
	outSx = ((cx / cw) * 0.5f + 0.5f) * vpW;
	outSy = (0.5f - (cy / cw) * 0.5f) * vpH;
	return true;
}

class FrameCmdBuffer;

constexpr uint32_t kMaxWorld2DAnchors = 511u; // Slot 0 = identity (static HUD), 1..511 = 3D anchors
constexpr uint32_t kW2DFlagLocalVeh   = 0x20u; // Welded to localOrContactVeh 100+ Hz live rigid frame
constexpr uint32_t kW2DFlagLocalPed   = 0x40u; // Welded to local ped bone 100+ Hz live pose (bits 8..15 = boneIdx)

enum World2DAnchorKind : uint32_t {
	kW2DKindNone       = 0u,
	kW2DKindCalcScreen = 1u,
	kW2DKindPed        = 2u,
	kW2DKindVehicle    = 3u,
	kW2DKindEpipolar   = 4u,
	kW2DKindMoon       = 5u,
};

struct World2DAnchor {
	float    worldPos[3];      // SimFrame N world position
	float    simDepthZ;        // Sim view-space depth (> 0)
	float    negDeltaPos[3];   // prevPos - currPos (uPrev carry-patched)
	uint32_t flags;            // bits 0..3 = World2DAnchorKind, bit 4 = hasPrevScreen
	float    screenPos[2];     // Sim screen pixel (sx, sy)
	float    prevScreenPos[2]; // SimFrame N-1 screen pixel (static-HUD guard)
};
static_assert(sizeof(World2DAnchor) == 48u, "World2DAnchor must be 48B");

struct MoonProjection {
	uint32_t start = UINT32_MAX;
	float x = 0, y = 0;
};

// CClouds draws the disc, phase mask and texture consecutively. Never match by HUD proximity.
struct MoonLayers {
	uint32_t offsets[3]{};
	uint32_t count = 0;

	bool Complete() const { return count == 3u; }
	bool Contains(uint32_t off) const
	{
		return Complete() && (off == offsets[0] || off == offsets[1] || off == offsets[2]);
	}
	void Observe(uint32_t off, bool sprite, bool textured, uint32_t src, uint32_t dst)
	{
		if (count >= 3u) return;
		if (!sprite || textured != (count != 0u) || dst != D3DBLEND_ONE ||
		    src != static_cast<uint32_t>(count == 2u ? D3DBLEND_DESTALPHA : D3DBLEND_SRCALPHA)) {
			count = UINT32_MAX;
			return;
		}
		offsets[count++] = off;
	}
};

struct CmdWorld2DAnchors {
	D3DMATRIX simView;
	D3DMATRIX simProj;
	uint32_t  vpW;
	uint32_t  vpH;
	uint32_t  anchorArenaOff;
	uint32_t  anchorCount;
};

class World2DReproj {
public:
	bool Init(ID3D11Device *dev);
	void Shutdown();

	// Called in AnalyzeMainTarget (RenderThread, before Sim pass executes).
	void BeginSimFrame(const CmdWorld2DAnchors *cmd, const World2DAnchor *anchors, uint32_t count);
	void ClearFrame();

	static constexpr uint32_t kBroadcastTagBit = 0x80000000u;
	static constexpr uint32_t kMaxTagCap       = 524288u; // 1 MB upper bound on crowded ImGui scenes

	void BindMoonLayers(ID3D11DeviceContext *ctx, const MoonLayers &layers);
	bool IsMoonTag(uint32_t base) const { return m_moonLayers.Complete() && base == m_moonTag; }
	bool IsBroadcastTag(uint32_t base) const { return (base & kBroadcastTagBit) != 0u || IsMoonTag(base); }
	static uint32_t TagBufferIndex(uint32_t base) { return base & ~kBroadcastTagBit; }
	uint32_t TagWritePos() const { return m_tagWritePos; }
	uint32_t TagCapacity() const { return m_tagCap; }
	uint32_t MoonTag(uint32_t cmdOff) const
	{
		return m_moonLayers.Contains(cmdOff) ? m_moonTag : UINT32_MAX;
	}
	bool HasActiveAnchors() const { return m_active && m_anchorCount > 0u; }
	bool HasFrameTags() const { return m_active && m_tagWritePos > 0u; }

	// Cluster & tag an eligible 2D ORTHO or RHW draw on Sim pass.
	// Returns true and sets outTagBaseIdx if at least one primitive matched a 3D anchor.
	bool TagIndexedDraw(ID3D11DeviceContext *ctx,
	                    const uint8_t *vbData, uint32_t vbBytes, uint32_t stride,
	                    const uint8_t *ibData, uint32_t ibBytes, DXGI_FORMAT ibFmt,
	                    uint32_t primType, uint32_t primCount,
	                    int32_t baseVertex, uint32_t minVertex, uint32_t numVertices, uint32_t startIndex,
	                    bool isRhw, const D3DMATRIX &wvp,
	                    uint32_t vpX, uint32_t vpY, uint32_t vpW, uint32_t vpH,
	                    bool scissorEn, const RECT &scissorRect,
	                    uint32_t &outTagBaseIdx);

	bool TagNonIndexedDraw(ID3D11DeviceContext *ctx,
	                       const uint8_t *vbData, uint32_t vbBytes, uint32_t stride,
	                       uint32_t primType, uint32_t primCount, uint32_t startVertex,
	                       bool isRhw, const D3DMATRIX &wvp,
	                       uint32_t vpX, uint32_t vpY, uint32_t vpW, uint32_t vpH,
	                       bool scissorEn, const RECT &scissorRect,
	                       uint32_t &outTagBaseIdx);
	static bool IsZStateAllowedForTag(bool isRhw, uint32_t zEnable, uint32_t zWriteEnable)
	{
		if (zEnable == 0u) return true;
		// ID3DXSprite::Begin(D3DXSPRITE_ALPHABLEND) sets ZENABLE=TRUE, ZWRITEENABLE=FALSE on ORTHO sprite batches.
		return !isRhw && zWriteEnable == 0u;
	}

	bool TagVertsOnlyDraw(ID3D11DeviceContext *ctx,
	                      const uint8_t *vbData, uint32_t vbBytes, uint32_t stride,
	                      uint32_t numVertices, uint32_t primCount,
	                      bool isRhw, const D3DMATRIX &wvp,
	                      uint32_t vpX, uint32_t vpY, uint32_t vpW, uint32_t vpH,
	                      bool scissorEn, const RECT &scissorRect,
	                      uint32_t &outTagBaseIdx);

	// Upload per-frame 8KB CB (512 float4 deltas) to b4.
	void UploadDeltaCb(ID3D11DeviceContext *ctx, const D3DMATRIX &liveView,
	                   float projScale, float backAlpha, uint32_t *outMaps, uint32_t frameSeq = 0u);
	void EnsureDeltaCbUploaded(ID3D11DeviceContext *ctx, const D3DMATRIX &liveView,
	                           float projScale, float backAlpha, uint32_t *outMaps, uint32_t frameSeq = 0u)
	{
		if (m_deltaDirty) UploadDeltaCb(ctx, liveView, projScale, backAlpha, outMaps, frameSeq);
	}

	ID3D11Buffer *TagVb() const { return m_tagVb; }
	ID3D11Buffer *DeltaCb() const { return m_cbDelta; }
	ID3D11Buffer *IdentCb() const { return m_cbIdent; }
	bool          HasCalcScreenAnchors() const { return m_hasCalcScreenAnchors; }
	bool          MatchesMain3DCam(uint32_t rtW, uint32_t rtH, const D3DMATRIX &view, const D3DMATRIX &proj) const
	{
		return m_active && rtW == m_vpW && rtH == m_vpH &&
		       memcmp(&view, &m_simView, sizeof(D3DMATRIX)) == 0 &&
		       memcmp(&proj, &m_simProj, sizeof(D3DMATRIX)) == 0;
	}

private:
	struct Cluster2D {
		float    minX, minY, maxX, maxY;
		uint32_t primCount;
		uint16_t anchorId;
		uint16_t pad;
	};
	struct PrevCluster2D {
		float    cx, cy, w, h;
		uint32_t primCount;
		uint8_t  provenHud;
	};
	struct MatchedRect2D {
		float    minX, minY, maxX, maxY;
		uint16_t anchorId;
		uint16_t flags; // bit 0 = isRhw, bit 1 = stationary projected badge
	};

	uint16_t MatchClusterToAnchor(const Cluster2D &c, bool isRhw, bool scissorEn, const RECT &sc,
	                              bool camMoved, const float prevCamPos[3], const float currCamPos[3],
	                              bool isVertsOnly = false, uint8_t *outProvenHud = nullptr);
	bool     MatchCurrentClusters(bool isRhw, bool scissorEn, const RECT &scissorRect,
	                              float x, float y, float width, float height,
	                              bool isVertsOnly = false);
	bool     TryUploadTags(ID3D11DeviceContext *ctx, const uint16_t *tags, uint32_t count, uint32_t &outBase);
	bool     TryUploadBroadcastTag(ID3D11DeviceContext *ctx, uint16_t tag, uint32_t &outBase);
	void     GrowTagVbIfNeeded();

	ID3D11Device *m_dev     = nullptr;
	ID3D11Buffer *m_tagVb   = nullptr; // 256 KB..1 MB dynamic R16_UINT (131072..524288 tags/frame)
	ID3D11Buffer *m_cbDelta = nullptr; // 8192 B dynamic CB (float4[512])
	ID3D11Buffer *m_cbIdent = nullptr; // 8192 B immutable identity CB

	bool          m_active               = false;
	bool          m_hasPrevFrame         = false;
	bool          m_deltaDirty           = false;
	bool          m_hasCalcScreenAnchors = false;
	D3DMATRIX     m_simView{};
	D3DMATRIX     m_simProj{};
	D3DMATRIX     m_prevSimView{};
	D3DMATRIX     m_prevSimProj{};
	float         m_simCamPos[3]    = {};
	float         m_prevCamPos[3]   = {};
	float         m_deltaBuf[512u * 4u] = {};
	uint32_t      m_vpW             = 0;
	uint32_t      m_vpH             = 0;
	MoonLayers    m_moonLayers{}; // [RenderThread] Valid only for the current sim command buffer.
	uint32_t      m_moonTag = UINT32_MAX;
	uint32_t      m_anchorCount     = 0;
	uint32_t      m_tagWritePos     = 0;
	uint32_t      m_tagCap          = 131072u;
	uint32_t      m_tagOverflowNeed = 0u;

	World2DAnchor              m_anchors[kMaxWorld2DAnchors + 1u]{};
	std::vector<Cluster2D>     m_clusters;
	std::vector<PrevCluster2D> m_prevClusters;
	std::vector<PrevCluster2D> m_currClusters;
	std::vector<MatchedRect2D> m_matchedRects;
	std::vector<uint32_t>      m_primCluster;
	std::vector<uint16_t>      m_scratchTags;
};

} // namespace mc::gfx
