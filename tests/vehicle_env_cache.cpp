// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include "sim/cpu_opt_gta.cpp"

namespace mc {
Config g_cfg{};
void DebugSessionSetDnExtMod(bool) {}
void LogInfo(const char *, ...) {}
void LogWarn(const char *, ...) {}
bool IsReadableRange(const void *, size_t) { return false; }
bool PatchBytes(uintptr_t, const void *, const void *, size_t) { return false; }
bool PatchTrampoline(uintptr_t, size_t, const uint8_t *, void *, void **, const char *) { return false; }
bool IsGta10US() { return false; }
DegradeLevel SentinelLevel() { return DegradeLevel::kL3CoupledRetained; }
JobSystem &JobSystem::Instance() { static JobSystem jobs; return jobs; }
void JobSystem::Shutdown() {}
void JobSystem::ParallelFor(uint32_t n, uint32_t, RangeFn fn, void *ctx) { fn(0, n, ctx); }
}

namespace {
struct Link { Link *next, *prev; };
struct Clump { uint32_t object[2]; Link atomics, lights, cameras; };
static_assert(offsetof(Clump, atomics) == 0x08 && offsetof(Clump, lights) == 0x10);
struct ModelInfo { uint8_t pad[0x1C]; Clump *clump; };
static_assert(offsetof(ModelInfo, clump) == 0x1C);

int calls;
void __fastcall SetCoeff(void *, void *, float) { ++calls; }

// RenderWare lists are circular, so an empty one points at itself.
void Create(Clump &c, Link &atomic)
{
	c.lights = { &c.lights, &c.lights };
	c.cameras = { &c.cameras, &c.cameras };
	c.atomics = { &atomic, &atomic };
	atomic = { &c.atomics, &c.atomics };
}
}

int main()
{
	using namespace mc::sim;
	g_origVehSetEnvMapCoeff = reinterpret_cast<VehSetEnvMapCoeffFn>(&SetCoeff);
	Clump clump{};
	Link first{}, second{};
	ModelInfo info{ {}, &clump };
	int failures = 0;
	auto expect = [&](int want, const char *what) {
		if (calls != want) { ++failures; std::printf("FAIL %s: %d calls, expected %d\n", what, calls, want); }
	};

	Create(clump, first);
	HkVehSetEnvMapCoeff(&info, nullptr, 0.5f);
	expect(1, "first model");
	HkVehSetEnvMapCoeff(&info, nullptr, 0.5f);
	expect(1, "same model again");
	HkVehSetEnvMapCoeff(&info, nullptr, 0.25f);
	expect(2, "new coefficient");
	// The model is unloaded and another one gets the same clump address.
	Create(clump, second);
	HkVehSetEnvMapCoeff(&info, nullptr, 0.25f);
	expect(3, "another model at the same address");
	HkVehSetEnvMapCoeff(&info, nullptr, 0.25f);
	expect(3, "the other model again");
	// Atomics are pooled as well, so the whole layout can repeat for a different model.
	ModelInfo other{ {}, &clump };
	HkVehSetEnvMapCoeff(&other, nullptr, 0.25f);
	expect(4, "another model with the same clump and atomics");
	if (!failures) std::puts("PASS vehicle env-map cache follows the model");
	return failures != 0;
}
