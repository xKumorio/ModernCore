// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/retained/corona_quad_promote.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

using namespace mc::retained;

static float HalfToFloat(uint16_t h)
{
	const uint32_t s = static_cast<uint32_t>(h >> 15u) << 31u;
	uint32_t e = (h >> 10u) & 0x1Fu;
	uint32_t m = h & 0x3FFu;
	uint32_t out = 0u;
	if (e == 0u) {
		if (m != 0u) {
			e = 113u;
			while ((m & 0x400u) == 0u) { m <<= 1u; --e; }
			m &= 0x3FFu;
			out = s | (e << 23u) | (m << 13u);
		} else {
			out = s;
		}
	} else if (e == 31u) {
		out = s | 0x7F800000u | (m << 13u);
	} else {
		out = s | ((e + 112u) << 23u) | (m << 13u);
	}
	float f = 0.0f;
	memcpy(&f, &out, 4u);
	return f;
}

int main()
{
	// 1. Standard TRIANGLEFAN corona quad emitted by ImVehFt / RenderOneXLUSprite_Rotate_Aspect.
	const float sx = 960.0f, sy = 540.0f, halfW = 40.0f, halfH = 30.0f;
	const RhwCoronaVert28 fan[4] = {
		{ sx - halfW, sy - halfH, 0.2f, 0.1f, 0xFFE0F0FFu, 0.0f, 0.0f },
		{ sx + halfW, sy - halfH, 0.2f, 0.1f, 0xFFE0F0FFu, 1.0f, 0.0f },
		{ sx + halfW, sy + halfH, 0.2f, 0.1f, 0xFFE0F0FFu, 1.0f, 1.0f },
		{ sx - halfW, sy + halfH, 0.2f, 0.1f, 0xFFE0F0FFu, 0.0f, 1.0f },
	};
	CoronaPromoteParams p{};
	p.anchorWorld[0] = 100.0f; p.anchorWorld[1] = 200.0f; p.anchorWorld[2] = 12.5f;
	p.anchorScreenX  = sx;
	p.anchorScreenY  = sy;
	p.invScaleX      = 0.025f; // 40px -> 1.0m
	p.invScaleY      = 0.020f; // 30px -> 0.6m
	p.motionId       = 42u;

	PromotedCoronaVert outV[12]{};
	uint32_t outI[12]{};
	uint32_t vCnt = 0u, iCnt = 0u;
	assert(PromoteCoronaRhwVertsToBillboard(6u, 2u, fan, p, 100u, outV, vCnt, outI, iCnt));
	assert(vCnt == 4u && iCnt == 6u);
	assert(outI[0] == 100u && outI[1] == 101u && outI[2] == 102u);
	assert(outI[3] == 100u && outI[4] == 102u && outI[5] == 103u);

	const float expectDx[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
	const float expectDy[4] = { -0.6f, -0.6f, 0.6f, 0.6f };
	for (uint32_t k = 0u; k < 4u; ++k) {
		assert(outV[k].posW[0] == 100.0f && outV[k].posW[1] == 200.0f && outV[k].posW[2] == 12.5f);
		assert(outV[k].bgra == 0xFFE0F0FFu);
		assert(outV[k].motionId == 42u);
		uint32_t pk = 0u;
		memcpy(&pk, &outV[k].zBias, 4u);
		const float dx = HalfToFloat(static_cast<uint16_t>(pk & 0xFFFFu));
		const float dy = HalfToFloat(static_cast<uint16_t>(pk >> 16u));
		assert(fabsf(dx - expectDx[k]) < 0.01f);
		assert(fabsf(dy - expectDy[k]) < 0.01f);
	}

	// 2. TRIANGLESTRIP winding check.
	assert(PromoteCoronaRhwVertsToBillboard(5u, 2u, fan, p, 10u, outV, vCnt, outI, iCnt));
	assert(vCnt == 4u && iCnt == 6u);
	assert(outI[0] == 10u && outI[1] == 11u && outI[2] == 12u);
	assert(outI[3] == 11u && outI[4] == 13u && outI[5] == 12u);

	// 3. Fullscreen flash/glare (>60m world radius) must be rejected so it stays 2D.
	RhwCoronaVert28 huge[4] = { fan[0], fan[1], fan[2], fan[3] };
	huge[1].x = sx + 5000.0f;
	assert(!PromoteCoronaRhwVertsToBillboard(6u, 2u, huge, p, 0u, outV, vCnt, outI, iCnt));

	// 4. Invalid rhw <= 0 or NaN must be rejected.
	RhwCoronaVert28 bad[4] = { fan[0], fan[1], fan[2], fan[3] };
	bad[2].rhw = 0.0f;
	assert(!PromoteCoronaRhwVertsToBillboard(6u, 2u, bad, p, 0u, outV, vCnt, outI, iCnt));

	// 5. Zero-RGB additive detection.
	RhwCoronaVert28 black[4] = { fan[0], fan[1], fan[2], fan[3] };
	for (auto &v : black) v.bgra = 0xFF000000u;
	assert(!HasNonZeroCoronaRgb(black, 4u));
	black[2].bgra = 0xFF000001u;
	assert(HasNonZeroCoronaRgb(black, 4u));

	puts("PASS: corona_quad_promote");
	return 0;
}
