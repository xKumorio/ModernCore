// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/draw_merge.h"

#include <stdio.h>

using namespace mc::gfx;

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

MergeDrawState Prev(MergeDrawKind kind, uint32_t primType, uint32_t rangeStart, uint32_t primCount,
                    uint32_t emitSeq, int32_t baseVertex = 0, uint32_t minVertex = 0, uint32_t numVertices = 0,
                    bool fanExpanded = false)
{
	MergeDrawState s{};
	s.kind        = kind;
	s.primType    = primType;
	s.rangeStart  = rangeStart;
	s.primCount   = primCount;
	s.emitSeq     = emitSeq;
	s.baseVertex  = baseVertex;
	s.minVertex   = minVertex;
	s.numVertices = numVertices;
	s.fanExpanded = fanExpanded;
	s.frameSeq    = 1u;
	return s;
}

MergeDrawResult Try(const MergeDrawState &prev, MergeDrawKind kind, uint32_t primType, int32_t baseVertex,
                    uint32_t rangeStart, uint32_t primCount, uint32_t minVertex = 0u, uint32_t numVertices = 0u,
                    uint32_t emitSeqNow = 1u, uint32_t frameSeqNow = 1u, bool fanExpanded = false)
{
	return TryMergeDraws(prev, kind, primType, baseVertex, rangeStart, primCount, minVertex, numVertices,
	                     emitSeqNow, frameSeqNow, fanExpanded);
}


MergeUpDrawState UpPrev(uint32_t primType, uint32_t stride, uint32_t arenaOff, uint32_t vertBytes,
                        uint32_t primCount, uint32_t emitSeq = 5u, uint32_t frameSeq = 1u, bool valid = true)
{
	MergeUpDrawState s{};
	s.valid     = valid;
	s.primType  = primType;
	s.stride    = stride;
	s.arenaOff  = arenaOff;
	s.vertBytes = vertBytes;
	s.primCount = primCount;
	s.emitSeq   = emitSeq;
	s.frameSeq  = frameSeq;
	return s;
}

} // namespace

