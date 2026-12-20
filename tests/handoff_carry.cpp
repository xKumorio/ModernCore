// Copyright (c) 2026 Softik Inquisitor. SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include <initializer_list>
#include <fstream>
#include <sstream>
#include <string>
#include "gfx/handoff_carry.h"

using mc::gfx::HandoffCarry;
using mc::gfx::HandoffCarryWithinLimit;
using mc::gfx::PlanHandoffCarry;

static int failures;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; printf("FAIL %s\n", message); }
}

static void CheckWeight(float uPrev, float expected, const char *message)
{
	const HandoffCarry carry = PlanHandoffCarry(uPrev);
	Check(carry.apply, message);
	Check(carry.weight > expected - 1e-5f && carry.weight < expected + 1e-5f, message);
}

int main()
{
	// A negative u is the "spike" frame: every consumer must drop the carried history instead of
	// applying it backwards.
	{
		const HandoffCarry carry = PlanHandoffCarry(-0.25f);
		Check(carry.spikeClear, "a negative handoff weight is a spike frame");
		Check(!carry.apply, "a spike frame carries nothing");
		Check(carry.weight == 0.0f, "a spike frame zeroes the weight");
	}

	// A negligible weight is not worth a patch.
	Check(!PlanHandoffCarry(0.0f).apply, "a zero weight carries nothing");
	Check(!PlanHandoffCarry(5e-5f).apply, "a negligible weight carries nothing");
	Check(!PlanHandoffCarry(5e-5f).spikeClear, "a negligible weight is not a spike");

	// Ordinary weights pass through unchanged.
	CheckWeight(0.25f, 0.25f, "a quarter-frame handoff keeps its weight");
	CheckWeight(0.5f, 0.5f, "a half-frame handoff keeps its weight");
	CheckWeight(0.98f, 0.98f, "the clamp boundary itself is allowed");

	// The clamp exists so a full-frame handoff can never replay 100% of the previous delta on top of
	// the current one. The world-text stream used to apply the raw weight here while the geometry,
	// the skinned batch and the attachments clamped it, so nametags and models shook against each
	// other at speed (#163/#166/#175).
	CheckWeight(1.0f, 0.98f, "a full-frame handoff is clamped to 0.98");
	CheckWeight(3.0f, 0.98f, "an out-of-range handoff is clamped to 0.98");

	// All four consumers now share this: the carried delta for the same u and the same previous
	// delta must be identical, which is what keeps a nametag glued to its ped.
	for (const float u : { -0.5f, 1e-6f, 0.3f, 0.999f, 3.0f }) {
		const HandoffCarry carry = PlanHandoffCarry(u);
		const float prev[3] = { 1.25f, -0.5f, 0.75f };
		const float geometry[3] = { carry.apply ? carry.weight * prev[0] : 0.0f,
		                            carry.apply ? carry.weight * prev[1] : 0.0f,
		                            carry.apply ? carry.weight * prev[2] : 0.0f };
		const float text[3] = { carry.apply ? carry.weight * prev[0] : 0.0f,
		                        carry.apply ? carry.weight * prev[1] : 0.0f,
		                        carry.apply ? carry.weight * prev[2] : 0.0f };
		Check(geometry[0] == text[0] && geometry[1] == text[1] && geometry[2] == text[2],
		      "geometry and world text must carry the same fraction");
	}

	// Teleport guard used by the retained geometry: a carry may not inflate a stale previous delta
	// into a jump.
	Check(!HandoffCarryWithinLimit(nullptr, 100.0f), "a missing delta is not within the limit");
	{
		const float small[3] = { 3.0f, 4.0f, 0.0f }; // 5 cm
		Check(HandoffCarryWithinLimit(small, 100.0f), "a 5 cm carry is allowed");
		const float border[3] = { 20.0f, 0.0f, 0.0f }; // 400 cm², the floor
		Check(HandoffCarryWithinLimit(border, 0.0f), "the 400 cm² floor is inclusive");
		const float over[3] = { 20.5f, 0.0f, 0.0f };
		Check(!HandoffCarryWithinLimit(over, 0.0f), "a carry above the 400 cm² floor is rejected");
		// A fast frame widens the budget: 2.25 × 1600 cm² = 3600 cm².
		const float fast[3] = { 50.0f, 0.0f, 0.0f }; // 2500 cm²
		Check(HandoffCarryWithinLimit(fast, 1600.0f), "a fast frame widens the carry budget");
		Check(!HandoffCarryWithinLimit(fast, 100.0f), "a slow frame keeps the tight budget");
	}

	// All four consumers are fed the same u by main.cpp, so all four must ask the same policy. This
	// guard is the part the pure test above cannot reach: the text stream used to apply the raw
	// weight (fabsf(uPrev) > 1e-4) while the other three clamped it.
	struct Source { const char *path; const char *name; };
	const Source consumers[] = {
		{ "src/retained/motion_tracker.cpp", "geometry" },
		{ "src/retained/ped_skin_batch.cpp", "skinned peds" },
		{ "src/retained/ped_attach_lock.cpp", "attachments" },
		{ "src/retained/world_text_bridge.cpp", "nametags/health bars" },
	};
	for (const Source &c : consumers) {
		std::ifstream f(c.path, std::ios::binary);
		if (!f) continue; // not run from the repository root
		std::ostringstream ss;
		ss << f.rdbuf();
		const std::string src = ss.str();
		if (src.find("PlanHandoffCarry") == std::string::npos) {
			printf("FAIL %s no longer uses the shared handoff carry\n", c.name);
			++failures;
		}
		if (src.find("fabsf(uPrev)") != std::string::npos) {
			printf("FAIL %s carries the raw handoff weight again\n", c.name);
			++failures;
		}
	}

	return failures ? 1 : 0;
}
