// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/retained/world2d_anchor_filter.h"
#include <stdio.h>

static int g_fail = 0;

static void Expect(bool cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		++g_fail;
	}
}

int main()
{
	using namespace mc::retained;
	constexpr float W = 1920.0f, H = 1080.0f;
	constexpr size_t kCap = 511u;

	// 1. On-screen nametag anchor accepted.
	Expect(ShouldAcceptCalcScreenAnchor(960.0f, 360.0f, 15.0f, W, H, 0u, kCap),
	       "On-screen nametag must be accepted");

	// 2. Slightly off-screen (within 25% margin) nametag accepted.
	Expect(ShouldAcceptCalcScreenAnchor(-200.0f, 500.0f, 15.0f, W, H, 0u, kCap),
	       "Slightly off-screen nametag within 25% margin must be accepted");

	// 3. Far off-screen SALodLights spam (from report #552477: x=-1885, x=2962, y=-418) rejected.
	Expect(!ShouldAcceptCalcScreenAnchor(-1885.4f, 180.2f, 400.0f, W, H, 0u, kCap),
	       "Far-left off-screen LOD light must be rejected");
	Expect(!ShouldAcceptCalcScreenAnchor(2962.8f, 176.3f, 400.0f, W, H, 0u, kCap),
	       "Far-right off-screen LOD light must be rejected");
	Expect(!ShouldAcceptCalcScreenAnchor(960.0f, -418.1f, 400.0f, W, H, 0u, kCap),
	       "Far-top off-screen LOD light must be rejected");

	// 4. Distant (> 250 m) LOD lights accepted when buffer < 50% full, rejected once >= 50% full.
	Expect(ShouldAcceptCalcScreenAnchor(960.0f, 540.0f, 400.0f, W, H, 100u, kCap),
	       "Distant anchor allowed when buffer has ample headroom");
	Expect(!ShouldAcceptCalcScreenAnchor(960.0f, 540.0f, 400.0f, W, H, 260u, kCap),
	       "Distant >250m LOD light must not consume reserved near-anchor budget");

	// 5. Near nametag (< 250 m) STILL accepted even when buffer is > 50% full.
	Expect(ShouldAcceptCalcScreenAnchor(960.0f, 360.0f, 35.0f, W, H, 400u, kCap),
	       "Near nametag must still be accepted in reserved upper half");
	Expect(!ShouldAcceptCalcScreenAnchor(960.0f, 360.0f, 35.0f, W, H, kCap, kCap),
	       "Full buffer must reject");

	// 6. CalcScreenCallerFilter suppresses SALodLights-style distant LOD corona sweeps (>=24 far calls/frame)
	//    while preserving SA-MP / custom nametag callers completely.
	CalcScreenCallerFilter cf;
	constexpr uintptr_t kLodCaller = 0x6F3CDBA9u;
	constexpr uintptr_t kTagCaller = 0x04E51234u;
	Expect(!cf.Observe(kTagCaller, 15.0f) && !cf.JustSuppressed(), "Near nametag caller must not be suppressed");
	for (uint32_t i = 0u; i < 23u; ++i)
		Expect(!cf.Observe(kLodCaller, 320.0f) && !cf.JustSuppressed(), "Before 24 far calls caller is not yet suppressed");
	Expect(cf.Observe(kLodCaller, 320.0f) && cf.JustSuppressed(), "24th far call must trip suppression and flag retroactive purge");
	Expect(cf.Observe(kLodCaller, 45.0f) && !cf.JustSuppressed(), "Near streetlights from suppressed LOD caller must also be dropped");
	Expect(!cf.Observe(kTagCaller, 18.0f), "Unrelated nametag caller must remain unaffected");
	cf.EndFrame();
	// Next frame: suppressed immediately on call #1 (even for <250 m streetlamps), and persists across silent/interior frames.
	Expect(cf.Observe(kLodCaller, 60.0f) && !cf.JustSuppressed(), "Suppressed LOD caller must stay suppressed on next frame");
	cf.EndFrame();
	cf.EndFrame(); // interior (0 calls) must not clear suppression
	Expect(cf.Observe(kLodCaller, 80.0f), "Suppressed LOD caller must persist across zero-call interior frames");
	// Four active frames with no far calls release suppression cleanly.
	for (int f = 0; f < 4; ++f) {
		cf.Observe(kLodCaller, 20.0f);
		cf.EndFrame();
	}
	Expect(!cf.Observe(kLodCaller, 20.0f), "Caller that stops emitting far sweeps for 4 active frames must be released");
	Expect(!cf.Observe(0u, 900.0f), "Zero return address must never be suppressed");

	if (g_fail) return 1;
	puts("PASS: world2d_anchor_filter");
	return 0;
}
