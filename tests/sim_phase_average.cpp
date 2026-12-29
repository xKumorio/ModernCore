// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/sim_phase_average.h"
#include <cmath>
#include <cstdio>

int main()
{
	int failures = 0;
	const auto check = [&](bool ok, const char *name) {
		std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
		failures += !ok;
	};
	mc::SimPhaseAverage avg;
	mc::SimPhaseAverage::Phases p{};
	float hz = 0.0f;
	const auto fill = [&](float tick, uint32_t ticks) {
		for (uint32_t i = 0; i < ticks; ++i) avg.Add({ tick, tick * 0.5f, tick * 0.25f, 1.0f, 0.5f, 0.0f });
	};
	check(!avg.Take(100u, 1000u, p, hz), "an empty window");
	fill(20.0f, 19u);
	check(!avg.Take(100u, 5000u, p, hz), "too few ticks");
	fill(20.0f, 250u);
	check(avg.Take(100u, 5000u, p, hz) && std::fabs(hz - 50.0f) < 0.1f && std::fabs(p.game - 10.0f) < 0.01f &&
	      std::fabs(p.scene - 5.0f) < 0.01f && std::fabs(p.endToPresent - 1.0f) < 0.01f, "50 Hz of 100 with its phases");
	fill(20.0f, 250u);
	check(!avg.Take(100u, 10000u, p, hz), "one line per 30 seconds");
	fill(20.0f, 250u);
	check(avg.Take(100u, 35000u, p, hz), "and the next after them");
	fill(10.0f, 500u);
	check(!avg.Take(100u, 90000u, p, hz) && std::fabs(hz - 100.0f) < 0.1f, "the window starts clean, full speed is quiet");
	fill(28.6f, 175u);
	check(!avg.Take(35u, 130000u, p, hz), "35 Hz is not slow when the player asked for 35");
	fill(20.0f, 250u);
	check(!avg.Take(0u, 200000u, p, hz), "no target, nothing to compare with");
	return failures != 0;
}
