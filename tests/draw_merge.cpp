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

	if (g_failures) {
		printf("draw merge: %d failure(s)\n", g_failures);
		return 1;
	}
	printf("Draw merge: adjacency, topology, baseVertex, state, frame and overflow rules preserved\n");
	return 0;
}
