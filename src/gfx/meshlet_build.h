// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <math.h>
#include <stdint.h>

namespace mc::gfx {

// One meshlet. firstIndex/indexCount address the cluster index buffer the builder fills, whose entries
// are vertex indices into the same position array the source mesh uses - the mega VB needs no change.
struct MeshletCluster {
	float    center[3]   = { 0.0f, 0.0f, 0.0f };
	float    radius      = 0.0f;
	float    coneAxis[3] = { 0.0f, 0.0f, 0.0f };
	float    coneCutoff  = -1.0f;   // cos(half-angle) of the cone every triangle normal fits in
	uint32_t firstIndex  = 0u;
	uint32_t indexCount  = 0u;
	bool     coneValid   = false;   // degenerate clusters (no area) carry no cone and are never cone-culled
};

// The cone is built from a fixed 128-entry stack array, so a cluster can never be larger than this:
// sampling fewer triangles than the cluster holds would widen the cone unsoundly and pop geometry.
inline constexpr uint32_t kMeshletMaxTriangles = 128u;

struct MeshletBuildLimits {
	uint32_t trianglesPerCluster = 96u;  // 64..128 as the spec asks; 96 leaves room for both cadences
	uint32_t maxClusters         = 4096u;
};

// Bounds and cone of one index list. Split out so both builders share one implementation.
// Returns false when the cluster has no usable normal, which leaves coneValid false.
inline bool MeshletComputeBounds(const uint32_t *clusterIndices, uint32_t first, uint32_t count,
                                 const float *positions, MeshletCluster &cl)
{
	float lo[3] = { 3.4e38f, 3.4e38f, 3.4e38f };
	float hi[3] = { -3.4e38f, -3.4e38f, -3.4e38f };
	for (uint32_t i = 0; i < count; ++i) {
		const float *p = positions + static_cast<size_t>(clusterIndices[first + i]) * 3u;
		for (int k = 0; k < 3; ++k) {
			if (p[k] < lo[k]) lo[k] = p[k];
			if (p[k] > hi[k]) hi[k] = p[k];
		}
	}
	for (int k = 0; k < 3; ++k) cl.center[k] = (lo[k] + hi[k]) * 0.5f;

	// Exact radius over the referenced vertices: a looser bound only costs culling, a tighter one pops
	// geometry, so this is measured rather than estimated from the box.
	float maxSq = 0.0f;
	for (uint32_t i = 0; i < count; ++i) {
		const float *p = positions + static_cast<size_t>(clusterIndices[first + i]) * 3u;
		const float dx = p[0] - cl.center[0], dy = p[1] - cl.center[1], dz = p[2] - cl.center[2];
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 > maxSq) maxSq = d2;
	}
	cl.radius = sqrtf(maxSq);

	// Area-weighted average normal, then the widest deviation from it. Storing the cos of that half-angle
	// keeps the runtime test to one dot product.
	float axis[3] = { 0.0f, 0.0f, 0.0f };
	float normals[kMeshletMaxTriangles][3]; // one entry per triangle, not per axis
	uint32_t used = 0u;
	for (uint32_t t = 0; t + 2u < count && used < kMeshletMaxTriangles; t += 3u) {
		const float *a = positions + static_cast<size_t>(clusterIndices[first + t + 0u]) * 3u;
		const float *b = positions + static_cast<size_t>(clusterIndices[first + t + 1u]) * 3u;
		const float *d = positions + static_cast<size_t>(clusterIndices[first + t + 2u]) * 3u;
		const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
		const float e2[3] = { d[0] - a[0], d[1] - a[1], d[2] - a[2] };
		float n[3] = { e1[1] * e2[2] - e1[2] * e2[1],
		               e1[2] * e2[0] - e1[0] * e2[2],
		               e1[0] * e2[1] - e1[1] * e2[0] };
		const float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (!(len > 1e-12f)) continue; // zero-area triangle: no normal, no vote
		for (int k = 0; k < 3; ++k) {
			n[k] /= len;
			normals[used][k] = n[k];
			axis[k] += n[k] * len;
		}
		++used;
	}

