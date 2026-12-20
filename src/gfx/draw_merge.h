// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

// Draw-call merging for the D3D9 proxy.
//
// GTA:SA submits long runs of consecutive primitives that differ only in their index range: the same
// vertex/index buffers, the same shaders, textures, samplers and render states. Every such pair costs
// a full DrawIndexed replay on the render thread plus a driver call, which is pure overhead: the two
// draws rasterise exactly the same triangles in exactly the same order as one merged draw would.
//
// The proxy records into a flat command stream, so merging needs no reordering and no deferral: when
// nothing was recorded between two draws, the shadow state is provably unchanged and the previously
// emitted command can simply be widened in place. "Nothing was recorded" is checked with the stream's
// monotonically increasing emit counter - every state setter, every upload flush, every target change
// bumps it, so an unchanged counter is the whole state-equality proof.
//
// Only list topologies merge. Strips and fans carry implicit adjacency: joining two LINESTRIP or
// TRIANGLESTRIP runs would fabricate the bridging primitive, and a fan cannot be widened at all
// (the recorder already expands fans into lists, see CmdDrawIndexed::fanArenaOff).

#include <stddef.h>
#include <stdint.h>

namespace mc::gfx {

enum class MergeDrawKind : uint8_t {
	None    = 0,
	Prim    = 1, // DrawPrimitive
	Indexed = 2, // DrawIndexedPrimitive
};

// Primitive counts are plain uint32 in the command stream; keep D3DPRIMITIVETYPE values here so the
// header stays free of d3d9.h and can be unit-tested on any host.
enum : uint32_t {
	kPrimPointList    = 1u,
	kPrimLineList     = 2u,
	kPrimLineStrip    = 3u,
	kPrimTriangleList = 4u,
	kPrimTriangleStrip = 5u,
	kPrimTriangleFan  = 6u,
};

// Elements (vertices or indices) consumed by a primitive count, mirroring VertCountForPrims().
inline uint32_t MergePrimVerts(uint32_t primType, uint32_t primCount)
{
	switch (primType) {
	case kPrimPointList:     return primCount;
	case kPrimLineList:      return primCount * 2u;
	case kPrimLineStrip:     return primCount + 1u;
	case kPrimTriangleList:  return primCount * 3u;
	case kPrimTriangleStrip: return primCount + 2u;
	case kPrimTriangleFan:   return primCount + 2u;
	default:                 return 0u;
	}
}

// D3D11Executor::BindPipelineForDraw() classifies a z-less, unlit, untextured TRIANGLELIST with at most
// this many primitives as a flat sky-gradient curtain and keeps the sim view for it instead of handing it
// the live 1000 Hz camera. The class is a function of primCount, so a merge that pushes the count over the
// boundary would silently reclassify the draw and change the view matrix in Replay. Both halves and the
// merged result therefore have to land in the same bucket - the constant is shared with the executor so
// the two can never drift apart.
constexpr uint32_t kFlatSkyGradMaxPrims = 16u;

inline bool IsFlatSkyGradClass(uint32_t primCount)
{
	return primCount > 0u && primCount <= kFlatSkyGradMaxPrims;
}

// Only lists can be widened: their element ranges are independent (stride == element count).
inline bool CanMergeListPrimitive(uint32_t primType)
{
	return primType == kPrimPointList || primType == kPrimLineList || primType == kPrimTriangleList;
}

struct MergeDrawState {
	MergeDrawKind kind       = MergeDrawKind::None;
	uint32_t     primType    = 0;
	int32_t      baseVertex  = 0;
	uint32_t     rangeStart  = 0; // startVertex / startIndex of the first merged draw
	uint32_t     primCount   = 0;
	uint32_t     minVertex   = 0;
	uint32_t     numVertices = 0;
	size_t       cmdOff      = 0; // offset of the CmdHeader of the emitted draw
	uint32_t     frameSeq    = 0; // FrameCmdBuffer::FrameSeq() the draw was recorded in
	uint32_t     emitSeq     = 0; // FrameCmdBuffer::EmitSeq() right after the draw was recorded
	bool         fanExpanded = false;
};

struct MergeDrawResult {
	bool     merged     = false;
	uint32_t primCount  = 0;
	uint32_t minVertex  = 0;
	uint32_t numVertices = 0;
};

// Decides whether `next` extends `prev` and, if so, what the widened command payload must contain.
inline MergeDrawResult TryMergeDraws(const MergeDrawState &prev, MergeDrawKind kind, uint32_t primType,
                                     int32_t baseVertex, uint32_t rangeStart, uint32_t primCount,
                                     uint32_t minVertex, uint32_t numVertices, uint32_t emitSeqNow,
                                     uint32_t frameSeqNow, bool fanExpanded)
{
	MergeDrawResult r{};
	if (prev.kind == MergeDrawKind::None || prev.kind != kind) return r;
	if (prev.emitSeq != emitSeqNow) return r; // something else was recorded in between: state not provably equal
	if (prev.frameSeq != frameSeqNow) return r; // a new frame restarts the stream: stale offsets are meaningless
	if (prev.fanExpanded || fanExpanded) return r;
	if (prev.primType != primType) return r;
	if (!CanMergeListPrimitive(primType)) return r;
	if (primCount == 0u || prev.primCount == 0u) return r;
	if (primCount > 0xFFFFFFFFu - prev.primCount) return r; // primitive count overflow
	if (kind == MergeDrawKind::Indexed && prev.baseVertex != baseVertex) return r;

	const uint32_t prevElems = MergePrimVerts(primType, prev.primCount);
	if (prevElems == 0u) return r;
	// The next range must start exactly where the previous one ended, otherwise the merged draw would
	// pull in elements the game never asked for.
	if (rangeStart != prev.rangeStart + prevElems) return r;

	// Render-class guard: the merged draw must classify exactly like both of its halves. All other terms
	// of the executor's classification (topology, texture stage 0, Z/ZWrite/Lighting) are already equal by
	// construction here - only primCount can cross a boundary.
	const uint32_t mergedPrims = prev.primCount + primCount;
	const bool mergedClass = IsFlatSkyGradClass(mergedPrims);
	if (mergedClass != IsFlatSkyGradClass(prev.primCount) || mergedClass != IsFlatSkyGradClass(primCount)) return r;

	r.merged    = true;
	r.primCount = mergedPrims;
	if (kind == MergeDrawKind::Indexed) {
		// numVertices is only a hint for D3D11 and a dirty-range hint for dynamic buffers, so the union
		// of both ranges is always safe (a superset can never drop vertices the draw reads).
		const uint32_t prevEnd = prev.minVertex + prev.numVertices;
		const uint32_t nextEnd = minVertex + numVertices;
		r.minVertex   = prev.minVertex < minVertex ? prev.minVertex : minVertex;
		const uint32_t maxEnd = prevEnd > nextEnd ? prevEnd : nextEnd;
		r.numVertices = maxEnd >= r.minVertex ? maxEnd - r.minVertex : 0u;
	}
	return r;
}


// ---------------------------------------------------------------------------------------------------
// Immediate-mode draws (DrawPrimitiveUP) take a different route: the proxy copies the caller's vertices
// into the command-stream arena and replays them from a shared streaming vertex buffer, so there is no
// vertex/index buffer to compare. What makes two of them mergeable is the arena itself: the recorder
// appends vertices in call order, so "the next draw starts exactly where the previous one ended" is the
// same proof of adjacency the buffer path uses with index ranges, and the replayed draw reads one
// contiguous vertex span instead of two.
//
// This is where the overlay-heavy frames live: HUD, text, radar and menu drawing is thousands of
// immediate-mode calls per frame, most of them with unchanged state between them.
// ---------------------------------------------------------------------------------------------------
// Longest vertex stride the strip bridge can copy (xyzrhw + diffuse + 2 uv sets is 40 bytes; 64 leaves
// room for mod vertex formats).
constexpr uint32_t kMergeMaxBridgeStride = 64u;

struct MergeUpDrawState {
	bool     valid     = false;
	uint32_t primType  = 0;
	uint32_t stride    = 0;
	uint32_t arenaOff  = 0; // arena offset of the first merged draw's vertices
	uint32_t vertBytes = 0;
	uint32_t primCount = 0;
	size_t   cmdOff    = 0;
	uint32_t frameSeq  = 0;
	uint32_t emitSeq   = 0;
	// Copy of the last vertex of the recorded draw, so two strips can be stitched with a degenerate
	// bridge. Only filled for strips, and only while the stride fits.
	uint8_t  lastVert[kMergeMaxBridgeStride];
};

struct MergeUpDrawResult {
	bool     merged     = false;
	uint32_t primCount  = 0;
	uint32_t vertBytes  = 0;
};


// Two consecutive TRIANGLESTRIP draws with identical state can become one strip by repeating the last
// vertex of the first and the first vertex of the second: the two bridging triangles are degenerate and
// rasterise nothing, and the draw order (and therefore blending) is preserved.
//
// Unlike the list path this needs no arena adjacency - the recorder writes the two bridge vertices
// itself - so the only requirements are the state proof, equal stride, a strip on both sides, at least
// one triangle in each half, no overflow and the same flat-sky class as both halves.
struct MergeUpStripResult {
	bool     merged     = false;
	uint32_t primCount  = 0; // includes the two degenerate bridging triangles
	uint32_t vertBytes  = 0;
	uint32_t bridgeBytes = 0; // 2 * stride, reserved in front of the next strip's vertices
};

inline MergeUpStripResult TryMergeUpStrips(const MergeUpDrawState &prev, uint32_t primType, uint32_t stride,
                                           uint32_t primCount, uint32_t emitSeqNow, uint32_t frameSeqNow)
{
	MergeUpStripResult r{};
	if (!prev.valid) return r;
	if (primType != kPrimTriangleStrip || prev.primType != kPrimTriangleStrip) return r;
	if (prev.emitSeq != emitSeqNow || prev.frameSeq != frameSeqNow) return r;
	if (stride == 0u || stride != prev.stride || stride > kMergeMaxBridgeStride) return r;
	if (primCount == 0u || prev.primCount == 0u) return r;
	if (primCount > 0xFFFFFFFFu - prev.primCount - 2u) return r; // + 2 bridging triangles
	if (stride > (0xFFFFFFFFu - prev.vertBytes) / 2u) return r;

	const uint32_t mergedPrims = prev.primCount + 2u + primCount;
	const bool mergedClass = IsFlatSkyGradClass(mergedPrims);
	if (mergedClass != IsFlatSkyGradClass(prev.primCount) || mergedClass != IsFlatSkyGradClass(primCount)) return r;

	r.merged      = true;
	r.primCount   = mergedPrims;
	r.bridgeBytes = stride * 2u;
	r.vertBytes   = prev.vertBytes + r.bridgeBytes + MergePrimVerts(primType, primCount) * stride;
	return r;
}

inline MergeUpDrawResult TryMergeUpDraws(const MergeUpDrawState &prev, uint32_t primType, uint32_t stride,
                                         uint32_t arenaOff, uint32_t vertBytes, uint32_t primCount,
                                         uint32_t emitSeqNow, uint32_t frameSeqNow)
{
	MergeUpDrawResult r{};
	if (!prev.valid) return r;
	if (prev.emitSeq != emitSeqNow) return r;  // something else was recorded in between
	if (prev.frameSeq != frameSeqNow) return r; // new frame: arena offsets restart
	if (prev.primType != primType || prev.stride != stride) return r;
	if (stride == 0u) return r;
	if (!CanMergeListPrimitive(primType)) return r;
	if (primCount == 0u || prev.primCount == 0u || vertBytes == 0u) return r;
	if (primCount > 0xFFFFFFFFu - prev.primCount) return r;
	if (vertBytes > 0xFFFFFFFFu - prev.vertBytes) return r;
	// The vertices of the next draw must begin exactly where the previous draw's vertices ended:
	// anything else would either drop vertices or replay bytes the game never submitted here.
	if (arenaOff != prev.arenaOff + prev.vertBytes) return r;

	const uint32_t mergedPrims = prev.primCount + primCount;
	const bool mergedClass = IsFlatSkyGradClass(mergedPrims);
	if (mergedClass != IsFlatSkyGradClass(prev.primCount) || mergedClass != IsFlatSkyGradClass(primCount)) return r;

	r.merged    = true;
	r.primCount = mergedPrims;
	r.vertBytes = prev.vertBytes + vertBytes;
	return r;
}

} // namespace mc::gfx
