// Regression test for GeometryCache / PedSkinBatcher expanded index bounds validation (#485802):
// corrupt RpMeshHeader / RpMesh::numIndices (e.g. 2.64 GB IB -> 1.38B indices) must be rejected
// cleanly before allocating scratch buffers so LeafCapture never throws bad_alloc SEH -> L2 demote.
#include "../src/retained/geometry_cache.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace {

int g_failures = 0;

void Check(bool cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		++g_failures;
	}
}

struct FakeMeshBlock {
	mc::rw::RpMeshHeader hdr{};
	mc::rw::RpMesh       meshes[4]{};
};

void TestRejectsCorruptGiantIndexCount()
{
	uint16_t dummyIdx[6] = { 0, 1, 2, 2, 1, 3 };
	FakeMeshBlock blk{};
	blk.hdr.flags = mc::rw::kRpMeshHeaderTristrip;
	blk.hdr.numMeshes = 1u;
	blk.hdr.totalIndicesInMesh = 0x529FEBE4u; // #485802: 2,772,452,200 bytes / 2
	blk.meshes[0].numIndices = 0x529FEBE4u;
	blk.meshes[0].indices = dummyIdx;

	uint32_t out = 123u;
	Check(!mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 0u,
	      "rejects #485802 1.38B-index corrupt tristrip without 32-bit overflow");

	// Even a 32-bit wrap case where (n - 2) * 3 wraps around 2^32 in 32-bit math must be rejected.
	blk.meshes[0].numIndices = 0x55555558u;
	Check(!mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 0u,
	      "rejects 32-bit multiply wrap on tristrip");

	// Multi-submesh cumulative overflow above Mega-IB cap.
	blk.hdr.flags = 0u; // trilist
	blk.hdr.numMeshes = 2u;
	blk.meshes[0].numIndices = 4000000u;
	blk.meshes[0].indices = dummyIdx;
	blk.meshes[1].numIndices = 3000000u;
	blk.meshes[1].indices = dummyIdx;
	Check(!mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 0u,
	      "rejects cumulative submesh indices exceeding maxAllowedIndices");

	// Null indices pointer with numIndices >= 3.
	blk.hdr.numMeshes = 1u;
	blk.meshes[0].numIndices = 6u;
	blk.meshes[0].indices = nullptr;
	Check(!mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 0u,
	      "rejects submesh with null indices pointer");

	// Linelist flag rejected.
	blk.hdr.flags = mc::rw::kRpMeshHeaderLinelist;
	blk.meshes[0].indices = dummyIdx;
	Check(!mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 0u,
	      "rejects linelist mesh header");
}

void TestValidMeshesComputeExactUpperBound()
{
	uint16_t dummyIdx[12] = {};
	FakeMeshBlock blk{};

	// Valid triangle list with mismatched (smaller) totalIndicesInMesh: sizes to real submesh sum.
	blk.hdr.flags = 0u;
	blk.hdr.numMeshes = 2u;
	blk.hdr.totalIndicesInMesh = 3u;
	blk.meshes[0].numIndices = 6u;
	blk.meshes[0].indices = dummyIdx;
	blk.meshes[1].numIndices = 9u;
	blk.meshes[1].indices = dummyIdx;
	uint32_t out = 0u;
	Check(mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 15u,
	      "trilist computes exact sum of submesh indices (15)");

	// Valid triangle strip: (5 - 2) * 3 = 9.
	blk.hdr.flags = mc::rw::kRpMeshHeaderTristrip;
	blk.hdr.numMeshes = 1u;
	blk.meshes[0].numIndices = 5u;
	Check(mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 9u,
	      "tristrip computes (n-2)*3 upper bound (9)");

	// Valid triangle fan: (6 - 2) * 3 = 12.
	blk.hdr.flags = mc::rw::kRpMeshHeaderTrifan;
	blk.meshes[0].numIndices = 6u;
	Check(mc::retained::ComputeBoundedExpandedIndices(blk.hdr, 6000000u, out) && out == 12u,
	      "trifan computes (n-2)*3 upper bound (12)");
}

} // namespace

int main()
{
	TestRejectsCorruptGiantIndexCount();
	TestValidMeshesComputeExactUpperBound();
	if (g_failures != 0) {
		fprintf(stderr, "geometry_index_bounds: %d failure(s)\n", g_failures);
		return 1;
	}
	printf("geometry_index_bounds: ALL OK\n");
	return 0;
}
