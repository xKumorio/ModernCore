// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "meshlet_build.h"

#include <algorithm>
#include <math.h>
#include <stdint.h>

namespace mc::gfx {

// One node of the cluster tree. Leaves carry a cluster index and no children; parents merge several
// children, so a node's bounds and cone always contain every child's.
struct MeshletNode {
	float    center[3]   = { 0.0f, 0.0f, 0.0f };
	float    radius      = 0.0f;
	float    coneAxis[3] = { 0.0f, 0.0f, 0.0f };
	float    coneCutoff  = -1.0f;
	bool     coneValid   = false;
	uint32_t firstChild  = 0u;   // index into the child list, parents only
	uint32_t childCount  = 0u;   // 0 marks a leaf
	uint32_t leaf        = 0u;   // cluster index, leaves only
};

struct MeshletTreeLimits {
	uint32_t groupSize = 8u;     // children merged per parent, 2..16
	uint32_t maxDepth  = 8u;     // a cap, not a target: real depth is log8(clusterCount)
};

// Scratch the builder sorts in: one word per node of the widest level.
inline uint32_t MeshletTreeScratchWords(uint32_t clusterCount)
{
	return clusterCount > 1u ? clusterCount + 1u : 2u;
}

// Same cone test as the flat path, on the fields a tree node carries. A node is culled only when its
// own cone and radius prove that everything inside it faces away, and both are conservative unions of
// the children, so a culled subtree cannot contain a visible triangle.
inline bool MeshletNodeConeCulls(const MeshletNode &node, const float viewDirFromNode[3])
{
	if (!node.coneValid) return false;
	const float len = sqrtf(viewDirFromNode[0] * viewDirFromNode[0] +
	                        viewDirFromNode[1] * viewDirFromNode[1] +
	                        viewDirFromNode[2] * viewDirFromNode[2]);
	// Inside the bounding sphere the surface surrounds the viewer and no cone bound holds.
	if (!(len > node.radius + 1e-4f)) return false;
	const float inv = 1.0f / len;
	const float cosTheta = (node.coneAxis[0] * viewDirFromNode[0] +
	                        node.coneAxis[1] * viewDirFromNode[1] +
	                        node.coneAxis[2] * viewDirFromNode[2]) * inv;
	const float clamped  = (node.coneCutoff > 1.0f) ? 1.0f : ((node.coneCutoff < -1.0f) ? -1.0f : node.coneCutoff);
	const float sinAlpha = sqrtf((1.0f - clamped) * (1.0f + clamped));
	const float sinPhi   = (node.radius < len) ? (node.radius * inv) : 1.0f;
	const float cosPhi   = sqrtf((1.0f - sinPhi) * (1.0f + sinPhi));
	// Once alpha + phi passes 90 degrees a facing normal can always exist, so no separation is sound.
	if (clamped * cosPhi - sinAlpha * sinPhi <= 0.0f) return false;
	const float limit = -(sinAlpha * cosPhi + clamped * sinPhi);
	return cosTheta <= limit - 1e-5f;
}

namespace detail {

inline void Normalize3(float v[3])
{
	const float len = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (len > 1e-6f) { const float inv = 1.0f / len; v[0] *= inv; v[1] *= inv; v[2] *= inv; }
}

inline float AngleBetween(const float a[3], const float b[3])
{
	const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	return acosf(dot > 1.0f ? 1.0f : (dot < -1.0f ? -1.0f : dot));
}

// Union of child bounds: the parent sphere is centred on the bounds of the child spheres and grows
// until the farthest child surface is inside. Containment, not tightness, is what the cull test needs.
inline void MergeBounds(MeshletNode &parent, const MeshletNode *nodes, const uint32_t *kids, uint32_t count)
{
	float lo[3] = {  1e30f,  1e30f,  1e30f };
	float hi[3] = { -1e30f, -1e30f, -1e30f };
	for (uint32_t i = 0; i < count; ++i) {
		const MeshletNode &kid = nodes[kids[i]];
		for (uint32_t axis = 0; axis < 3u; ++axis) {
			if (kid.center[axis] - kid.radius < lo[axis]) lo[axis] = kid.center[axis] - kid.radius;
			if (kid.center[axis] + kid.radius > hi[axis]) hi[axis] = kid.center[axis] + kid.radius;
		}
	}
	if (lo[0] > hi[0] || lo[1] > hi[1] || lo[2] > hi[2]) {
		parent.center[0] = parent.center[1] = parent.center[2] = 0.0f;
		parent.radius = 0.0f;
		return;
	}
	for (uint32_t axis = 0; axis < 3u; ++axis) parent.center[axis] = 0.5f * (lo[axis] + hi[axis]);
	float radius = 0.0f;
	for (uint32_t i = 0; i < count; ++i) {
		const MeshletNode &kid = nodes[kids[i]];
		const float dx = kid.center[0] - parent.center[0];
		const float dy = kid.center[1] - parent.center[1];
		const float dz = kid.center[2] - parent.center[2];
		const float reach = sqrtf(dx * dx + dy * dy + dz * dz) + kid.radius;
		if (reach > radius) radius = reach;
	}
	parent.radius = radius;
}

// Union of child cones. A normal inside a child cone is within that child's half-angle of its axis, so
// it stays inside the parent once the parent half-angle covers the child half-angle plus the angle
// between the axes. Saturating at pi keeps the union sound when the children point in every direction.
inline void MergeCones(MeshletNode &parent, const MeshletNode *nodes, const uint32_t *kids, uint32_t count)
{
	float axis[3] = { 0.0f, 0.0f, 0.0f };
	for (uint32_t i = 0; i < count; ++i) {
		const MeshletNode &kid = nodes[kids[i]];
		if (!kid.coneValid) { parent.coneValid = false; parent.coneCutoff = -1.0f; return; }
		axis[0] += kid.coneAxis[0];
		axis[1] += kid.coneAxis[1];
		axis[2] += kid.coneAxis[2];
	}
	Normalize3(axis);
	if (axis[0] == 0.0f && axis[1] == 0.0f && axis[2] == 0.0f) {
		parent.coneValid = false;
		parent.coneCutoff = -1.0f;
		return;
	}
	constexpr float kPi = 3.14159265358979323846f;
	float half = 0.0f;
	for (uint32_t i = 0; i < count; ++i) {
		const MeshletNode &kid = nodes[kids[i]];
		const float childCut = (kid.coneCutoff > 1.0f) ? 1.0f
		                     : ((kid.coneCutoff < -1.0f) ? -1.0f : kid.coneCutoff);
		const float spread = acosf(childCut) + AngleBetween(axis, kid.coneAxis);
		if (spread > half) half = spread;
	}
	if (half > kPi) half = kPi;
	parent.coneAxis[0] = axis[0];
	parent.coneAxis[1] = axis[1];
	parent.coneAxis[2] = axis[2];
	parent.coneCutoff  = cosf(half);
	parent.coneValid   = true;
}

} // namespace detail

// Builds the tree bottom-up: the leaves are the clusters in their original order (node index equals
// cluster index), then one parent level per iteration until a single root remains. Clusters are
// sorted by facing and then by the grid cell of their centre, and chunked, so a parent covers a
// compact patch that points one way instead of an arbitrary slice of the cluster list. The root is the
// last node written.
//
// Nothing allocates: the caller owns the node, child and scratch arrays. Returns the node count, or 0
// when the input is refused or the arrays are too small.
inline uint32_t BuildMeshletTree(const MeshletCluster *clusters, uint32_t clusterCount,
                                 MeshletNode *outNodes, uint32_t maxNodes,
                                 uint32_t *outChildren, uint32_t maxChildren,
                                 uint32_t *scratch, uint32_t scratchWords,
                                 const MeshletTreeLimits &limits = {})
{
	if (!clusters || clusterCount == 0u || !outNodes || !outChildren || !scratch) return 0;
	if (limits.groupSize < 2u || limits.groupSize > 16u || limits.maxDepth == 0u) return 0;
	if (clusterCount > maxNodes || scratchWords < MeshletTreeScratchWords(clusterCount)) return 0;

	uint32_t nodeCount = clusterCount;
	for (uint32_t i = 0; i < clusterCount; ++i) {
		MeshletNode &leaf = outNodes[i];
		leaf.center[0] = clusters[i].center[0];
		leaf.center[1] = clusters[i].center[1];
		leaf.center[2] = clusters[i].center[2];
		leaf.radius      = clusters[i].radius;
		leaf.coneAxis[0] = clusters[i].coneAxis[0];
		leaf.coneAxis[1] = clusters[i].coneAxis[1];
		leaf.coneAxis[2] = clusters[i].coneAxis[2];
		leaf.coneCutoff  = clusters[i].coneCutoff;
		leaf.coneValid   = clusters[i].coneValid;
		leaf.childCount  = 0u;
		leaf.firstChild  = 0u;
		leaf.leaf        = i;
	}

	// Cell size from the widest cluster: a bucket then never spans more than a couple of cluster radii.
	float widest = 0.0f;
	for (uint32_t i = 0; i < clusterCount; ++i)
		if (clusters[i].radius > widest) widest = clusters[i].radius;
	const float cell = (widest > 1e-4f) ? (2.0f * widest) : 1.0f;

	uint32_t levelFirst = 0u;
	uint32_t levelCount = clusterCount;
	uint32_t childUsed  = 0u;
	uint32_t depth      = 0u;

	while (levelCount > 1u && depth < limits.maxDepth) {
		uint32_t *order = scratch;
		for (uint32_t i = 0; i < levelCount; ++i) order[i] = levelFirst + i;
		// Sort by facing before position: a parent made of coplanar neighbours keeps a narrow cone, while
		// a parent that mixes two perpendicular walls can never be culled by one. Within a facing, the
		// grid cell keeps the patch compact.
		const auto axisBucket = [&](uint32_t node) {
			const MeshletNode &n = outNodes[node];
			if (!n.coneValid) return 6u;
			const float ax = fabsf(n.coneAxis[0]), ay = fabsf(n.coneAxis[1]), az = fabsf(n.coneAxis[2]);
			if (ax >= ay && ax >= az) return n.coneAxis[0] < 0.0f ? 1u : 0u;
			if (ay >= az) return n.coneAxis[1] < 0.0f ? 3u : 2u;
			return n.coneAxis[2] < 0.0f ? 5u : 4u;
		};
		const auto cellOf = [&](uint32_t node, int64_t out[3]) {
			const MeshletNode &n = outNodes[node];
			for (uint32_t axis = 0; axis < 3u; ++axis)
				out[axis] = static_cast<int64_t>(floorf(n.center[axis] / cell));
		};
		std::sort(order, order + levelCount, [&](uint32_t a, uint32_t b) {
			const uint32_t ba = axisBucket(a), bb = axisBucket(b);
			if (ba != bb) return ba < bb;
			int64_t ca[3], cb[3];
			cellOf(a, ca);
			cellOf(b, cb);
			for (uint32_t axis = 0; axis < 3u; ++axis)
				if (ca[axis] != cb[axis]) return ca[axis] < cb[axis];
			return a < b;
		});

		// Groups stay inside one facing: 42 clusters split 7/7/7/7/7/7 have to become six parents of
		// seven, not five groups of eight that drag a wall from the opposite side into the merge.
		const uint32_t nextFirst = nodeCount;
		const uint32_t levelChildStart = childUsed;
		const auto emitParent = [&](uint32_t first, uint32_t count) {
			if (nodeCount >= maxNodes || childUsed + count > maxChildren) return false;
			MeshletNode &parent = outNodes[nodeCount];
			parent.firstChild = childUsed;
			parent.childCount = count;
			parent.leaf       = 0u;
			for (uint32_t k = 0; k < count; ++k) outChildren[childUsed + k] = order[first + k];
			childUsed += count;
			++nodeCount;
			return true;
		};
		uint32_t cursor = 0u;
		while (cursor < levelCount) {
			const uint32_t bucket = axisBucket(order[cursor]);
			uint32_t end = cursor;
			while (end < levelCount && axisBucket(order[end]) == bucket) ++end;
			for (uint32_t start = cursor; start < end; start += limits.groupSize) {
				const uint32_t count = (end - start < limits.groupSize) ? (end - start) : limits.groupSize;
				if (!emitParent(start, count)) return 0;
			}
			cursor = end;
		}
		// A level of single-child parents would never shrink, so fall back to plain chunking. Every pass
		// then divides the level by groupSize and the loop terminates.
		if (nodeCount - nextFirst >= levelCount) {
			nodeCount = nextFirst;
			childUsed = levelChildStart;
			for (uint32_t start = 0; start < levelCount; start += limits.groupSize) {
				const uint32_t count = (levelCount - start < limits.groupSize) ? (levelCount - start) : limits.groupSize;
				if (!emitParent(start, count)) return 0;
			}
		}
		const uint32_t nextCount = nodeCount - nextFirst;
		if (nextCount == 0u) return 0;

		for (uint32_t n = nextFirst; n < nodeCount; ++n) {
			MeshletNode &parent = outNodes[n];
			detail::MergeBounds(parent, outNodes, outChildren + parent.firstChild, parent.childCount);
			detail::MergeCones(parent, outNodes, outChildren + parent.firstChild, parent.childCount);
		}
		levelFirst = nextFirst;
		levelCount = nextCount;
		++depth;
	}
	return nodeCount;
}

// Walks the tree and writes the cluster indices that survive the cone test into outClusters.
// A culled node drops its whole subtree; a leaf that survives is emitted once. Returns how many
// clusters were written, or 0 when the output array is too small for the surviving set, which the
// caller reads as "use the flat path this frame".
inline uint32_t MeshletTreeCull(const MeshletNode *nodes, uint32_t nodeCount, const uint32_t *children,
                                const float viewPos[3], uint32_t *outClusters, uint32_t maxClusters,
                                uint32_t *stackNodes, uint32_t stackWords, uint32_t *visitedNodes)
{
	if (visitedNodes) *visitedNodes = 0u;
	if (!nodes || nodeCount == 0u || !outClusters || !viewPos || !stackNodes) return 0;
	if (stackWords < 2u) return 0;

	uint32_t written = 0u;
	uint32_t visited = 0u;
	uint32_t top = 0u;
	stackNodes[top++] = nodeCount - 1u;   // the root is written last by the builder
	while (top > 0u) {
		const MeshletNode &node = nodes[stackNodes[--top]];
		++visited;
		const float dir[3] = { viewPos[0] - node.center[0],
		                       viewPos[1] - node.center[1],
		                       viewPos[2] - node.center[2] };
		if (MeshletNodeConeCulls(node, dir)) continue;
		if (node.childCount == 0u) {
			if (written >= maxClusters) { if (visitedNodes) *visitedNodes = visited; return 0u; }
			outClusters[written++] = node.leaf;
			continue;
		}
		if (top + node.childCount > stackWords) { if (visitedNodes) *visitedNodes = visited; return 0u; }
		for (uint32_t k = 0; k < node.childCount; ++k) stackNodes[top++] = children[node.firstChild + k];
	}
	if (visitedNodes) *visitedNodes = visited;
	return written;
}

} // namespace mc::gfx
