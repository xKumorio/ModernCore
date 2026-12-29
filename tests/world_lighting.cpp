// ModernCore by Softik Inquisitor. World-space lighting regressions. SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "retained/world_lighting.h"
#include <cstdio>
#include <limits>
#include <cmath>

using namespace mc;
using namespace mc::retained;

static int failures;
static void Check(bool ok, const char *why)
{
	if (!ok) { std::printf("FAIL: %s\n", why); ++failures; }
}

static uint32_t Candidates(const gfx::WorldLightGrid &grid, float x, float y)
{
	const float u = (x - grid.xy[0]) * grid.xy[2], v = (y - grid.xy[1]) * grid.xy[3];
	if (!(u >= 0.f && v >= 0.f && u < 16.f && v < 16.f)) return 0u;
	return grid.cells[static_cast<unsigned>(v) * 16u + static_cast<unsigned>(u)][0];
}

int main()
{
	gfx::WorldLightFrame frame{};
	GamePointLight lamps[32]{};
	auto &l = lamps[0];
	// A 96 m road section, a traffic signal over one end and a separate mesh beyond it.
	l.pos[0] = 2048.f; l.pos[1] = -1024.f; l.pos[2] = 18.f;
	l.radius = 14.f; l.rgb[0] = .4f; l.rgb[1] = .08f;
	BuildWorldLights(frame, lamps, 1);
	Check(frame.count == 1 && frame.sampled, "missing native light");
	Check(Candidates(frame.grid, 2051.f, -1024.f) == 1, "near road excluded");
	Check(!Candidates(frame.grid, 2051.f, -928.f), "far intersection inherited light");
	const float bridge[] = {2048.f, -976.f, 12.5f, 52.f};
	const float crossing[] = {2048.f, -900.f, 12.5f, 28.f};
	Check(frame.Intersects(bridge), "long mesh culled by origin");
	Check(!frame.Intersects(crossing), "separate intersection admitted");
	Check(frame.grid.lights[0].rgbSpot[0] == .4f, "altered native RGB");
	Check(std::abs(frame.grid.lights[0].posInvR2[3] * 196.f - 1.f) < 1e-6f, "invalid falloff scale");
	for (int type : {2,3,4,5,255}) {
		l.type = static_cast<uint8_t>(type); BuildWorldLights(frame, lamps, 1);
		Check(frame.count == 0 && !frame.Intersects(bridge), "fog/dark/invalid light interpreted as emission");
	}
	l.type = 1u;
	BuildWorldLights(frame, lamps, 1);
	Check(!frame.count, "zero-length spot direction accepted");
	l.dir[1] = -4.f;
	BuildWorldLights(frame, lamps, 1);
	Check(frame.count == 1 && frame.grid.lights[0].dir[1] == -1.f && frame.grid.lights[0].rgbSpot[3] == 1.f, "invalid spot direction");
	l.type = 0u;
	for (float r : {0.f, -2.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
		l.radius = r; BuildWorldLights(frame, lamps, 1); Check(!frame.count, "invalid radius accepted");
	}
	l.radius = 1.f; l.pos[0] = std::numeric_limits<float>::quiet_NaN();
	BuildWorldLights(frame, lamps, 1); Check(!frame.count, "invalid position accepted");
	l.pos[0] = 0.f; l.rgb[0] = std::numeric_limits<float>::infinity();
	BuildWorldLights(frame, lamps, 1); Check(!frame.count, "infinite RGB accepted");
	l.rgb[0] = 1.f;
	for (unsigned i = 0; i < 32; ++i) {
		lamps[i] = l;
		lamps[i].pos[0] = -2048.f + 2.45f * i;
		lamps[i].pos[1] = 1024.f + 1.21f * (i % 7);
		lamps[i].radius = .5f + float(i % 11);
	}
	BuildWorldLights(frame, lamps, 32);
	Check(frame.count == 32, "stock light capacity lost");
	for (unsigned i = 0; i < 32; ++i) {
		const auto &s = lamps[i];
		for (int x = -7; x <= 7; ++x) for (int y = -7; y <= 7; ++y) {
			if (x*x + y*y >= 64) continue;
			const float px = s.pos[0] + x * s.radius / 8.f, py = s.pos[1] + y * s.radius / 8.f;
			Check((Candidates(frame.grid, px, py) & (1u << i)) != 0u, "grid dropped a valid fragment");
		}
	}
	BuildWorldLights(frame, lamps, 1);
	Check(!Candidates(frame.grid, lamps[31].pos[0], lamps[31].pos[1]), "stale grid after light count shrank");
	lamps[0].pos[0] = -(std::numeric_limits<float>::max)();
	lamps[1].pos[0] = (std::numeric_limits<float>::max)();
	BuildWorldLights(frame, lamps, 2);
	Check(!frame.count, "invalid grid span could reach float-to-integer conversion");
	frame.Reset();
	Check(!frame.sampled && !frame.count && !frame.Intersects(bridge), "stale lighting after frame reuse");
	BuildWorldLights(frame, nullptr, 0);
	Check(frame.sampled && !frame.count && !frame.Intersects(bridge), "empty scene");

	// Sparse lights at opposite corners: a mesh in the empty gap between them must not get kWorldLightBit
	// just because it falls inside the global AABB of all emitters.
	{
		GamePointLight sparse[2]{};
		sparse[0].pos[0] = -400.f; sparse[0].pos[1] = -400.f; sparse[0].pos[2] = 10.f;
		sparse[0].radius = 10.f; sparse[0].rgb[0] = 1.f;
		sparse[1].pos[0] = 400.f; sparse[1].pos[1] = 400.f; sparse[1].pos[2] = 10.f;
		sparse[1].radius = 10.f; sparse[1].rgb[1] = 1.f;
		BuildWorldLights(frame, sparse, 2);
		const float gapMesh[]  = { 0.f, 0.f, 10.f, 20.f };
		const float corner0[]  = { -395.f, -395.f, 10.f, 10.f };
		const float corner1[]  = { 395.f, 395.f, 10.f, 10.f };
		Check(!frame.Intersects(gapMesh), "empty gap between sparse lights falsely intersected");
		Check(frame.Intersects(corner0), "mesh near corner0 light missed");
		Check(frame.Intersects(corner1), "mesh near corner1 light missed");
	}
	std::printf("world lights: %s (%d errors)\n", failures ? "FAILED" : "PASS", failures);
	return failures != 0;
}