	const float axisLen = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
	if (used == 0u || !(axisLen > 1e-9f)) return false;
	for (int k = 0; k < 3; ++k) cl.coneAxis[k] = axis[k] / axisLen;

	float cutoff = 1.0f;
	for (uint32_t i = 0; i < used; ++i) {
		const float dot = normals[i][0] * cl.coneAxis[0] + normals[i][1] * cl.coneAxis[1] +
		                  normals[i][2] * cl.coneAxis[2];
		if (dot < cutoff) cutoff = dot;
	}
	cl.coneCutoff = (cutoff < -1.0f) ? -1.0f : cutoff;
	cl.coneValid  = true;
	return true;
}

// Scratch words the spatial builder needs. Nothing in this header allocates: the caller owns the memory.
inline uint32_t MeshletSpatialScratchWords(uint32_t vertexCount, uint32_t triangleCount)
{
	return (vertexCount + 1u) + 3u * triangleCount + triangleCount + triangleCount + 1u;
}

// Splits a mesh into spatially coherent clusters by growing each one across shared vertices.
//
// Consecutive index ranges are not good enough as clusters: a row-major mesh hands out triangles that
// march across the whole model, so a 64-triangle run ends up with a radius of tens of units. Every
// bound derived from it is then either loose (no culling) or wrong (visible holes). Growing across
// shared vertices keeps each cluster a compact patch, which is what makes the cone and Hi-Z tests pay.
//
// outClusterIndices has the same length as the source index count and receives the reordered indices:
// each cluster occupies [firstIndex, firstIndex + indexCount). Returns the cluster count, or 0 when the
// input is refused - the caller then keeps the existing whole-mesh path.
inline uint32_t BuildMeshletClustersSpatial(const uint32_t *indices, uint32_t indexCount,
                                            const float *positions, uint32_t vertexCount,
                                            const MeshletBuildLimits &limits,
                                            MeshletCluster *outClusters, uint32_t *outClusterIndices,
                                            uint32_t *scratch)
{
	if (!indices || !positions || !outClusters || !outClusterIndices || !scratch) return 0u;
	if (indexCount < 3u || indexCount % 3u != 0u || vertexCount == 0u) return 0u;
	if (limits.trianglesPerCluster == 0u || limits.trianglesPerCluster > kMeshletMaxTriangles) return 0u;

	const uint32_t triangles = indexCount / 3u;
	for (uint32_t t = 0; t < indexCount; ++t) {
		if (indices[t] >= vertexCount) return 0u; // a stale index would bound the cluster with garbage
	}

	// CSR of vertex -> incident triangles, built inside the caller's scratch.
	uint32_t *vtxOffset = scratch;                       // vertexCount + 1
	uint32_t *vtxTris   = vtxOffset + vertexCount + 1u;  // 3 * triangles
	uint32_t *visited   = vtxTris + 3u * triangles;      // triangles
	uint32_t *queue     = visited + triangles;           // triangles + 1

	for (uint32_t v = 0; v <= vertexCount; ++v) vtxOffset[v] = 0u;
	for (uint32_t i = 0; i < indexCount; ++i) ++vtxOffset[indices[i] + 1u];
	for (uint32_t v = 0; v < vertexCount; ++v) vtxOffset[v + 1u] += vtxOffset[v];
	for (uint32_t t = 0; t < triangles; ++t) {
		for (uint32_t k = 0; k < 3u; ++k) {
			const uint32_t v = indices[t * 3u + k];
			vtxTris[vtxOffset[v]++] = t;
		}
	}
	// vtxOffset was consumed as a cursor; rebuild the start positions for the traversal.
	for (uint32_t v = vertexCount; v > 0u; --v) vtxOffset[v] = vtxOffset[v - 1u];
	vtxOffset[0] = 0u;

	for (uint32_t t = 0; t < triangles; ++t) visited[t] = 0u;

	uint32_t clusterCount = 0u;
	uint32_t writeCursor  = 0u;
	for (uint32_t seed = 0; seed < triangles; ++seed) {
		if (visited[seed] != 0u) continue;
		if (clusterCount >= limits.maxClusters) return 0u; // refuse rather than truncate the mesh

		const uint32_t clusterFirst = writeCursor;
		uint32_t head = 0u, tail = 0u, taken = 0u;
		queue[tail++] = seed;
		visited[seed] = 1u;
		while (head < tail && taken < limits.trianglesPerCluster) {
			const uint32_t tri = queue[head++];
			for (uint32_t k = 0; k < 3u; ++k)
				outClusterIndices[writeCursor++] = indices[tri * 3u + k];
			++taken;

			for (uint32_t k = 0; k < 3u; ++k) {
				const uint32_t v = indices[tri * 3u + k];
				for (uint32_t s = vtxOffset[v]; s < vtxOffset[v + 1u]; ++s) {
					const uint32_t next = vtxTris[s];
					if (visited[next] != 0u) continue;
					if (taken + (tail - head) >= limits.trianglesPerCluster) break;
					visited[next] = 1u;
					queue[tail++] = next;
				}
			}
		}
		// Whatever the cluster limit cut off was marked but never emitted: release it so the next cluster
		// seeds on it. Dropping these silently would delete triangles from the mesh.
		while (head < tail) visited[queue[head++]] = 0u;

		MeshletCluster &cl = outClusters[clusterCount++];
		cl = MeshletCluster{};
		cl.firstIndex = clusterFirst;
		cl.indexCount = writeCursor - clusterFirst;
		if (cl.indexCount == 0u || cl.indexCount % 3u != 0u) return 0u;
		MeshletComputeBounds(outClusterIndices, cl.firstIndex, cl.indexCount, positions, cl);
	}
	return clusterCount;
}

