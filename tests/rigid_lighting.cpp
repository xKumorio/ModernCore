// ModernCore by Softik Inquisitor. Local lighting regression. SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "retained/rigid_lighting.h"
#include <cstdio>
#include <cmath>

using namespace mc;
using namespace mc::retained;

static int failures, ltmReads;

static rw::RwMatrix *ReadLtm(rw::RwFrame *frame)
{
	++ltmReads;
	return &frame->ltm;
}

static void Check(bool ok, const char *description)
{
	if (!ok) {
		std::printf("FAIL %s\n", description);
		++failures;
	}
}

int main()
{
	rw::RwFrame frame{};
	frame.ltm.at.z = -1.f;
	frame.object.privateFlags = 1u;
	rw::RpLight lamp{};
	lamp.object.object.flags = rw::kRpLightAtomicsFlag;
	lamp.object.object.parent = &frame;
	const rw::RpLight *lights[6] = { &lamp };
	const rw::RwRGBAReal colors[] = { { .92f, .12f, .09f, 1.f }, { .16f, .75f, .29f, 1.f } };

	for (const auto &rgb : colors) {
		lamp.color = rgb;
		for (float sun : { 0.f, .38f }) {
			auto sample = [&](bool spatial) {
				RwLightSnap s{};
				s.sun[0] = s.sun[1] = s.sun[2] = sun;
				AddRigidPointLights(s, spatial, lights, ReadLtm);
				return s;
			};
			ltmReads = 0;
			const auto world = sample(UseWorldLights(false, false, false, false));
			for (int c = 0; c < 3; ++c) {
				Check(world.amb[c] == .45f && world.sun[c] == sun,
				      "local RGB changed the ambient or sun of a world mesh");
			}
			Check(!ltmReads, "ineligible surface requested a local light transform");
			ltmReads = 0;
			const auto car = sample(UseWorldLights(true, false, false, false));
			Check(ltmReads == 1, "vehicle or accessory missed its light");
			const auto accessory = sample(UseWorldLights(false, true, false, false));
			const auto ped = sample(UseWorldLights(false, false, true, false));
			const auto weapon = sample(UseWorldLights(false, false, false, true));
			const auto cObject = sample(UseWorldLights(false, false, false, false, true));
			Check(ltmReads == 5, "per-entity light was skipped (including SA-MP CObject attach #514)");
			const float expected[] = {rgb.r, rgb.g, rgb.b};
			for (auto *entity : { &car, &accessory, &ped, &weapon, &cObject }) {
				for (int c = 0; c < 3; ++c) {
					const float light = sun == 0.f ? entity->sun[c] : entity->amb[c];
					const float target = sun == 0.f ? expected[c] : .45f + expected[c] * .45f;
					Check(std::abs(light - target) < .00001f, "per-entity lighting changed");
				}
			}
		}
	}
	lamp.object.object.flags = 0;
	RwLightSnap unlit{};
	ltmReads = 0;
	AddRigidPointLights(unlit, false, lights, ReadLtm);
	Check(!ltmReads && unlit.amb[0] == .45f && unlit.sun[0] == 0.f, "inactive light was reused");
	std::printf("rigid_lighting: %s (%d)\n", failures ? "FAILED" : "PASSED", failures);
	return failures != 0;
}
