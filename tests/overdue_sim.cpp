// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/config.h"
#include "sim/decoupled_loop.h"
#include "sim/subtick_policy.h"
#include <cstdio>

using namespace mc::sim;

static bool Overdue(int64_t full, int64_t sub, int64_t lastTimerAge, int64_t nextTimerAge)
{
	// Microseconds, one CPU-limited world step and one actual player update from the 100/100 Hz profile.
	constexpr int64_t start = 1000000, period = 10000, guard = 1015, headroom = 350;
	const int64_t end = start + full;
	int64_t render = start, sim = start;
	uint8_t probe = 0;
	const bool late = AdvanceSubtickAfterFullIdle(true, 100, 100, 100, 1000000, start, end, full,
	                                              period, period, period, guard, headroom, sub, probe, render, sim);
	auto decide = [&](int64_t now, int64_t age, int count) {
		return DecideSubtickStep(now, sim, render, now - age, guard, period, period, sub, headroom, count, 3, late);
	};
	const auto player = decide(end, lastTimerAge, 0);
	const int64_t playerEnd = player.waitTargetQpc + sub;
	sim = player.waitTargetQpc + period;
	const auto world = decide(playerEnd, nextTimerAge, 1);
	const int64_t before = player.waitTargetQpc - end, after = world.waitTargetQpc - playerEnd;
	std::printf("full=%lld sub=%lld before=%lld after=%lld us\n", full, sub, before, after);
	return !player.dueForRender && world.dueForRender &&
	       before == (std::max)(0LL, guard - lastTimerAge) && after == (std::max)(0LL, guard - nextTimerAge);
}

int main()
{
	bool ok = Overdue(18981, 4618, 18981, 4618);
	ok &= Overdue(18981, 4618, 100, 400);
	ok &= Overdue(20500, 2000, 20500, 2000);
	// #259: CPU-bound crowd frames in the 12.5-15ms band (67-80 Hz) must also trigger overdue recovery.
	ok &= Overdue(13500, 2000, 13500, 2000);
	// #314: Sniper caps PedTick to 60 Hz; vehicle/swim caps to 100 Hz; on-foot stays uncapped.
	ok &= ResolveEffectivePedHz(500u, false, false, true) == 60u;
	ok &= ResolveEffectivePedHz(50u,  false, false, true) == 50u;
	ok &= ResolveEffectivePedHz(500u, true,  false, false) == 100u;
	ok &= ResolveEffectivePedHz(500u, false, true,  false) == 100u;
	ok &= ResolveEffectivePedHz(500u, false, false, false) == 500u;
	auto expect = [&](bool condition, const char *what) {
		if (!condition) { std::printf("FAIL: %s\n", what); ok = false; }
	};
	// #490: cap SimHz only when GPU Replay is actually active, not merely when CameraInterp=1.
	expect(!ShouldCapSniperSimHz(100u, 0u, 100u, 120u, false, true), "CameraInterp=0 remains uncapped");
	expect(ShouldCapSniperSimHz(100u, 0u, 100u, 120u, true, true), "Replay headroom keeps the sniper cap");
	expect(ShouldCapSniperSimHz(100u, 0u, 100u, 0u, true, true), "uncapped Replay keeps the sniper cap");
	expect(!ShouldCapSniperSimHz(100u, 0u, 100u, 100u, true, true), "Cap == SimHz is lockstep, not Replay");
	expect(!ShouldCapSniperSimHz(100u, 0u, 100u, 60u, true, true), "Cap < SimHz is lockstep, not Replay");
	expect(!ShouldCapSniperSimHz(100u, 0u, 0u, 120u, true, true), "SimHz=0 is 1:1 true FPS");
	expect(!ShouldCapSniperSimHz(60u, 0u, 100u, 120u, true, true), "60 Hz needs no additional cap");
	expect(!ShouldCapSniperSimHz(100u, 2u, 100u, 120u, true, true), "integer present stride remains excluded");
	expect(!ShouldCapSniperSimHz(100u, 0u, 100u, 120u, true, false), "no sniper means no cap");

	// Exercise the same ResolveEffectiveSimHz -> ComputeSimPacing -> sniper gate sequence as PaceBeforeTimerUpdate.
	auto capFor = [](uint32_t simHz, uint32_t capFps, bool cameraInterp, bool hasAmazing) {
		const uint32_t effCfg = mc::ResolveEffectiveSimHz(simHz, capFps, cameraInterp, hasAmazing);
		uint32_t hz = 0u, stride = 0u;
		mc::ComputeSimPacing(effCfg, capFps, hz, stride);
		return ShouldCapSniperSimHz(hz, stride, simHz, capFps, cameraInterp, true);
	};
	expect(!capFor(100u, 120u, false, true), "original Amazing #490 remains uncapped");
	expect(!capFor(100u, 100u, true, false), "CameraInterp=1 with Cap == SimHz remains uncapped");
	expect(!capFor(100u, 60u, true, false), "CameraInterp=1 with Cap < SimHz remains uncapped");
	expect(capFor(100u, 120u, true, false), "real Replay headroom retains the #314 cap");
	expect(capFor(100u, 0u, true, false), "uncapped Render retains the #314 cap");
	expect(!capFor(100u, 30u, true, false), "integer present stride remains excluded end-to-end");
	// #243: Amazing Online preserves SimHz cap when CameraInterp=0; non-Amazing stays 1:1 when cap >= simHz.
	ok &= mc::ResolveEffectiveSimHz(100u, 240u, false, true) == 100u;
	ok &= mc::ResolveEffectiveSimHz(100u, 240u, false, false) == 0u;
	ok &= mc::ResolveEffectiveSimHz(100u, 240u, true,  false) == 100u;
	ok &= mc::ResolveEffectiveSimHz(100u, 60u,  false, false) == 100u;
	// Preserve explicit 20/100 pacing and a normal 100 Hz deadline.
	auto low = DecideSubtickStep(104000, 110000, 150000, 100000, 1015, 10000, 50000, 1500, 350, 0, 7);
	ok &= !low.dueForRender && low.waitTargetQpc == 110000;
	low = DecideSubtickStep(144000, 150000, 150000, 140000, 1015, 10000, 50000, 1500, 350, 4, 7);
	ok &= low.dueForRender && low.waitTargetQpc == 150000;
	auto normal = DecideSubtickStep(109000, 110000, 110000, 100000, 1015, 10000, 10000, 1500, 350, 0, 3);
	ok &= normal.dueForRender && normal.waitTargetQpc == 110000;
	std::printf("Overdue SIM: %s\n", ok ? "PASS" : "FAIL");
	return ok ? 0 : 1;
}