int main()
{
	// --- element counts mirror VertCountForPrims() -----------------------------------------------
	Check(MergePrimVerts(kPrimPointList, 7u) == 7u, "point list consumes primCount elements");
	Check(MergePrimVerts(kPrimLineList, 3u) == 6u, "line list consumes 2 per primitive");
	Check(MergePrimVerts(kPrimLineStrip, 3u) == 4u, "line strip consumes primCount + 1");
	Check(MergePrimVerts(kPrimTriangleList, 3u) == 9u, "triangle list consumes 3 per primitive");
	Check(MergePrimVerts(kPrimTriangleStrip, 3u) == 5u, "triangle strip consumes primCount + 2");
	Check(MergePrimVerts(kPrimTriangleFan, 3u) == 5u, "triangle fan consumes primCount + 2");
	Check(MergePrimVerts(0u, 3u) == 0u, "unknown primitive type has no elements");
	Check(MergePrimVerts(99u, 3u) == 0u, "out of range primitive type has no elements");

	// --- the happy path --------------------------------------------------------------------------
	{
		const auto prev = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 30u, 10u, 42u);
		const auto r = Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 60u, 5u, 0u, 0u, 42u);
		Check(r.merged, "contiguous indexed triangle lists merge");
		Check(r.primCount == 15u, "merged primitive count is the sum");
	}

	// --- the range must be exactly adjacent ------------------------------------------------------
	{
		const auto prev = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 30u, 10u, 42u);
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 61u, 5u, 0u, 0u, 42u).merged,
		      "a gap between index ranges blocks merging");
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 59u, 5u, 0u, 0u, 42u).merged,
		      "an overlapping index range blocks merging");
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 0u, 5u, 0u, 0u, 42u).merged,
		      "an earlier index range blocks merging");
	}

	// --- anything recorded in between, or a new frame, proves the state is not comparable ---------
	{
		const auto prev = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 30u, 10u, 42u);
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 60u, 5u, 0u, 0u, 43u).merged,
		      "a command recorded between the draws blocks merging");
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 60u, 5u, 0u, 0u, 42u, 2u).merged,
		      "a new frame blocks merging (stale stream offsets)");
	}
	{
		const auto prev = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 4u, 7u);
		Check(Try(prev, MergeDrawKind::Prim, kPrimTriangleList, 0, 12u, 4u, 0u, 0u, 7u).merged,
		      "non-indexed draws merge when nothing intervenes");
		Check(!Try(prev, MergeDrawKind::Prim, kPrimTriangleList, 0, 12u, 4u, 0u, 0u, 8u).merged,
		      "non-indexed draws do not merge across a recorded command");
	}

	// --- indexed and non-indexed draws never merge into each other -------------------------------
	{
		const auto prev = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 4u, 7u);
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 12u, 4u, 0u, 0u, 7u).merged,
		      "indexed and non-indexed draws are not merged together");
		Check(!Try(MergeDrawState{}, MergeDrawKind::Prim, kPrimTriangleList, 0, 0u, 1u).merged,
		      "an empty merge state never merges");
	}

	// --- primitive type and baseVertex must match ------------------------------------------------
	{
		const auto prev = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 0u, 4u, 1u);
		Check(!Try(prev, MergeDrawKind::Indexed, kPrimLineList, 0, 12u, 4u).merged,
		      "different primitive types do not merge");
		const auto prevBv = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 0u, 4u, 1u, 100, 0u, 0u);
		Check(!Try(prevBv, MergeDrawKind::Indexed, kPrimTriangleList, 101, 12u, 4u).merged,
		      "a different baseVertex blocks merging");
		Check(Try(prevBv, MergeDrawKind::Indexed, kPrimTriangleList, 100, 12u, 4u).merged,
		      "an equal baseVertex allows merging");
	}

	// --- strips and fans are excluded: implicit adjacency would fabricate primitives --------------
	{
		const auto strip = Prev(MergeDrawKind::Indexed, kPrimTriangleStrip, 0u, 4u, 1u);
		Check(!Try(strip, MergeDrawKind::Indexed, kPrimTriangleStrip, 0, 6u, 4u).merged, "triangle strips do not merge");
		const auto lineStrip = Prev(MergeDrawKind::Prim, kPrimLineStrip, 0u, 4u, 1u);
		Check(!Try(lineStrip, MergeDrawKind::Prim, kPrimLineStrip, 0, 5u, 4u).merged, "line strips do not merge");
		const auto fan = Prev(MergeDrawKind::Indexed, kPrimTriangleFan, 0u, 4u, 1u);
		Check(!Try(fan, MergeDrawKind::Indexed, kPrimTriangleFan, 0, 6u, 4u).merged, "triangle fans do not merge");
		const auto expanded = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 0u, 4u, 1u, 0, 0u, 0u, true);
		Check(!Try(expanded, MergeDrawKind::Indexed, kPrimTriangleList, 0, 12u, 4u).merged,
		      "a fan-expanded draw never merges");
		Check(!Try(fan, MergeDrawKind::Indexed, kPrimTriangleList, 0, 6u, 4u).merged,
		      "a topology switch out of a fan does not merge");
	}

	// --- point and line lists do merge, with their own stride ------------------------------------
	{
		const auto pts = Prev(MergeDrawKind::Indexed, kPrimPointList, 5u, 6u, 3u);
		const auto rp = Try(pts, MergeDrawKind::Indexed, kPrimPointList, 0, 11u, 6u, 0u, 0u, 3u);
		Check(rp.merged && rp.primCount == 12u, "point lists merge on a one-element stride");
		const auto lines = Prev(MergeDrawKind::Indexed, kPrimLineList, 5u, 6u, 3u);
		const auto rl = Try(lines, MergeDrawKind::Indexed, kPrimLineList, 0, 17u, 6u, 0u, 0u, 3u);
		Check(rl.merged && rl.primCount == 12u, "line lists merge on a two-element stride");
	}

	// --- vertex range union ----------------------------------------------------------------------
	{
		const auto prev = Prev(MergeDrawKind::Indexed, kPrimTriangleList, 0u, 4u, 1u, 0, 10u, 20u); // [10,30)
		const auto r = Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 12u, 4u, 50u, 10u);
		Check(r.merged, "vertex range union merges");
		Check(r.minVertex == 10u, "union keeps the smaller minVertex");
		Check(r.numVertices == 50u, "union spans both ranges (10..60)");
		const auto inner = Try(prev, MergeDrawKind::Indexed, kPrimTriangleList, 0, 12u, 4u, 12u, 4u);
		Check(inner.merged && inner.minVertex == 10u && inner.numVertices == 20u,
		      "a nested vertex range does not shrink the union");
	}

	// --- degenerate inputs ----------------------------------------------------------------------
	{
		const auto prev = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 4u, 1u);
		Check(!Try(prev, MergeDrawKind::Prim, kPrimTriangleList, 0, 12u, 0u).merged, "a zero primitive count never merges");
		const auto prevZero = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 0u, 1u);
		Check(!Try(prevZero, MergeDrawKind::Prim, kPrimTriangleList, 0, 0u, 4u).merged,
		      "a previous zero primitive count never merges");
		const auto big = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 0xFFFFFFF0u, 1u);
		Check(!Try(big, MergeDrawKind::Prim, kPrimTriangleList, 0, 0xFFFFFFF0u * 3u, 0x20u).merged,
		      "a primitive count overflow blocks merging");
	}

	// --- render-class boundary: the executor keeps the sim view for a z-less, unlit, untextured
	// TRIANGLELIST of at most kFlatSkyGradMaxPrims primitives. A merge must never push a draw across it,
	// otherwise Replay hands the merged draw the live camera and the view matrix changes.
	{
		Check(IsFlatSkyGradClass(1u) && IsFlatSkyGradClass(8u) && IsFlatSkyGradClass(16u),
		      "flat-sky class covers 1..16 primitives");
		Check(!IsFlatSkyGradClass(0u) && !IsFlatSkyGradClass(17u) && !IsFlatSkyGradClass(4096u),
		      "flat-sky class excludes 0 and everything above the boundary");

		const auto eight = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 8u, 1u);
		const auto ok = Try(eight, MergeDrawKind::Prim, kPrimTriangleList, 0, 24u, 8u);
		Check(ok.merged && ok.primCount == 16u, "8+8 stays on the small side of the boundary and merges");

		const auto nine = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 9u, 1u);
		const auto crosses = Try(nine, MergeDrawKind::Prim, kPrimTriangleList, 0, 27u, 9u);
		Check(!crosses.merged, "9+9 would cross the 16-primitive boundary and must not merge");

		const auto sixteen = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 16u, 1u);
		Check(!Try(sixteen, MergeDrawKind::Prim, kPrimTriangleList, 0, 48u, 1u).merged,
		      "16+1 leaves the small side and must not merge");

		const auto big = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 20u, 1u);
		const auto bigOk = Try(big, MergeDrawKind::Prim, kPrimTriangleList, 0, 60u, 20u);
		Check(bigOk.merged, "20+20 stays on the large side of the boundary and merges");

		const auto one = Prev(MergeDrawKind::Prim, kPrimTriangleList, 0u, 1u, 1u);
		Check(Try(one, MergeDrawKind::Prim, kPrimTriangleList, 0, 3u, 1u).merged, "1+1 stays small and merges");
	}


	// --- immediate-mode (DrawPrimitiveUP) merging ------------------------------------------------
	{
		const auto up = UpPrev(kPrimTriangleList, 24u, 1024u, 24u * 4u, 4u);
		const auto r  = TryMergeUpDraws(up, kPrimTriangleList, 24u, 1024u + 24u * 4u, 24u * 4u, 4u, 5u, 1u);
		Check(r.merged && r.primCount == 8u && r.vertBytes == 24u * 8u,
		      "contiguous arena spans with equal stride merge into one draw");

		Check(!TryMergeUpDraws(up, kPrimTriangleList, 24u, 1024u + 24u * 4u + 8u, 24u * 4u, 4u, 5u, 1u).merged,
		      "a gap in the arena (some other upload landed between) must not merge");

		Check(!TryMergeUpDraws(up, kPrimTriangleList, 32u, 1024u + 24u * 4u, 32u * 4u, 4u, 5u, 1u).merged,
		      "a different vertex stride must not merge");

		Check(!TryMergeUpDraws(up, kPrimTriangleList, 24u, 1024u + 24u * 4u, 24u * 4u, 4u, 6u, 1u).merged,
		      "a recorded command between the draws must not merge");

		Check(!TryMergeUpDraws(up, kPrimTriangleList, 24u, 1024u + 24u * 4u, 24u * 4u, 4u, 5u, 2u).merged,
		      "a new frame restarts the arena and must not merge");

		Check(!TryMergeUpDraws(up, kPrimTriangleStrip, 24u, 1024u + 24u * 4u, 24u * 2u, 4u, 5u, 1u).merged,
		      "strips carry implicit adjacency and must not merge");
		Check(!TryMergeUpDraws(up, kPrimTriangleFan, 24u, 1024u + 24u * 4u, 24u * 4u, 4u, 5u, 1u).merged,
		      "fans must not merge");

		const auto invalid = UpPrev(kPrimTriangleList, 24u, 0u, 24u, 1u, 5u, 1u, false);
		Check(!TryMergeUpDraws(invalid, kPrimTriangleList, 24u, 24u, 24u, 1u, 5u, 1u).merged,
		      "an unarmed state never merges");

		const auto small = UpPrev(kPrimTriangleList, 12u, 0u, 12u * 8u, 8u);
		Check(TryMergeUpDraws(small, kPrimTriangleList, 12u, 12u * 8u, 12u * 8u, 8u, 5u, 1u).merged,
		      "8+8 stays below the flat-sky boundary and merges");
		const auto nine = UpPrev(kPrimTriangleList, 12u, 0u, 12u * 9u, 9u);
		Check(!TryMergeUpDraws(nine, kPrimTriangleList, 12u, 12u * 9u, 12u * 9u, 9u, 5u, 1u).merged,
		      "9+9 would cross the 16-primitive boundary and must not merge");

		const auto giant = UpPrev(kPrimTriangleList, 4u, 0u, 0xFFFFFF00u, 0x20000000u);
		Check(!TryMergeUpDraws(giant, kPrimTriangleList, 4u, 0xFFFFFF00u, 0x20000000u, 0x20000000u, 5u, 1u).merged,
		      "a vertex-byte or primitive-count overflow must not merge");
	}


	// --- TRIANGLESTRIP stitching ----------------------------------------------------------------
	{
		const MergeUpDrawState strip = UpPrev(kPrimTriangleStrip, 20u, 4096u, 20u * 4u, 4u);
		const auto r = TryMergeUpStrips(strip, kPrimTriangleStrip, 20u, 6u, 5u, 1u);
		Check(r.merged, "two adjacent strips with equal stride stitch together");
		Check(r.primCount == 12u, "the merged strip reports both halves plus two bridging triangles");
		Check(r.bridgeBytes == 40u, "the bridge reserves two vertices");
		Check(r.vertBytes == 20u * 4u + 40u + 20u * 8u,
		      "the merged strip covers both vertex spans plus the bridge (6 triangles == 8 strip vertices)");

		Check(!TryMergeUpStrips(strip, kPrimTriangleStrip, 24u, 6u, 5u, 1u).merged, "a different stride must not stitch");
		Check(!TryMergeUpStrips(strip, kPrimTriangleStrip, 20u, 6u, 6u, 1u).merged,
		      "a recorded command between the strips must not stitch");
		Check(!TryMergeUpStrips(strip, kPrimTriangleStrip, 20u, 6u, 5u, 2u).merged,
		      "a new frame must not stitch");
		Check(!TryMergeUpStrips(strip, kPrimTriangleList, 20u, 6u, 5u, 1u).merged, "a list draw must not stitch into a strip");
		Check(!TryMergeUpStrips(UpPrev(kPrimTriangleList, 20u, 0u, 80u, 4u), kPrimTriangleStrip, 20u, 6u, 5u, 1u).merged,
		      "a strip must not stitch into a list draw");
		Check(!TryMergeUpStrips(strip, kPrimTriangleStrip, 20u, 0u, 5u, 1u).merged, "an empty strip must not stitch");
		Check(!TryMergeUpStrips(UpPrev(kPrimTriangleStrip, 20u, 0u, 80u, 0u), kPrimTriangleStrip, 20u, 6u, 5u, 1u).merged,
		      "a preceding empty strip must not stitch");
		Check(!TryMergeUpStrips(UpPrev(kPrimTriangleStrip, 20u, 0u, 80u, 4u, 5u, 1u, false), kPrimTriangleStrip, 20u, 6u,
		                        5u, 1u).merged,
		      "an unarmed state never stitches");
		Check(!TryMergeUpStrips(UpPrev(kPrimTriangleStrip, kMergeMaxBridgeStride + 4u, 0u, 400u, 4u), kPrimTriangleStrip,
		                        kMergeMaxBridgeStride + 4u, 6u, 5u, 1u).merged,
		      "a stride too wide for the bridge buffer must not stitch");

		const auto small = UpPrev(kPrimTriangleStrip, 12u, 0u, 12u * 3u, 3u);
		Check(TryMergeUpStrips(small, kPrimTriangleStrip, 12u, 3u, 5u, 1u).merged,
		      "3+3 stays below the flat-sky boundary and stitches");
		const auto nine = UpPrev(kPrimTriangleStrip, 12u, 0u, 12u * 9u, 9u);
		Check(!TryMergeUpStrips(nine, kPrimTriangleStrip, 12u, 9u, 5u, 1u).merged,
		      "9+9 plus the bridge would cross the 16-primitive boundary and must not stitch");

		const auto nearMax = UpPrev(kPrimTriangleStrip, 8u, 0u, 800u, 0xFFFFFFFEu);
		Check(!TryMergeUpStrips(nearMax, kPrimTriangleStrip, 8u, 8u, 5u, 1u).merged,
		      "a primitive-count overflow must not stitch");
	}

	if (g_failures) {
		printf("draw merge: %d failure(s)\n", g_failures);
		return 1;
	}
	printf("Draw merge: adjacency, topology, baseVertex, state, frame and overflow rules preserved\n");
	return 0;
}
