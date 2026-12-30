// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <vector>

namespace mc::gfx {

// Merge overlapping clusters (e.g. outline + fill passes emitted >32 clusters apart) AND
// horizontally split words of the same single-line nametag (e.g. "Nick_Name (123)" with a 14-22px space gap
// that would otherwise split across two anchors and fold along X on replay frames, #489).
template <typename ClusterT>
inline void MergeWorld2DClusters(std::vector<ClusterT> &clusters, std::vector<uint32_t> &primCluster,
                                 float maxW, float maxH)
{
	if (clusters.size() <= 1u)
		return;
	const size_t n = clusters.size();
	std::vector<uint32_t> parent(n);
	for (size_t i = 0u; i < n; ++i)
		parent[i] = static_cast<uint32_t>(i);
	auto findRoot = [&](uint32_t x) {
		while (parent[x] != x) {
			parent[x] = parent[parent[x]];
			x = parent[x];
		}
		return x;
	};
	for (size_t i = 0u; i < n; ++i) {
		for (size_t j = i + 1u; j < n; ++j) {
			const uint32_t ri = findRoot(static_cast<uint32_t>(i));
			const uint32_t rj = findRoot(static_cast<uint32_t>(j));
			if (ri == rj) continue;
			ClusterT &a = clusters[ri];
			const ClusterT &b = clusters[rj];
			const float hA = a.maxY - a.minY;
			const float hB = b.maxY - b.minY;
			const bool sameLineWord = (hA > 0.0f && hB > 0.0f && hA <= 36.0f && hB <= 36.0f &&
			                           fabsf(a.minY - b.minY) <= 4.0f && fabsf(a.maxY - b.maxY) <= 4.0f);
			const float xGap = sameLineWord ? (std::min)(24.0f, 1.5f * (std::max)(hA, hB)) : 4.0f;
			const float yGap = sameLineWord ? 4.0f : 3.0f;
			if (a.minX <= b.maxX + xGap && a.maxX >= b.minX - xGap &&
			    a.minY <= b.maxY + yGap && a.maxY >= b.minY - yGap) {
				const float nMinX = (std::min)(a.minX, b.minX), nMaxX = (std::max)(a.maxX, b.maxX);
				const float nMinY = (std::min)(a.minY, b.minY), nMaxY = (std::max)(a.maxY, b.maxY);
				if ((nMaxX - nMinX) <= maxW && (nMaxY - nMinY) <= maxH) {
					a.minX = nMinX; a.maxX = nMaxX; a.minY = nMinY; a.maxY = nMaxY;
					a.primCount += b.primCount;
					parent[rj] = ri;
				}
			}
		}
	}
	for (uint32_t &ci : primCluster) {
		if (ci != UINT32_MAX) ci = findRoot(ci);
	}
	for (size_t i = 0u; i < n; ++i) {
		if (findRoot(static_cast<uint32_t>(i)) != i)
			clusters[i].primCount = 0u;
	}
}

} // namespace mc::gfx
