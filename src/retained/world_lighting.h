// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../gfx/world_lights.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace mc::retained {

// CPointLight on the 32-bit GTA:SA client. Never follow the entity pointer or send it to the renderer.
struct GamePointLight {
	float    pos[3], dir[3], radius, rgb[3];
	uint32_t entity;
	uint8_t  type, fog, shadows, pad;
};
static_assert(sizeof(GamePointLight) == 0x30 && offsetof(GamePointLight, type) == 0x2c &&
              offsetof(GamePointLight, radius) == 0x18 && offsetof(GamePointLight, rgb) == 0x1c);

inline bool ValidLightFloat(float v)
{
	// Integer check also holds under /fp:fast.
	return (std::bit_cast<uint32_t>(v) & 0x7f800000u) != 0x7f800000u;
}

inline bool PackWorldLight(const GamePointLight &src, gfx::WorldLight &dst)
{
	// Only point and directional lights emit RGB. Anti-lights and fog have separate GTA passes.
	if (src.type > 1 || !ValidLightFloat(src.radius) || src.radius <= 0.f) return false;
	const float r2 = src.radius * src.radius;
	if (!ValidLightFloat(r2) || r2 < 1e-12f) return false;
	bool lit = false;
	for (int c = 0; c < 3; ++c) {
		if (!ValidLightFloat(src.pos[c]) || !ValidLightFloat(src.rgb[c])) return false;
		lit |= src.rgb[c] > 0.f;
	}
	if (!lit) return false;
	float dirScale = 0.f;
	if (src.type == 1) {
		const float d2 = src.dir[0] * src.dir[0] + src.dir[1] * src.dir[1] + src.dir[2] * src.dir[2];
		if (!ValidLightFloat(d2) || d2 < 1e-12f) return false;
		dirScale = 1.f / std::sqrt(d2);
	}
	for (int c = 0; c < 3; ++c) {
		dst.posInvR2[c] = src.pos[c];
		dst.rgbSpot[c] = (std::clamp)(src.rgb[c], 0.f, 65504.f);
		dst.dir[c] = src.type == 1 ? src.dir[c] * dirScale : 0.f;
	}
	dst.posInvR2[3] = 1.f / r2;
	dst.rgbSpot[3] = src.type == 1 ? 1.f : 0.f;
	dst.dir[3] = 0.f;
	return true;
}

// Dense rows of the same colour often sample a single luminous surface. Keep their peak
// RGB, but share one projected area (r^2) instead of multiplying its reach by the sample count.
// Distance and colour weights fade continuously as two rows approach or move apart.
inline void ShareLightArea(gfx::WorldLightGrid &grid, float *radii, const uint32_t *owners, uint32_t count)
{
	if (count < 3u) return;
	float neighbours[gfx::kWorldLightCount]{};
	float colour[gfx::kWorldLightCount][3];
	for (uint32_t i = 0; i < count; ++i) {
		const auto &a = grid.lights[i];
		if (!owners[i] || a.rgbSpot[3] != 0.f) continue;
		const float peak = (std::max)(a.rgbSpot[0], (std::max)(a.rgbSpot[1], a.rgbSpot[2]));
		for (int c = 0; c < 3; ++c) colour[i][c] = a.rgbSpot[c] / peak;
		const float inner2 = .01f * radii[i] * radii[i];
		for (uint32_t j = 0; j < i; ++j) {
			const auto &b = grid.lights[j];
			if (owners[i] != owners[j] || b.rgbSpot[3] != 0.f || radii[i] != radii[j]) continue;
			const float x = a.posInvR2[0] - b.posInvR2[0], y = a.posInvR2[1] - b.posInvR2[1], z = a.posInvR2[2] - b.posInvR2[2];
			const float d2 = x*x + y*y + z*z;
			if (d2 >= 4.f * inner2) continue;
			float difference = 0.f;
			for (int c = 0; c < 3; ++c) difference = (std::max)(difference, std::abs(colour[i][c] - colour[j][c]));
			const float proximity = (std::min)(1.f, (4.f - d2 / inner2) / 3.f);
			const float weight = proximity * (std::max)(0.f, 1.f - 4.f * difference);
			neighbours[i] += weight;
			neighbours[j] += weight;
		}
	}
	for (uint32_t i = 0; i < count; ++i) {
		// An isolated source or a pair of independent lamps keeps its original range.
		const float n = neighbours[i];
		if (n <= 1.f) continue;
		const float density = 1.f + n * (std::min)(1.f, n - 1.f);
		radii[i] /= std::sqrt(density);
		grid.lights[i].posInvR2[3] *= density;
	}
}

inline void BuildWorldLights(gfx::WorldLightFrame &frame, const GamePointLight *lights, uint32_t n)
{
	frame.sampled = true;
	frame.count = 0;
	if (!lights || !n) return;
	float radii[gfx::kWorldLightCount];
	uint32_t owners[gfx::kWorldLightCount];
	auto &grid = frame.grid;
	for (uint32_t i = 0; i < n && frame.count < gfx::kWorldLightCount; ++i) {
		const auto &s = lights[i];
		if (!PackWorldLight(s, grid.lights[frame.count])) continue;
		owners[frame.count] = s.entity;
		radii[frame.count++] = s.radius;
	}
	if (!frame.count) return;
	ShareLightArea(grid, radii, owners, frame.count);
	for (uint32_t i = 0; i < frame.count; ++i) {
		for (int c = 0; c < 3; ++c) {
			const float v = grid.lights[i].posInvR2[c];
			const float lo = v - radii[i], hi = v + radii[i];
			frame.lo[c] = i ? (std::min)(lo, frame.lo[c]) : lo;
			frame.hi[c] = i ? (std::max)(hi, frame.hi[c]) : hi;
		}
	}
	std::memset(grid.cells, 0, sizeof(grid.cells));
	std::memset(frame.rowNonEmpty, 0, sizeof(frame.rowNonEmpty));
	for (int c = 0; c < 2; ++c) {
		const float span = frame.hi[c] - frame.lo[c];
		if (!ValidLightFloat(span)) { frame.count = 0; return; }
		grid.xy[c] = frame.lo[c];
		grid.xy[2 + c] = 16.f / (std::max)(span, .001f);
	}
	auto cell = [&](int axis, float v) {
		const float u = (v - grid.xy[axis]) * grid.xy[2 + axis];
		return static_cast<int>((std::clamp)(u, 0.f, 15.f));
	};
	for (uint32_t i = 0; i < frame.count; ++i) {
		const auto &p = grid.lights[i].posInvR2;
		const float r = radii[i];
		const int x0 = cell(0, p[0] - r), x1 = cell(0, p[0] + r);
		const int y0 = cell(1, p[1] - r), y1 = cell(1, p[1] + r);
		const uint16_t rowMask = static_cast<uint16_t>(((2u << x1) - 1u) & ~((1u << x0) - 1u));
		for (int y = y0; y <= y1; ++y) {
			frame.rowNonEmpty[y] |= rowMask;
			for (int x = x0; x <= x1; ++x) grid.cells[16*y + x][i / 32u] |= 1u << (i % 32u);
		}
	}
}

} // namespace mc::retained
