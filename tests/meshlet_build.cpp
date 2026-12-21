// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for meshlet clustering: coverage, compactness, bounds, cones, and the property that
// matters most - a cluster with any triangle facing the viewer is never cone-culled.
#include "gfx/meshlet_build.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace mc::gfx;

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

struct Rng {
	uint64_t s = 0x9E3779B97F4A7C15ull;
	float Next()
	{
		s ^= s << 13u;
		s ^= s >> 7u;
		s ^= s << 17u;
		return static_cast<float>((s >> 11u) & 0xFFFFFFu) / 8388608.0f - 1.0f; // [-1, 1)
	}
};

static float Length(const float v[3])
{
	return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

// A flat grid of quads split into triangles, wound so the normals point at +z.
static void BuildGrid(std::vector<float> &positions, std::vector<uint32_t> &indices, uint32_t quadsX, uint32_t quadsY)
{
	positions.clear();
	indices.clear();
	for (uint32_t y = 0; y <= quadsY; ++y) {
		for (uint32_t x = 0; x <= quadsX; ++x) {
			positions.push_back(static_cast<float>(x) * 2.0f);
			positions.push_back(static_cast<float>(y) * 2.0f);
			positions.push_back(0.0f);
		}
	}
	const uint32_t stride = quadsX + 1u;
	for (uint32_t y = 0; y < quadsY; ++y) {
		for (uint32_t x = 0; x < quadsX; ++x) {
			const uint32_t v0 = y * stride + x;
			indices.push_back(v0);
			indices.push_back(v0 + 1u);
			indices.push_back(v0 + stride);
			indices.push_back(v0 + 1u);
			indices.push_back(v0 + stride + 1u);
			indices.push_back(v0 + stride);
		}
	}
}

struct Built {
	std::vector<MeshletCluster> clusters;
	std::vector<uint32_t>       clusterIndices;
	std::vector<uint32_t>       scratch;
	uint32_t                    count = 0u;
};

static void Run(const std::vector<uint32_t> &indices, const std::vector<float> &positions,
                uint32_t vertexCount, const MeshletBuildLimits &limits, Built &out)
{
	const uint32_t triangles = static_cast<uint32_t>(indices.size() / 3u);
	out.clusters.assign(limits.maxClusters, MeshletCluster{});
	out.clusterIndices.assign(indices.size(), 0u);
	out.scratch.assign(MeshletSpatialScratchWords(vertexCount, triangles), 0u);
	out.count = BuildMeshletClustersSpatial(indices.data(), static_cast<uint32_t>(indices.size()),
	                                        positions.data(), vertexCount, limits,
	                                        out.clusters.data(), out.clusterIndices.data(), out.scratch.data());
}

int main()
{
	std::vector<float> positions;
	std::vector<uint32_t> indices;
	BuildGrid(positions, indices, 32, 32); // 2048 triangles over a 64x64 unit patch
	const uint32_t vertexCount = static_cast<uint32_t>(positions.size() / 3u);
	const uint32_t sourceCount = static_cast<uint32_t>(indices.size());

	MeshletBuildLimits limits; // 96 triangles per cluster
	Built built;
	Run(indices, positions, vertexCount, limits, built);
	Check(built.count > 0u, "the grid clusters at all");
	Check(built.count <= limits.maxClusters, "and never exceeds the cluster budget");

	// Every source triangle must land in exactly one cluster: dropping one is a hole in the world.
	{
		std::vector<uint32_t> sortedSource = indices;
		std::vector<uint32_t> sortedCluster(built.clusterIndices.begin(),
		                                    built.clusterIndices.begin() + sourceCount);
		std::sort(sortedSource.begin(), sortedSource.end());
		std::sort(sortedCluster.begin(), sortedCluster.end());
		Check(sortedSource == sortedCluster, "the clusters are a permutation of the source index list");

		uint32_t covered = 0u;
		for (uint32_t c = 0; c < built.count; ++c) {
			Check(built.clusters[c].firstIndex == covered, "clusters tile the cluster index buffer without a gap");
			Check(built.clusters[c].indexCount % 3u == 0u, "every cluster holds whole triangles");
			Check(built.clusters[c].indexCount <= limits.trianglesPerCluster * 3u, "no cluster exceeds the triangle budget");
			covered += built.clusters[c].indexCount;
		}
		Check(covered == sourceCount, "the clusters cover every index of the mesh");
	}

	// Compactness is the whole point of growing across shared vertices instead of taking a slice of
	// the index list: sequential 96-triangle runs of this grid measure 48+ units across, which makes
	// every bound useless. A spatial cluster has to stay local.
	{
		float worstRadius = 0.0f, meanRadius = 0.0f;
		for (uint32_t c = 0; c < built.count; ++c) {
			const float r = built.clusters[c].radius;
			if (r > worstRadius) worstRadius = r;
			meanRadius += r;
		}
		meanRadius /= static_cast<float>(built.count);
		// 96 triangles on this 2-unit grid is a 14x14 patch, so a radius under 20 is what a compact
		// cluster looks like. Sequential slices of the same list measure 48 to 316 here.
		Check(worstRadius < 20.0f, "no cluster spans more than a small patch");
		Check(meanRadius < 16.0f, "and the average cluster is tighter still");
	}

	// Bounds must contain every referenced vertex, never just most of them.
	{
		bool allInside = true;
		for (uint32_t c = 0; c < built.count; ++c) {
			const MeshletCluster &cl = built.clusters[c];
			for (uint32_t i = 0; i < cl.indexCount; ++i) {
				const float *p = positions.data() + static_cast<size_t>(built.clusterIndices[cl.firstIndex + i]) * 3u;
				const float d[3] = { p[0] - cl.center[0], p[1] - cl.center[1], p[2] - cl.center[2] };
				if (!(Length(d) <= cl.radius + 1e-4f)) allInside = false;
			}
		}
		Check(allInside, "the bounding sphere contains every vertex of its cluster");
	}

	// The cluster's cone must contain every one of its triangle normals; otherwise the runtime test is
	// rejecting on a bound that does not hold.
	{
		bool allInside = true;
		float worstDot = 1.0f;
		for (uint32_t c = 0; c < built.count; ++c) {
			const MeshletCluster &cl = built.clusters[c];
			if (!cl.coneValid) continue;
			for (uint32_t t = 0; t + 2u < cl.indexCount; t += 3u) {
				const float *a = positions.data() + static_cast<size_t>(built.clusterIndices[cl.firstIndex + t + 0u]) * 3u;
				const float *b = positions.data() + static_cast<size_t>(built.clusterIndices[cl.firstIndex + t + 1u]) * 3u;
				const float *d = positions.data() + static_cast<size_t>(built.clusterIndices[cl.firstIndex + t + 2u]) * 3u;
				const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
				const float e2[3] = { d[0] - a[0], d[1] - a[1], d[2] - a[2] };
				const float n[3] = { e1[1] * e2[2] - e1[2] * e2[1],
				                     e1[2] * e2[0] - e1[0] * e2[2],
				                     e1[0] * e2[1] - e1[1] * e2[0] };
				const float len = Length(n);
				if (len <= 1e-12f) continue;
				const float dot = (n[0] * cl.coneAxis[0] + n[1] * cl.coneAxis[1] + n[2] * cl.coneAxis[2]) / len;
				if (dot < worstDot) worstDot = dot;
				if (dot < cl.coneCutoff - 1e-4f) allInside = false;
			}
		}
		Check(allInside, "every triangle normal lies inside the stored cone");
		Check(worstDot > 0.9f, "and this flat grid gives near-coplanar cones, as it should");
	}

	// Usefulness, not just safety. Behind the grid every cluster is dropped; in front, none is.
	// A test that only proves the cull never fires would pass on a stub.
	{
		uint32_t culledFromBehind = 0u, culledFromFront = 0u;
		for (uint32_t c = 0; c < built.count; ++c) {
			const float behind[3] = { built.clusters[c].center[0], built.clusters[c].center[1], -50.0f };
			const float ahead[3]  = { built.clusters[c].center[0], built.clusters[c].center[1], 50.0f };
			if (MeshletConeCulls(built.clusters[c], behind)) ++culledFromBehind;
			if (MeshletConeCulls(built.clusters[c], ahead)) ++culledFromFront;
		}
		Check(culledFromBehind == built.count, "every cluster of the grid is dropped when the viewer is behind it");
		Check(culledFromFront == 0u, "and none is dropped when the viewer is in front of it");
	}

	// Determinism: the same mesh must always produce the same clusters, or the GPU buffers churn.
	{
		Built again;
		Run(indices, positions, vertexCount, limits, again);
		Check(again.count == built.count, "the same mesh produces the same cluster count");
		bool same = true;
		for (uint32_t c = 0; c < built.count && same; ++c) {
			same = again.clusters[c].firstIndex == built.clusters[c].firstIndex &&
			       again.clusters[c].indexCount == built.clusters[c].indexCount &&
			       again.clusters[c].radius == built.clusters[c].radius;
		}
		Check(same, "and the same cluster layout");
	}

	// The property test: random meshes, random cameras. Never cull a cluster that still has a
	// front-facing triangle. That is the "no visual artifacts" guarantee at the maths level.
	{
		Rng rng;
		uint32_t culled = 0u, kept = 0u;
		for (int mesh = 0; mesh < 200; ++mesh) {
			const uint32_t tris = 1u + static_cast<uint32_t>(std::fabs(rng.Next()) * 220.0f);
			const uint32_t verts = tris * 3u;
			std::vector<float> rndPos;
			std::vector<uint32_t> rndIdx;
			rndPos.reserve(verts * 3u);
			for (uint32_t v = 0; v < verts; ++v) {
				rndPos.push_back(rng.Next() * 5.0f);
				rndPos.push_back(rng.Next() * 5.0f);
				rndPos.push_back(rng.Next() * 5.0f);
			}
			for (uint32_t i = 0; i < verts; ++i) rndIdx.push_back(i);

			Built b;
			Run(rndIdx, rndPos, verts, limits, b);
			if (b.count == 0u) continue;

			for (int cam = 0; cam < 16; ++cam) {
				const float view[3] = { rng.Next() * 20.0f, rng.Next() * 20.0f, rng.Next() * 20.0f };
				for (uint32_t c = 0; c < b.count; ++c) {
					const MeshletCluster &cl = b.clusters[c];
					bool anyFrontFacing = false;
					for (uint32_t t = 0; t + 2u < cl.indexCount; t += 3u) {
						const float *a = rndPos.data() + static_cast<size_t>(b.clusterIndices[cl.firstIndex + t + 0u]) * 3u;
						const float *bb = rndPos.data() + static_cast<size_t>(b.clusterIndices[cl.firstIndex + t + 1u]) * 3u;
						const float *d = rndPos.data() + static_cast<size_t>(b.clusterIndices[cl.firstIndex + t + 2u]) * 3u;
						const float e1[3] = { bb[0] - a[0], bb[1] - a[1], bb[2] - a[2] };
						const float e2[3] = { d[0] - a[0], d[1] - a[1], d[2] - a[2] };
						const float nx = e1[1] * e2[2] - e1[2] * e2[1];
						const float ny = e1[2] * e2[0] - e1[0] * e2[2];
						const float nz = e1[0] * e2[1] - e1[1] * e2[0];
						const float toView[3] = { view[0] - a[0], view[1] - a[1], view[2] - a[2] };
						if (nx * toView[0] + ny * toView[1] + nz * toView[2] > 0.0f) { anyFrontFacing = true; break; }
					}
					const float dir[3] = { view[0] - cl.center[0], view[1] - cl.center[1], view[2] - cl.center[2] };
					if (MeshletConeCulls(cl, dir)) {
						++culled;
						if (anyFrontFacing) Check(false, "a cluster with a front-facing triangle was culled");
					} else {
						++kept;
					}
				}
			}
		}
		Check(culled > 0u, "the cone test actually rejects something on random meshes");
		Check(kept > culled, "and keeps the majority of randomly oriented clusters");
	}

	// Refusals keep the caller on the old whole-mesh path instead of building half a cluster set.
	{
		Built scratchHolder;
		Run(indices, positions, vertexCount, limits, scratchHolder);
		MeshletCluster out[4];
		Check(BuildMeshletClustersSpatial(indices.data(), sourceCount, positions.data(), vertexCount, limits,
		                                  out, scratchHolder.clusterIndices.data(), nullptr) == 0u,
		      "no scratch is refused");
		Check(BuildMeshletClustersSpatial(indices.data(), 7u, positions.data(), vertexCount, limits,
		                                  out, scratchHolder.clusterIndices.data(), scratchHolder.scratch.data()) == 0u,
		      "an index count that is not a multiple of 3 is refused");
		std::vector<uint32_t> stale = { 0u, 1u, vertexCount }; // one past the end
		Check(BuildMeshletClustersSpatial(stale.data(), 3u, positions.data(), vertexCount, limits,
		                                  out, scratchHolder.clusterIndices.data(), scratchHolder.scratch.data()) == 0u,
		      "an out-of-range index is refused rather than bounding the cluster with garbage");
		MeshletBuildLimits tooBig; tooBig.trianglesPerCluster = kMeshletMaxTriangles + 1u;
		Check(BuildMeshletClustersSpatial(indices.data(), sourceCount, positions.data(), vertexCount, tooBig,
		                                  out, scratchHolder.clusterIndices.data(), scratchHolder.scratch.data()) == 0u,
		      "a cluster larger than the cone buffer is refused");
		MeshletBuildLimits few; few.maxClusters = 3u;
		Check(BuildMeshletClustersSpatial(indices.data(), sourceCount, positions.data(), vertexCount, few,
		                                  out, scratchHolder.clusterIndices.data(), scratchHolder.scratch.data()) == 0u,
		      "too few output slots is refused, not silently truncated");
	}

	// A cluster with no area has no normals, so it must never be cone-culled.
	{
		std::vector<float> flat = { 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 2.f, 0.f, 0.f };
		std::vector<uint32_t> deg = { 0u, 1u, 2u };
		MeshletCluster cl{};
		std::vector<uint32_t> clusterIdx(3u, 0u);
		std::vector<uint32_t> scratch(MeshletSpatialScratchWords(3u, 1u), 0u);
		MeshletBuildLimits single;
		Check(BuildMeshletClustersSpatial(deg.data(), 3u, flat.data(), 3u, single, &cl,
		                                  clusterIdx.data(), scratch.data()) == 1u, "a degenerate triangle still forms a cluster");
		Check(!cl.coneValid, "with no cone");
		const float behind[3] = { 0.0f, -10.0f, 0.0f };
		Check(!MeshletConeCulls(cl, behind), "and is never culled by the cone test");
	}

	if (g_fails) {
		std::printf("Meshlet build: %d FAIL(s)\n", g_fails);
		return 1;
	}
	std::printf("Meshlet build policy: PASS\n");
	return 0;
}
