// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for the cluster tree: containment of bounds and cones, one leaf per cluster, and the
// property that matters most - the tree never culls a cluster the flat cone test would have kept.
#include "gfx/meshlet_tree.h"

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
	uint64_t s = 0x243F6A8885A308D3ull;
	float Next()
	{
		s ^= s << 13u;
		s ^= s >> 7u;
		s ^= s << 17u;
		return static_cast<float>((s >> 11u) & 0xFFFFFFu) / 8388608.0f - 1.0f; // [-1, 1)
	}
};

// An open surface: one sheet of quads, wound so the normals point at +z. Half of it can never be
// culled by a cone test, which is the case the tree cannot improve on.
static void BuildSheet(std::vector<float> &positions, std::vector<uint32_t> &indices, uint32_t quads)
{
	positions.clear();
	indices.clear();
	for (uint32_t y = 0; y <= quads; ++y) {
		for (uint32_t x = 0; x <= quads; ++x) {
			positions.push_back(static_cast<float>(x) * 2.0f);
			positions.push_back(static_cast<float>(y) * 2.0f);
			positions.push_back(0.0f);
		}
	}
	const uint32_t stride = quads + 1u;
	for (uint32_t y = 0; y < quads; ++y) {
		for (uint32_t x = 0; x < quads; ++x) {
			const uint32_t v0 = y * stride + x;
			indices.push_back(v0); indices.push_back(v0 + 1u); indices.push_back(v0 + stride);
			indices.push_back(v0 + 1u); indices.push_back(v0 + stride + 1u); indices.push_back(v0 + stride);
		}
	}
}

// A closed mesh: a subdivided cube with outward winding, so whole sides face away and a tree can drop
// subtrees instead of testing each cluster.
static void BuildCube(std::vector<float> &positions, std::vector<uint32_t> &indices, uint32_t quads)
{
	positions.clear();
	indices.clear();
	const float half = 20.0f;
	for (uint32_t face = 0; face < 6u; ++face) {
		const uint32_t base = static_cast<uint32_t>(positions.size() / 3u);
		for (uint32_t y = 0; y <= quads; ++y) {
			for (uint32_t x = 0; x <= quads; ++x) {
				const float u = (static_cast<float>(x) / static_cast<float>(quads)) * 2.0f - 1.0f;
				const float v = (static_cast<float>(y) / static_cast<float>(quads)) * 2.0f - 1.0f;
				float p[3];
				switch (face) {
				case 0: p[0] = half; p[1] = u * half; p[2] = v * half; break;   // +x
				case 1: p[0] = -half; p[1] = v * half; p[2] = u * half; break;  // -x
				case 2: p[0] = v * half; p[1] = half; p[2] = u * half; break;   // +y
				case 3: p[0] = u * half; p[1] = -half; p[2] = v * half; break;  // -y
				case 4: p[0] = u * half; p[1] = v * half; p[2] = half; break;   // +z
				default: p[0] = v * half; p[1] = u * half; p[2] = -half; break; // -z
				}
				positions.push_back(p[0]);
				positions.push_back(p[1]);
				positions.push_back(p[2]);
			}
		}
		const uint32_t stride = quads + 1u;
		for (uint32_t y = 0; y < quads; ++y) {
			for (uint32_t x = 0; x < quads; ++x) {
				const uint32_t v0 = base + y * stride + x;
				indices.push_back(v0); indices.push_back(v0 + 1u); indices.push_back(v0 + stride);
				indices.push_back(v0 + 1u); indices.push_back(v0 + stride + 1u); indices.push_back(v0 + stride);
			}
		}
	}
}

// Strictly inside, so a sample never sits on the boundary where the parent comparison is rounding noise.
static bool InsideCone(const float dir[3], const MeshletNode &node)
{
	if (!node.coneValid) return true;
	const float dot = dir[0] * node.coneAxis[0] + dir[1] * node.coneAxis[1] + dir[2] * node.coneAxis[2];
	return dot >= node.coneCutoff - 1e-7f;
}

// Angle comparison with a tolerance in radians: comparing cosines near +-1 hides a real gap.
static bool CoversInAngle(const float dir[3], const MeshletNode &node, float tolerance)
{
	if (!node.coneValid) return true;
	float dot = dir[0] * node.coneAxis[0] + dir[1] * node.coneAxis[1] + dir[2] * node.coneAxis[2];
	dot = dot > 1.0f ? 1.0f : (dot < -1.0f ? -1.0f : dot);
	const float cutoff = node.coneCutoff > 1.0f ? 1.0f : (node.coneCutoff < -1.0f ? -1.0f : node.coneCutoff);
	return std::acos(dot) <= std::acos(cutoff) + tolerance;
}

