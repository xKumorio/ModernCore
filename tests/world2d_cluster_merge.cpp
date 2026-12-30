// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/gfx/world2d_cluster_merge.h"

#include <assert.h>
#include <stdio.h>

using namespace mc::gfx;

struct TestCluster {
	float    minX, minY, maxX, maxY;
	uint32_t primCount;
	uint16_t anchorId;
	uint16_t pad;
};

int main()
{
	// 1. Same-line nametag split across a 16px space gap (exact #489 / #576360 L5713..L5714 geometry):
	// "First_Last" (136..245, 404..419) + "(12)" (261..283, 404..420) must merge into ONE cluster.
	{
		std::vector<TestCluster> cls = {
			{ 136.0f, 404.0f, 245.0f, 419.0f, 120u, 0u, 0u },
			{ 261.0f, 404.0f, 283.0f, 420.0f,  30u, 0u, 0u },
		};
		std::vector<uint32_t> pc = { 0u, 1u };
		MergeWorld2DClusters(cls, pc, 480.0f, 260.0f);
		assert(pc[0] == pc[1]);
		const auto &m = cls[pc[0]];
		assert(m.minX == 136.0f && m.maxX == 283.0f && m.primCount == 150u);
		assert(cls[1u - pc[0]].primCount == 0u);
	}

	// 2. Two different players on the same Y line separated by 40px must NOT merge.
	{
		std::vector<TestCluster> cls = {
			{ 100.0f, 400.0f, 200.0f, 415.0f, 80u, 0u, 0u },
			{ 240.0f, 400.0f, 340.0f, 415.0f, 80u, 0u, 0u },
		};
		std::vector<uint32_t> pc = { 0u, 1u };
		MergeWorld2DClusters(cls, pc, 480.0f, 260.0f);
		assert(pc[0] != pc[1]);
		assert(cls[0].primCount == 80u && cls[1].primCount == 80u);
	}

	// 3. Two different lines (y=400..415 vs y=424..439) separated by 16px in X must NOT merge.
	{
		std::vector<TestCluster> cls = {
			{ 100.0f, 400.0f, 200.0f, 415.0f, 80u, 0u, 0u },
			{ 216.0f, 424.0f, 260.0f, 439.0f, 40u, 0u, 0u },
		};
		std::vector<uint32_t> pc = { 0u, 1u };
		MergeWorld2DClusters(cls, pc, 480.0f, 260.0f);
		assert(pc[0] != pc[1]);
	}

	// 4. Overlapping outline + fill clusters still merge even if taller than 36px.
	{
		std::vector<TestCluster> cls = {
			{ 500.0f, 300.0f, 620.0f, 350.0f, 60u, 0u, 0u },
			{ 502.0f, 302.0f, 622.0f, 352.0f, 60u, 0u, 0u },
		};
		std::vector<uint32_t> pc = { 0u, 1u };
		MergeWorld2DClusters(cls, pc, 480.0f, 260.0f);
		assert(pc[0] == pc[1]);
		assert(cls[pc[0]].primCount == 120u);
	}

	puts("PASS: world2d_cluster_merge");
	return 0;
}
