// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "rw_quat_math.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

namespace mc::retained {

// RenderWare 2D corona vertex layout (FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, 28 bytes).
struct RhwCoronaVert28 {
	float    x, y, z, rhw;
	uint32_t bgra;
	float    u, v;
};
static_assert(sizeof(RhwCoronaVert28) == 28u, "RhwCoronaVert28 must be 28 bytes");

struct PromotedCoronaVert {
	float    posW[3];
	uint32_t bgra;
	float    u, v;
	float    zBias;
	uint32_t motionId;
};
static_assert(sizeof(PromotedCoronaVert) == 32u, "PromotedCoronaVert must match WorldIm3DVertex");

struct CoronaPromoteParams {
	float    anchorWorld[3];
	float    anchorScreenX;
	float    anchorScreenY;
	float    invScaleX; // world units per screen pixel in X (useZ / pxX)
	float    invScaleY; // world units per screen pixel in Y (useZ / pxY)
	uint32_t motionId;
	float    maxWorldRadius = 60.0f;
};

inline uint32_t CoronaVertCountForPrim(uint32_t primType, uint32_t primCount) noexcept
{
	if (primCount == 0u || primCount > 4u) return 0u;
	if (primType == 4u) return primCount * 3u; // D3DPT_TRIANGLELIST
	if (primType == 5u || primType == 6u) return primCount + 2u; // TRIANGLESTRIP / TRIANGLEFAN
	return 0u;
}

inline bool HasNonZeroCoronaRgb(const RhwCoronaVert28 *verts, uint32_t vertCount) noexcept
{
	if (!verts) return false;
	for (uint32_t i = 0u; i < vertCount; ++i) {
		if ((verts[i].bgra & 0x00FFFFFFu) != 0u) return true;
	}
	return false;
}

// Promote a 2D RHW=1 corona draw emitted by an external corona hook (e.g. ImVehFt / SilentPatch)
// into camera-facing 3D billboard vertices anchored at the corona's exact 3D world position + motionId.
// Returns false on invalid geometry or fullscreen glare quads so callers can fall back to 2D passthrough.
inline bool PromoteCoronaRhwVertsToBillboard(uint32_t primType, uint32_t primCount,
                                             const RhwCoronaVert28 *src,
                                             const CoronaPromoteParams &p,
                                             uint32_t baseVertex,
                                             PromotedCoronaVert *outVerts, uint32_t &outVertCount,
                                             uint32_t *outIndices, uint32_t &outIndexCount) noexcept
{
	outVertCount  = 0u;
	outIndexCount = 0u;
	const uint32_t vCnt = CoronaVertCountForPrim(primType, primCount);
	if (vCnt < 3u || vCnt > 12u || !src || !outVerts || !outIndices) return false;
	if (!isfinite(p.anchorWorld[0]) || !isfinite(p.anchorWorld[1]) || !isfinite(p.anchorWorld[2]) ||
	    !isfinite(p.anchorScreenX) || !isfinite(p.anchorScreenY) ||
	    !(p.invScaleX > 0.0f) || !(p.invScaleY > 0.0f) || !isfinite(p.invScaleX) || !isfinite(p.invScaleY)) {
		return false;
	}

	for (uint32_t i = 0u; i < vCnt; ++i) {
		const RhwCoronaVert28 &s = src[i];
		if (!isfinite(s.x) || !isfinite(s.y) || !isfinite(s.z) || !isfinite(s.rhw) || !(s.rhw > 0.0f) ||
		    !isfinite(s.u) || !isfinite(s.v)) {
			return false;
		}
		const float dx = (s.x - p.anchorScreenX) * p.invScaleX;
		const float dy = (s.y - p.anchorScreenY) * p.invScaleY;
		if (!isfinite(dx) || !isfinite(dy) || fabsf(dx) > p.maxWorldRadius || fabsf(dy) > p.maxWorldRadius)
			return false;
		const uint32_t pk = static_cast<uint32_t>(FloatToHalf(dx)) | (static_cast<uint32_t>(FloatToHalf(dy)) << 16u);
		PromotedCoronaVert &d = outVerts[i];
		d.posW[0]  = p.anchorWorld[0];
		d.posW[1]  = p.anchorWorld[1];
		d.posW[2]  = p.anchorWorld[2];
		d.bgra     = s.bgra;
		d.u        = s.u;
		d.v        = s.v;
		memcpy(&d.zBias, &pk, 4u);
		d.motionId = p.motionId;
	}

	for (uint32_t t = 0u; t < primCount; ++t) {
		if (primType == 4u) { // D3DPT_TRIANGLELIST
			outIndices[t * 3u + 0u] = baseVertex + t * 3u + 0u;
			outIndices[t * 3u + 1u] = baseVertex + t * 3u + 1u;
			outIndices[t * 3u + 2u] = baseVertex + t * 3u + 2u;
		} else if (primType == 5u) { // D3DPT_TRIANGLESTRIP
			const bool odd = (t & 1u) != 0u;
			outIndices[t * 3u + 0u] = baseVertex + t;
			outIndices[t * 3u + 1u] = baseVertex + t + (odd ? 2u : 1u);
			outIndices[t * 3u + 2u] = baseVertex + t + (odd ? 1u : 2u);
		} else { // D3DPT_TRIANGLEFAN
			outIndices[t * 3u + 0u] = baseVertex + 0u;
			outIndices[t * 3u + 1u] = baseVertex + t + 1u;
			outIndices[t * 3u + 2u] = baseVertex + t + 2u;
		}
	}
	outVertCount  = vCnt;
	outIndexCount = primCount * 3u;
	return true;
}

} // namespace mc::retained