static void RandomNormalInCone(Rng &rng, const MeshletNode &node, float out[3])
{
	// A cone of almost no width is a single direction: rejection sampling would never hit it.
	if (node.coneCutoff > 0.9999f) {
		out[0] = node.coneAxis[0]; out[1] = node.coneAxis[1]; out[2] = node.coneAxis[2];
		return;
	}
	for (;;) {
		float d[3] = { rng.Next(), rng.Next(), rng.Next() };
		const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
		if (len < 1e-3f) continue;
		d[0] /= len; d[1] /= len; d[2] /= len;
		if (InsideCone(d, node)) { out[0] = d[0]; out[1] = d[1]; out[2] = d[2]; return; }
	}
}

static void RunSuite(const char *label, const std::vector<float> &positions, const std::vector<uint32_t> &indices,
                     bool closedMesh)
{
	std::printf("[meshlet_tree] %s: %u vertices, %u triangles\n", label,
	            static_cast<uint32_t>(positions.size() / 3u), static_cast<uint32_t>(indices.size() / 3u));
	const uint32_t vertexCount = static_cast<uint32_t>(positions.size() / 3u);
	const uint32_t indexCount  = static_cast<uint32_t>(indices.size());

	MeshletBuildLimits buildLimits;
	std::vector<MeshletCluster> clusters(buildLimits.maxClusters);
	std::vector<uint32_t> clusterIndices(indexCount, 0u);
	std::vector<uint32_t> buildScratch(MeshletSpatialScratchWords(vertexCount, indexCount / 3u), 0u);
	const uint32_t clusterCount = BuildMeshletClustersSpatial(indices.data(), indexCount, positions.data(),
	                                                         vertexCount, buildLimits, clusters.data(),
	                                                         clusterIndices.data(), buildScratch.data());
	Check(clusterCount > 8u, "the test mesh produces a usable number of clusters");
	if (clusterCount <= 8u) return;

	MeshletTreeLimits treeLimits;
	const uint32_t maxNodes = clusterCount + clusterCount / 2u + 16u;
	std::vector<MeshletNode> nodes(maxNodes);
	std::vector<uint32_t> children(clusterCount + maxNodes, 0u);
	std::vector<uint32_t> scratch(MeshletTreeScratchWords(clusterCount), 0u);
	const uint32_t nodeCount = BuildMeshletTree(clusters.data(), clusterCount, nodes.data(), maxNodes,
	                                            children.data(), static_cast<uint32_t>(children.size()),
	                                            scratch.data(), static_cast<uint32_t>(scratch.size()), treeLimits);
	Check(nodeCount > clusterCount, "the tree adds at least one parent level");
	if (nodeCount <= clusterCount) return;
	Check(nodes[nodeCount - 1u].childCount >= 2u, "the last node is a root with children");

	bool leavesOk = true;
	for (uint32_t i = 0; i < clusterCount; ++i) {
		if (nodes[i].childCount != 0u || nodes[i].leaf != i) leavesOk = false;
		if (nodes[i].center[0] != clusters[i].center[0] || nodes[i].radius != clusters[i].radius) leavesOk = false;
	}
	Check(leavesOk, "every cluster has exactly one leaf that keeps its bounds");

	bool boundsOk = true, conesOk = true;
	bool coneReported = false;
	Rng rng;
	for (uint32_t n = clusterCount; n < nodeCount; ++n) {
		const MeshletNode &parent = nodes[n];
		for (uint32_t k = 0; k < parent.childCount; ++k) {
			const MeshletNode &kid = nodes[children[parent.firstChild + k]];
			const float dx = kid.center[0] - parent.center[0];
			const float dy = kid.center[1] - parent.center[1];
			const float dz = kid.center[2] - parent.center[2];
			const float reach = std::sqrt(dx * dx + dy * dy + dz * dz) + kid.radius;
			if (reach > parent.radius + 1e-3f * (1.0f + parent.radius)) boundsOk = false;
			if (kid.coneValid && parent.coneValid) {
				for (int sample = 0; sample < 64; ++sample) {
					float normal[3];
					RandomNormalInCone(rng, kid, normal);
					if (!CoversInAngle(normal, parent, 2e-3f)) {
						conesOk = false;
						if (!coneReported) {
							coneReported = true;
							const float dot = normal[0] * parent.coneAxis[0] + normal[1] * parent.coneAxis[1] +
							                  normal[2] * parent.coneAxis[2];
							std::printf("  parent %u child %u: dot %.8f cutoff %.8f childCutoff %.8f\n",
							            n, children[parent.firstChild + k], dot, parent.coneCutoff, kid.coneCutoff);
						}
					}
				}
			}
		}
	}
	Check(boundsOk, "a parent sphere contains every child sphere");
	Check(conesOk, "a parent cone contains every child cone");

	std::vector<uint32_t> visible(clusterCount, 0u);
	std::vector<uint32_t> stack(nodeCount + 8u, 0u);
	uint32_t visited = 0u;
	const float centre[3] = { 0.0f, 0.0f, 0.0f };
	// Only meaningful for an open surface: inside a closed mesh every face legitimately faces away.
	if (!closedMesh) {
		const uint32_t seenFromCentre = MeshletTreeCull(nodes.data(), nodeCount, children.data(), centre,
		                                                visible.data(), clusterCount, stack.data(),
		                                                static_cast<uint32_t>(stack.size()), &visited);
		Check(seenFromCentre == clusterCount, "a viewer inside the sheet keeps every cluster");
	}

	bool uniqueOk = true, soundOk = true;
	uint32_t flatKeptTotal = 0u, treeKeptTotal = 0u, visitedTotal = 0u;
	std::vector<bool> kept(clusterCount, false);
	for (int view = 0; view < 256; ++view) {
		const float eye[3] = { rng.Next() * 200.0f, rng.Next() * 200.0f, rng.Next() * 200.0f };
		const uint32_t count = MeshletTreeCull(nodes.data(), nodeCount, children.data(), eye, visible.data(),
		                                       clusterCount, stack.data(), static_cast<uint32_t>(stack.size()),
		                                       &visited);
		visitedTotal += visited;
		treeKeptTotal += count;
		std::vector<uint32_t> sorted(visible.begin(), visible.begin() + count);
		std::sort(sorted.begin(), sorted.end());
		if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) uniqueOk = false;
		std::fill(kept.begin(), kept.end(), false);
		for (uint32_t i = 0; i < count; ++i) kept[visible[i]] = true;
		for (uint32_t c = 0; c < clusterCount; ++c) {
			const float dir[3] = { eye[0] - clusters[c].center[0],
			                       eye[1] - clusters[c].center[1],
			                       eye[2] - clusters[c].center[2] };
			if (MeshletConeCulls(clusters[c], dir)) continue;
			++flatKeptTotal;
			if (!kept[c]) soundOk = false;
		}
	}
	Check(uniqueOk, "no cluster is emitted twice");
	Check(soundOk, "the tree keeps every cluster the flat cone test keeps");
	Check(visitedTotal < static_cast<uint32_t>(256) * nodeCount, "culling cuts the walk short");

	std::printf("[meshlet_tree] %s: %u clusters, %u nodes, per view: tree walks %u nodes, keeps %u; "
	            "flat keeps %u\n", label, clusterCount, nodeCount, visitedTotal / 256u,
	            treeKeptTotal / 256u, flatKeptTotal / 256u);
}