// True when the whole cluster faces away from the viewer and may be dropped.
//
// Every normal in the cluster is within half-angle alpha = acos(coneCutoff) of coneAxis, and every
// surface point of the cluster is within angular radius phi = asin(radius / distance) of the
// centre-to-viewer direction. A triangle can only face the viewer while those two cones stay less
// than 90 degrees apart, so the cluster is safely dropped once the separation reaches 90 + alpha + phi.
// Measuring from the centre alone is not enough: the vertices of a large cluster sit up to radius
// away from it, and that error is exactly what turns a conservative test into visible holes.
inline bool MeshletConeCulls(const MeshletCluster &cl, const float viewDirFromCluster[3])
{
	if (!cl.coneValid) return false;
	const float len = sqrtf(viewDirFromCluster[0] * viewDirFromCluster[0] +
	                        viewDirFromCluster[1] * viewDirFromCluster[1] +
	                        viewDirFromCluster[2] * viewDirFromCluster[2]);
	// Inside the bounding sphere the surface surrounds the viewer and no cone bound holds.
	if (!(len > cl.radius + 1e-4f)) return false;
	const float inv = 1.0f / len;
	const float cosTheta = (cl.coneAxis[0] * viewDirFromCluster[0] +
	                        cl.coneAxis[1] * viewDirFromCluster[1] +
	                        cl.coneAxis[2] * viewDirFromCluster[2]) * inv;
	const float clamped  = (cl.coneCutoff > 1.0f) ? 1.0f : ((cl.coneCutoff < -1.0f) ? -1.0f : cl.coneCutoff);
	const float cosAlpha = clamped;
	const float sinAlpha = sqrtf((1.0f - clamped) * (1.0f + clamped));
	const float sinPhi   = (cl.radius < len) ? (cl.radius * inv) : 1.0f;
	const float cosPhi   = sqrtf((1.0f - sinPhi) * (1.0f + sinPhi));

	// Once alpha + phi passes 90 degrees the cone can always contain a normal facing the viewer, so no
	// separation angle exists that would make the rejection sound. Comparing cosines alone hides this:
	// cos(90 + alpha + phi) stops being monotonic past 90 + alpha + phi = 180.
	if (cosAlpha * cosPhi - sinAlpha * sinPhi <= 0.0f) return false;

	// cos(90 + alpha + phi) = -(sin(alpha) * cos(phi) + cos(alpha) * sin(phi))
	const float limit = -(sinAlpha * cosPhi + cosAlpha * sinPhi);
	return cosTheta <= limit - 1e-5f;
}

} // namespace mc::gfx
