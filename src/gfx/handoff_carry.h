// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// C0 handoff carry shared by every sub-tick motion patch: the retained geometry, the skinned ped
// batch, ped attachments and the world-text (nametags/health bars) stream all consume the same
// Camera1000Hz::LastWorldHandoff().u value in one frame from main.cpp. If one consumer interprets
// that weight differently the entity and its own nametag are displaced by a different amount and
// visibly shake against each other at speed (issues #163/#166/#175).
struct HandoffCarry {
	bool  apply      = false; // false for a spike frame or a negligible weight
	bool  spikeClear = false; // negative u: drop the carried history instead of reversing it
	float weight     = 0.0f;  // clamped weight to multiply the previous delta with
};

inline HandoffCarry PlanHandoffCarry(float uPrev)
{
	HandoffCarry carry{};
	carry.spikeClear = (uPrev < 0.0f);
	const float eff = carry.spikeClear ? 0.0f : ((uPrev > 0.98f) ? 0.98f : uPrev);
	carry.weight = eff;
	carry.apply  = (eff > 1e-4f);
	return carry;
}

// A carry must never inflate a teleport-sized previous delta into a visible jump: the retained
// geometry keeps clamping the patched delta to max(400 cm², 2.25 × frameMaxDistSq). The lighter
// streams (skinned peds, attachments, world text) rely on the weight clamp alone, as they already
// did before this header existed.
inline bool HandoffCarryWithinLimit(const float negDelta[3], float frameMaxDistSq)
{
	if (!negDelta) return false;
	const float nd2 = negDelta[0] * negDelta[0] + negDelta[1] * negDelta[1] + negDelta[2] * negDelta[2];
	const float maxD2 = (400.0f > frameMaxDistSq * 2.25f) ? 400.0f : frameMaxDistSq * 2.25f;
	return nd2 <= maxD2;
}

} // namespace mc::gfx