int main()
{
	std::vector<float> positions;
	std::vector<uint32_t> indices;
	BuildSheet(positions, indices, 32);
	RunSuite("sheet", positions, indices, false);
	BuildCube(positions, indices, 16);
	RunSuite("cube", positions, indices, true);

	// Refusals stay refusals.
	std::vector<MeshletCluster> clusters(4);
	std::vector<MeshletNode> nodes(16);
	std::vector<uint32_t> children(64, 0u);
	std::vector<uint32_t> scratch(MeshletTreeScratchWords(4), 0u);
	MeshletTreeLimits tiny;
	tiny.groupSize = 1u;
	Check(BuildMeshletTree(clusters.data(), 4u, nodes.data(), 16u, children.data(), 64u, scratch.data(),
	                       static_cast<uint32_t>(scratch.size()), tiny) == 0u, "a group of one is refused");
	Check(BuildMeshletTree(nullptr, 4u, nodes.data(), 16u, children.data(), 64u, scratch.data(),
	                       static_cast<uint32_t>(scratch.size()), MeshletTreeLimits{}) == 0u,
	      "a missing cluster list is refused");
	Check(BuildMeshletTree(clusters.data(), 4u, nodes.data(), 3u, children.data(), 64u, scratch.data(),
	                       static_cast<uint32_t>(scratch.size()), MeshletTreeLimits{}) == 0u,
	      "too few node slots is refused");
	std::vector<uint32_t> one(1, 0u);
	uint32_t visited = 0u;
	const float eye[3] = { 0.0f, 0.0f, 100.0f };
	Check(MeshletTreeCull(nodes.data(), 4u, children.data(), eye, one.data(), 1u, one.data(), 1u, &visited) == 0u,
	      "a short stack and output are refused instead of truncated");

	if (g_fails) {
		std::printf("[meshlet_tree] %d failure(s)\n", g_fails);
		return 1;
	}
	std::puts("[meshlet_tree] OK");
	return 0;
}
