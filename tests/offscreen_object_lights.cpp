// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// A street lamp created by the server has to light the road and the player while the camera looks away from it.
#include "sim/renderer_opt.h"
#include "sim/replay_frustum.h"

#include <cmath>
#include <cstdio>

int main()
{
	int failures = 0;
	mc::sim::ReplayFrustum frustum;
	frustum.Update(100, true, true, 0.0f, 1.0f);

	// samp: AddEntityToRenderList drops the object and samp.dll pre-renders it only inside the real frustum.
	for (int samp = 0; samp < 2; ++samp) {
		for (int effects = 0; effects < 2; ++effects) {
			for (float forward = -20.0f; forward <= 20.0f; forward += 0.5f) {
				bool wideScan = true, widePhase = true;
				const auto visible = [&] {
					const bool real = forward > 0.0f;
					return real || (wideScan && fabsf(forward) <= frustum.nearShellR);
				};
				int listed = 0, invisible = 0, sampDraws = 0;
				if (visible()) {
					if (mc::sim::AddOrKeepOffscreen(effects != 0, [&] { if (!samp) ++listed; }, [&] { return listed; },
					                                [&] { return mc::sim::InStreamingView(wideScan, widePhase, visible); }))
						++invisible;
				} else if (effects) {
					++invisible; // SetupEntityVisibility returned 2
				}
				if (samp && forward > 0.0f) ++sampDraws;
				const int preRenders = listed + invisible + sampDraws;
				// Zero loses the light, two add it twice and make the player brighter.
				if (effects && preRenders != 1) {
					if (failures < 5) printf("FAIL samp=%d forward=%.1f preRenders=%d\n", samp, forward, preRenders);
					++failures;
				}
				if (!effects && invisible) ++failures;
				if (!wideScan || !widePhase) ++failures;
			}
		}
	}
	// Issue #462: wide replay frustum must stay active during RenderEffects (3D coronas/shadows)
	// and end before Render2dStuff/EndScene so behind-camera peds do not pass CEntity::GetIsOnScreen().
	{
		bool widePhase = true;
		bool behindVisibleInEffects = false;
		auto pedOnScreen = [&](float forward) {
			return forward > 0.0f || (widePhase && fabsf(forward) <= frustum.nearShellR);
		};
		mc::sim::FinishWidePhaseAfterEffects(widePhase, [&] {
			behindVisibleInEffects = pedOnScreen(-3.0f);
		});
		if (!behindVisibleInEffects) {
			printf("FAIL #462 widePhase cleared too early during RenderEffects\n");
			++failures;
		}
		if (widePhase || pedOnScreen(-3.0f) || !pedOnScreen(5.0f)) {
			printf("FAIL #462 widePhase leaked past RenderEffects into 2D/EndScene\n");
			++failures;
		}
	}
	printf("offscreen_object_lights: %s (%d)\n", failures ? "FAILED" : "PASSED", failures);
	return failures != 0;
}
