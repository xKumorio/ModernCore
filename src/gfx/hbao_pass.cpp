// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "hbao_pass.h"
#include "d3d11_shaders.h"
#include "shader_cache.h"
#include "../core/log.h"

#include <algorithm>
#include <math.h>
#include <string.h>
#include <vector>

namespace mc::gfx {

namespace {

struct alignas(16) HbaoCb {
	float    invProjXY[2];    // |proj._34 / (proj._11 * projScale)|, |proj._34 / (proj._22 * projScale)|
	float    projOffsetXY[2]; // proj._31 / proj._34, proj._32 / proj._34
	float    revZParams[2];   // x = -proj._43 / |proj._34| (double), y = proj._33 / proj._34 - 1.0 (double)
	float    aoSize[2];       // aoW, aoH
	float    invAoSize[2];    // 1/aoW, 1/aoH
	float    fullSize[2];     // rtW, rtH
	float    invFullSize[2];  // 1/rtW, 1/rtH
	uint32_t fullSizeU[2];    // rtW, rtH
	uint32_t aoSizeU[2];      // aoW, aoH
	float    radiusMeters;    // world-space GTAO radius (1.45m Med / 1.75m High)
	float    aoPower;         // occlusion contrast exponent (1.30 Med / 1.50 High)
	float    aoFloor;         // minimum sRGB multiplier (0.28 Med / 0.20 High)
	float    maxRadFrac;      // max screen height fraction (0.095 Med / 0.125 High)
	float    fadeStart;       // distance/fog fade start (m)
	float    fadeEnd;         // distance/fog fade end (m)
	float    isHalfRes;       // 1.0 when aoW < rtW
	float    pad0[3];         // 112 bytes total (16-byte aligned)
};
static_assert(sizeof(HbaoCb) == 112);

#if !defined(MC_HAS_PRECOMPILED_SHADERS)
static const char kHbaoHlsl[] = R"HLSL(
cbuffer HbaoCb : register(b0) {
	float2 invProjXY;
	float2 projOffsetXY;
	float2 revZParams;
	float2 aoSize;
	float2 invAoSize;
	float2 fullSize;
	float2 invFullSize;
	uint2  fullSizeU;
	uint2  aoSizeU;
	float  radiusMeters;
	float  aoPower;
	float  aoFloor;
	float  maxRadFrac;
	float  fadeStart;
	float  fadeEnd;
	float  isHalfRes;
	float3 pad0;
};

Texture2D<float>           gDepth      : register(t0);
Texture2D<float>           gLinZ       : register(t1);

RWTexture2D<float>         uLinZ0      : register(u0);
RWTexture2D<float>         uLinZ1      : register(u1);
RWTexture2D<float>         uLinZ2      : register(u2);
RWTexture2D<float>         uLinZ3      : register(u3);
RWTexture2D<unorm float2>  uAoOut      : register(u0);

// Clamped strictly to <= 10000.0 so downstream filters never encounter +INF or NaN on sky/farZ edges.
float RevZToViewZ(float revZ) {
	if (!(revZ > 1e-6)) return 10000.0;
	return min(revZParams.x / max(revZ + revZParams.y, 1e-6), 10000.0);
}

// Harmonic edge-aware 2x2 depth filter: exact plane center depth on tilted roads (1/z is linear on
// 3D planes), and foreground-clustered across silhouettes so sky/background never creates mid-air ghosts.
float DepthMipFilter(float z0, float z1, float z2, float z3) {
	float lo0 = min(z0, z1), hi0 = max(z0, z1);
	float lo1 = min(z2, z3), hi1 = max(z2, z3);
	float zMin = min(lo0, lo1);
	if (zMin >= 9999.0) return 10000.0;
	float zMax = max(hi0, hi1);
	if ((zMax - zMin) <= max(zMin * 0.18, 0.15)) {
		float iz = 1.0 / max(z0, 0.05) + 1.0 / max(z1, 0.05) +
		           1.0 / max(z2, 0.05) + 1.0 / max(z3, 0.05);
		return min(4.0 / max(iz, 1e-6), 10000.0);
	}
	return max(max(lo0, lo1), min(hi0, hi1));
}

groupshared float gsPrefilterZ[8][8];

// Pass 1 (Non-MSAA): Linearize full-res depth and build 4-mip harmonic Linear-Z pyramid in 1 dispatch.
[numthreads(8, 8, 1)]
void CsPrefilterDepth(uint3 dtid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID) {
	uint2 base = dtid.xy * 2u;
	uint2 maxP = fullSizeU - 1u;
	uint2 p00 = min(base + uint2(0u, 0u), maxP);
	uint2 p10 = min(base + uint2(1u, 0u), maxP);
	uint2 p01 = min(base + uint2(0u, 1u), maxP);
	uint2 p11 = min(base + uint2(1u, 1u), maxP);

	float z00 = RevZToViewZ(gDepth.Load(int3(p00, 0)).r);
	float z10 = RevZToViewZ(gDepth.Load(int3(p10, 0)).r);
	float z01 = RevZToViewZ(gDepth.Load(int3(p01, 0)).r);
	float z11 = RevZToViewZ(gDepth.Load(int3(p11, 0)).r);

	if (base.x < fullSizeU.x && base.y < fullSizeU.y)             uLinZ0[base]                  = z00;
	if (base.x + 1u < fullSizeU.x && base.y < fullSizeU.y)        uLinZ0[base + uint2(1u, 0u)]  = z10;
	if (base.x < fullSizeU.x && base.y + 1u < fullSizeU.y)        uLinZ0[base + uint2(0u, 1u)]  = z01;
	if (base.x + 1u < fullSizeU.x && base.y + 1u < fullSizeU.y)   uLinZ0[base + uint2(1u, 1u)]  = z11;

	float z1 = DepthMipFilter(z00, z10, z01, z11);
	gsPrefilterZ[gtid.y][gtid.x] = z1;
	uint2 mip1Dim = max(fullSizeU >> 1u, 1u);
	if (dtid.x < mip1Dim.x && dtid.y < mip1Dim.y)
		uLinZ1[dtid.xy] = z1;

	GroupMemoryBarrierWithGroupSync();
	if (((gtid.x | gtid.y) & 1u) == 0u) {
		float z2 = DepthMipFilter(gsPrefilterZ[gtid.y][gtid.x],
		                          gsPrefilterZ[gtid.y][gtid.x + 1u],
		                          gsPrefilterZ[gtid.y + 1u][gtid.x],
		                          gsPrefilterZ[gtid.y + 1u][gtid.x + 1u]);
		gsPrefilterZ[gtid.y][gtid.x] = z2;
		uint2 mip2Dim = max(fullSizeU >> 2u, 1u);
		uint2 c2 = dtid.xy >> 1u;
		if (c2.x < mip2Dim.x && c2.y < mip2Dim.y)
			uLinZ2[c2] = z2;
	}

	GroupMemoryBarrierWithGroupSync();
	if (((gtid.x | gtid.y) & 3u) == 0u) {
		float z3 = DepthMipFilter(gsPrefilterZ[gtid.y][gtid.x],
		                          gsPrefilterZ[gtid.y][gtid.x + 2u],
		                          gsPrefilterZ[gtid.y + 2u][gtid.x],
		                          gsPrefilterZ[gtid.y + 2u][gtid.x + 2u]);
		uint2 mip3Dim = max(fullSizeU >> 3u, 1u);
		uint2 c3 = dtid.xy >> 2u;
		if (c3.x < mip3Dim.x && c3.y < mip3Dim.y)
			uLinZ3[c3] = z3;
	}
}

float FastAcos(float x) {
	float ax = abs(clamp(x, -1.0, 1.0));
	float res = -0.156583 * ax + 1.5707963267948966;
	res *= sqrt(max(0.0, 1.0 - ax));
	return (x >= 0.0) ? res : (3.14159265 - res);
}

// Jimenez GTAO analytic cosine-weighted horizon arc integral (valid for hNeg <= 0 <= hPos).
float IntegrateArc(float h, float n, float cosN, float sinN) {
	return 0.25 * (-cos(2.0 * h - n) + cosN + 2.0 * h * sinN);
}

float PackEdges(float4 e) {
	uint4 q = uint4(round(saturate(e) * 3.0));
	uint packed = (q.x << 6u) | (q.y << 4u) | (q.z << 2u) | q.w;
	return float(packed) * (1.0 / 255.0);
}

float4 UnpackEdges(float packedUnorm) {
	uint p = uint(round(packedUnorm * 255.0));
	return float4((p >> 6u) & 3u, (p >> 4u) & 3u, (p >> 2u) & 3u, p & 3u) * (1.0 / 3.0);
}

float EvalHorizonSample(float2 uv, uint2 mipDimU, float mipScaleF, uint mip,
                        float2 uvToRayScale, float2 uvToRayBias, float3 pC, float3 nC, float3 V,
                        float radiusSq, float invFalloffSpan, float invThickSpan,
                        float initCos, float curMaxCos) {
	if (uv.x <= 0.0 || uv.x >= 1.0 || uv.y <= 0.0 || uv.y >= 1.0) return curMaxCos;
	int2 tex = min(int2(uv * fullSize) >> mip, int2(mipDimU) - int2(1, 1));
	float zS = gLinZ.Load(int3(tex, int(mip))).r;
	if (zS >= fadeEnd) return curMaxCos;
	float2 uvSnap = ((float2(tex) + 0.5) * mipScaleF) * invFullSize;
	float3 v = float3((uvSnap * uvToRayScale + uvToRayBias) * zS, zS) - pC;
	float d2 = dot(v, v);
	if (d2 <= 1e-4 || d2 >= radiusSq) return curMaxCos;
	float invD = rsqrt(d2);
	float d = d2 * invD;
	// Exact 3D tangent-plane test: eliminates texel-snap slice-mismatch self-occlusion on grazing flat planes.
	if (dot(v, nC) <= d * 0.045) return curMaxCos;
	float falloff = saturate((radiusMeters - d) * invFalloffSpan);
	falloff *= falloff;
	float fgDelta = max(0.0, pC.z - zS);
	float thickAtten = 1.0 - 0.85 * saturate((fgDelta - radiusMeters * 0.60) * invThickSpan);
	float rawCos = dot(v, V) * invD;
	return max(curMaxCos, lerp(initCos, rawCos, falloff * thickAtten));
}

void ComputeGtaoCs(uint2 aoPx, int numSlices, int numSteps) {
	if (aoPx.x >= aoSizeU.x || aoPx.y >= aoSizeU.y) return;

	int2 maxFull = int2(fullSizeU) - int2(1, 1);
	int2 fPx = (isHalfRes > 0.5) ? min(int2(aoPx) * 2, maxFull) : int2(aoPx);
	float zC = gLinZ.Load(int3(fPx, 0)).r;
	if (zC <= 0.15 || zC >= fadeEnd) {
		uAoOut[aoPx] = float2(1.0, 0.0);
		return;
	}

	float2 uvToRayScale = float2(2.0, -2.0) * invProjXY;
	float2 uvToRayBias  = (float2(-1.0, 1.0) - projOffsetXY) * invProjXY;
	float2 cUv = (float2(fPx) + 0.5) * invFullSize;
	float3 pC = float3((cUv * uvToRayScale + uvToRayBias) * zC, zC);

	// 2nd-order inverse-depth (1/z) normal reconstruction from full-res R32_FLOAT Linear-Z:
	// exact central difference on flat/smooth planes, closer one-sided tangent at edges/creases.
	int2 pL = int2(max(fPx.x - 1, 0), fPx.y);
	int2 pR = int2(min(fPx.x + 1, maxFull.x), fPx.y);
	int2 pU = int2(fPx.x, max(fPx.y - 1, 0));
	int2 pD = int2(fPx.x, min(fPx.y + 1, maxFull.y));
	float zL = gLinZ.Load(int3(pL, 0)).r;
	float zR = gLinZ.Load(int3(pR, 0)).r;
	float zU = gLinZ.Load(int3(pU, 0)).r;
	float zD = gLinZ.Load(int3(pD, 0)).r;

	float izC = 1.0 / zC;
	float izL = 1.0 / zL, izR = 1.0 / zR, izU = 1.0 / zU, izD = 1.0 / zD;
	bool validL = (fPx.x > 0);
	bool validR = (fPx.x < maxFull.x);
	bool validU = (fPx.y > 0);
	bool validD = (fPx.y < maxFull.y);
	float dIzL = validL ? (izC - izL) : 1e9;
	float dIzR = validR ? (izR - izC) : 1e9;
	float dIzU = validU ? (izC - izU) : 1e9;
	float dIzD = validD ? (izD - izC) : 1e9;

	float curTol = izC * 0.015;
	bool smoothX = validL && validR && abs(dIzR - dIzL) < curTol;
	bool smoothY = validU && validD && abs(dIzD - dIzU) < curTol;
	bool useR = validR && (!validL || abs(dIzR) < abs(dIzL));
	bool useD = validD && (!validU || abs(dIzD) < abs(dIzU));

	float2 uvL = cUv - float2(invFullSize.x, 0.0);
	float2 uvR = cUv + float2(invFullSize.x, 0.0);
	float2 uvU = cUv - float2(0.0, invFullSize.y);
	float2 uvD = cUv + float2(0.0, invFullSize.y);
	float3 pPosL = float3((uvL * uvToRayScale + uvToRayBias) * zL, zL);
	float3 pPosR = float3((uvR * uvToRayScale + uvToRayBias) * zR, zR);
	float3 pPosU = float3((uvU * uvToRayScale + uvToRayBias) * zU, zU);
	float3 pPosD = float3((uvD * uvToRayScale + uvToRayBias) * zD, zD);

	float3 dX = smoothX ? (pPosR - pPosL) : (useR ? (pPosR - pC) : (pC - pPosL));
	float3 dY = smoothY ? (pPosD - pPosU) : (useD ? (pPosD - pC) : (pC - pPosU));
	float nScale = fullSize.y / max(zC, 0.1);
	float3 nC = cross(dX * nScale, dY * nScale);
	float nLenSq = dot(nC, nC);
	nC = (nLenSq > 1e-12) ? (nC * rsqrt(nLenSq)) : float3(0.0, 0.0, -1.0);
	float3 V = normalize(-pC);
	if (dot(nC, V) < 0.0) nC = -nC;

	// Geodesic edge connectivity weights between adjacent AO pixels in linear 1/z space.
	float ezL = (isHalfRes > 0.5) ? gLinZ.Load(int3(max(fPx.x - 2, 0), fPx.y, 0)).r : zL;
	float ezR = (isHalfRes > 0.5) ? gLinZ.Load(int3(min(fPx.x + 2, maxFull.x), fPx.y, 0)).r : zR;
	float ezU = (isHalfRes > 0.5) ? gLinZ.Load(int3(fPx.x, max(fPx.y - 2, 0), 0)).r : zU;
	float ezD = (isHalfRes > 0.5) ? gLinZ.Load(int3(fPx.x, min(fPx.y + 2, maxFull.y), 0)).r : zD;
	float eIzL = 1.0 / ezL, eIzR = 1.0 / ezR, eIzU = 1.0 / ezU, eIzD = 1.0 / ezD;
	float slopeX = (abs(eIzR - izC) < abs(izC - eIzL)) ? (eIzR - izC) : (izC - eIzL);
	float slopeY = (abs(eIzD - izC) < abs(izC - eIzU)) ? (eIzD - izC) : (izC - eIzU);
	float invEdgeTol = 1.0 / max(izC * 0.032, 1e-5);
	float4 edges;
	edges.x = (aoPx.x > 0u && ezL < fadeEnd) ? saturate(1.25 - abs((izC - slopeX) - eIzL) * invEdgeTol) : 0.0;
	edges.y = (aoPx.x + 1u < aoSizeU.x && ezR < fadeEnd) ? saturate(1.25 - abs((izC + slopeX) - eIzR) * invEdgeTol) : 0.0;
	edges.z = (aoPx.y > 0u && ezU < fadeEnd) ? saturate(1.25 - abs((izC - slopeY) - eIzU) * invEdgeTol) : 0.0;
	edges.w = (aoPx.y + 1u < aoSizeU.y && ezD < fadeEnd) ? saturate(1.25 - abs((izC + slopeY) - eIzD) * invEdgeTol) : 0.0;

	// 4x4 stratified spatial rotation + decorrelated step jitter (all 16 phases unique per 4x4 block ->
	// 5x5 LDS denoiser integrates all 16 phases cleanly with zero stipple and zero temporal flicker).
	uint2 p4 = aoPx & 3u;
	uint idx4 = (((p4.x & 1u) ^ (p4.y & 1u)) << 3u) | ((p4.y & 1u) << 2u) |
	            ((((p4.x >> 1u) & 1u) ^ ((p4.y >> 1u) & 1u)) << 1u) | ((p4.y >> 1u) & 1u);
	float rotFrac = (float(idx4) + 0.5) * (1.0 / 16.0);
	float stepJit = frac(rotFrac * 0.61803398875 + float((p4.x * 3u + p4.y * 5u) & 15u) * (1.0 / 16.0));
	float dPhi = 3.14159265 / float(numSlices);
	float phi0 = rotFrac * dPhi;

	float radPxY = (radiusMeters * 0.5 * fullSize.y) / (zC * invProjXY.y);
	float radPxX = (radiusMeters * 0.5 * fullSize.x) / (zC * invProjXY.x);
	float radScale = min(1.0, (fullSize.y * maxRadFrac) / max(radPxY, 1e-4));
	float minScale = max(1.0, 3.0 / max(min(radPxX, radPxY), 1e-4));
	radPxX = radPxX * radScale * minScale;
	radPxY = radPxY * radScale * minScale;
	float radPx = max(radPxX, radPxY);
	float2 radUv = float2(radPxX, radPxY) * invFullSize;
	float minFrac = max(1.25 / max(min(radPxX, radPxY), 3.0), 0.04);

	float radiusSq       = radiusMeters * radiusMeters;
	float falloffStart   = radiusMeters * 0.20;
	float invFalloffSpan = 1.0 / max(radiusMeters - falloffStart, 1e-4);
	float invThickSpan   = 1.0 / max(radiusMeters * 0.65, 1e-4);
	float visSum = 0.0;
	float wSum   = 0.0;

	float cosStep = cos(dPhi);
	float sinStep = sin(dPhi);
	float2 dirPx = float2(cos(phi0), sin(phi0));

	[unroll]
	for (int sl = 0; sl < numSlices; ++sl) {
		float2 dirUv = dirPx * radUv;

		float3 sliceDir = float3(dirUv * uvToRayScale, 0.0);
		float3 orthoDir = normalize(sliceDir - dot(sliceDir, V) * V);
		float3 axis     = normalize(cross(orthoDir, V));
		float3 projN    = nC - axis * dot(nC, axis);
		float  projNLen = max(length(projN), 1e-4);
		float  cosN     = clamp(dot(projN, V) / projNLen, 0.0, 1.0);
		float  signN    = (dot(orthoDir, projN) >= 0.0) ? 1.0 : -1.0;
		float  nAngle   = signN * FastAcos(cosN);
		float  sinN     = sin(nAngle);

		static const float kHalfPi = 1.5707963267948966;
		float hNegMin    = clamp(nAngle - (kHalfPi - 0.045), -kHalfPi, 0.0);
		float hPosMax    = clamp(nAngle + (kHalfPi - 0.045),  0.0, kHalfPi);
		float initCosPos = cos(hPosMax);
		float initCosNeg = cos(-hNegMin);
		float maxCosPos  = initCosPos;
		float maxCosNeg  = initCosNeg;

		[unroll]
		for (int s = 0; s < numSteps; ++s) {
			float t = (float(s) + 0.15 + stepJit * 0.75) / float(numSteps);
			float fracS = lerp(minFrac, 1.0, t * t);
			float stepPx = fracS * radPx;
			uint mip = uint(clamp(int(log2(max(stepPx, 1.0))) - 1, 0, 3));
			uint2 mipDimU = max(fullSizeU >> mip, 1u);
			float mipScaleF = float(1u << mip);
			float2 offUv = dirUv * fracS;

			maxCosPos = EvalHorizonSample(cUv + offUv, mipDimU, mipScaleF, mip,
			                              uvToRayScale, uvToRayBias, pC, nC, V, radiusSq,
			                              invFalloffSpan, invThickSpan, initCosPos, maxCosPos);
			maxCosNeg = EvalHorizonSample(cUv - offUv, mipDimU, mipScaleF, mip,
			                              uvToRayScale, uvToRayBias, pC, nC, V, radiusSq,
			                              invFalloffSpan, invThickSpan, initCosNeg, maxCosNeg);
		}

		float hNeg = max(-FastAcos(maxCosNeg), hNegMin);
		float hPos = min( FastAcos(maxCosPos), hPosMax);

		float visSlice   = IntegrateArc(hNeg, nAngle, cosN, sinN) + IntegrateArc(hPos, nAngle, cosN, sinN);
		float unoccSlice = max(IntegrateArc(hNegMin, nAngle, cosN, sinN) + IntegrateArc(hPosMax, nAngle, cosN, sinN), 1e-4);
		visSum += projNLen * saturate(visSlice / unoccSlice);
		wSum   += projNLen;

		dirPx = float2(dirPx.x * cosStep - dirPx.y * sinStep, dirPx.x * sinStep + dirPx.y * cosStep);
	}

	float vis = saturate(visSum / max(wSum, 1e-4));
	float nearFade = saturate((zC - 0.30) * 3.0);
	float distFade = saturate((fadeEnd - zC) / max(fadeEnd - fadeStart, 1.0)) * nearFade;
	// Direct sRGB-calibrated occlusion curve: 1.00 on flat planes, natural ~0.55-0.65 in 90-deg corners,
	// ~0.34-0.42 in deep crevices without crushing bright snow or dark geometry to flat black.
	float shaped = lerp(aoFloor, 1.0, pow(vis, aoPower));
	float ao = lerp(1.0, shaped, distFade);
	uAoOut[aoPx] = float2(ao, PackEdges(edges));
}

[numthreads(8, 8, 1)]
void CsGtao(uint3 dtid : SV_DispatchThreadID) {
	ComputeGtaoCs(dtid.xy, 3, 3);
}
)HLSL";

static const char kHbaoPostHlsl[] = R"HLSL(
cbuffer HbaoCb : register(b0) {
	float2 invProjXY; float2 projOffsetXY; float2 revZParams;
	float2 aoSize; float2 invAoSize; float2 fullSize; float2 invFullSize;
	uint2  fullSizeU; uint2 aoSizeU;
	float radiusMeters; float aoPower; float aoFloor; float maxRadFrac;
	float fadeStart; float fadeEnd; float isHalfRes; float3 pad0;
};

Texture2D<float>          gLinZ       : register(t1);
Texture2D<float2>         gAoEdges    : register(t2);
Texture2D<float>          gAoDenoised : register(t3);
RWTexture2D<unorm float>  uAoDenoised : register(u0);

struct VsOut {
	float4 pos : SV_Position;
	float2 uv  : TEXCOORD0;
};

VsOut VsFull(uint id : SV_VertexID) {
	VsOut o;
	o.uv  = float2((id << 1) & 2, id & 2);
	o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	return o;
}

float4 UnpackEdges(float packedUnorm) {
	uint p = uint(round(packedUnorm * 255.0));
	return float4((p >> 6u) & 3u, (p >> 4u) & 3u, (p >> 2u) & 3u, p & 3u) * (1.0 / 3.0);
}

groupshared float  gsAo[12][12];
groupshared float4 gsEdge[12][12];

// Pass 3: Single-pass 5x5 (21-tap circular) geodesic edge-stopping spatial denoise in LDS.
// Replaces both H and V blur passes while blocking shadow leakage across 1px silhouettes and sky.
[numthreads(8, 8, 1)]
void CsDenoise(uint3 dtid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID, uint3 gid : SV_GroupID) {
	int2 tileOrigin = int2(gid.xy) * 8 - int2(2, 2);
	int2 maxAo = int2(aoSizeU) - int2(1, 1);
	uint flatId = gtid.y * 8u + gtid.x;

	uint idx0 = flatId;
	uint ly0 = idx0 / 12u, lx0 = idx0 - ly0 * 12u;
	float2 v0 = gAoEdges.Load(int3(clamp(tileOrigin + int2(lx0, ly0), int2(0, 0), maxAo), 0));
	gsAo[ly0][lx0]   = v0.x;
	gsEdge[ly0][lx0] = UnpackEdges(v0.y);

	uint idx1 = flatId + 64u;
	uint ly1 = idx1 / 12u, lx1 = idx1 - ly1 * 12u;
	float2 v1 = gAoEdges.Load(int3(clamp(tileOrigin + int2(lx1, ly1), int2(0, 0), maxAo), 0));
	gsAo[ly1][lx1]   = v1.x;
	gsEdge[ly1][lx1] = UnpackEdges(v1.y);

	uint idx2 = flatId + 128u;
	if (idx2 < 144u) {
		uint ly2 = idx2 / 12u, lx2 = idx2 - ly2 * 12u;
		float2 v2 = gAoEdges.Load(int3(clamp(tileOrigin + int2(lx2, ly2), int2(0, 0), maxAo), 0));
		gsAo[ly2][lx2]   = v2.x;
		gsEdge[ly2][lx2] = UnpackEdges(v2.y);
	}
	GroupMemoryBarrierWithGroupSync();

	if (dtid.x >= aoSizeU.x || dtid.y >= aoSizeU.y) return;

	uint cx = gtid.x + 2u, cy = gtid.y + 2u;
	float  aoC = gsAo[cy][cx];
	float4 eC  = gsEdge[cy][cx];
	if (eC.x + eC.y + eC.z + eC.w <= 1e-4) {
		uAoDenoised[dtid.xy] = aoC;
		return;
	}

	float4 eL = gsEdge[cy][cx - 1u];
	float4 eR = gsEdge[cy][cx + 1u];
	float4 eU = gsEdge[cy - 1u][cx];
	float4 eD = gsEdge[cy + 1u][cx];

	// Symmetrical 1-hop cardinal connectivity.
	float cL = min(eC.x, eL.y);
	float cR = min(eC.y, eR.x);
	float cU = min(eC.z, eU.w);
	float cD = min(eC.w, eD.z);

	// 1-hop diagonal connectivity (max of the two 2-step L-paths).
	float4 eUL = gsEdge[cy - 1u][cx - 1u];
	float4 eUR = gsEdge[cy - 1u][cx + 1u];
	float4 eDL = gsEdge[cy + 1u][cx - 1u];
	float4 eDR = gsEdge[cy + 1u][cx + 1u];
	float cUL = max(cU * min(eU.x, eUL.y), cL * min(eL.z, eUL.w));
	float cUR = max(cU * min(eU.y, eUR.x), cR * min(eR.z, eUR.w));
	float cDL = max(cD * min(eD.x, eDL.y), cL * min(eL.w, eDL.z));
	float cDR = max(cD * min(eD.y, eDR.x), cR * min(eR.w, eDR.z));

	// 2-hop cardinal & knight-move connectivity (geodesic edge chain).
	float cL2  = cL  * min(eL.x,  gsEdge[cy][cx - 2u].y);
	float cR2  = cR  * min(eR.y,  gsEdge[cy][cx + 2u].x);
	float cU2  = cU  * min(eU.z,  gsEdge[cy - 2u][cx].w);
	float cD2  = cD  * min(eD.w,  gsEdge[cy + 2u][cx].z);
	float cU2L = cUL * min(eUL.z, gsEdge[cy - 2u][cx - 1u].w);
	float cU2R = cUR * min(eUR.z, gsEdge[cy - 2u][cx + 1u].w);
	float cD2L = cDL * min(eDL.w, gsEdge[cy + 2u][cx - 1u].z);
	float cD2R = cDR * min(eDR.w, gsEdge[cy + 2u][cx + 1u].z);
	float cL2U = cUL * min(eUL.x, gsEdge[cy - 1u][cx - 2u].y);
	float cR2U = cUR * min(eUR.y, gsEdge[cy - 1u][cx + 2u].x);
	float cL2D = cDL * min(eDL.x, gsEdge[cy + 1u][cx - 2u].y);
	float cR2D = cDR * min(eDR.y, gsEdge[cy + 1u][cx + 2u].x);

	static const float kW1 = 0.76, kWD = 0.58, kW2 = 0.33, kWK = 0.25;
	float sum = aoC;
	float w   = 1.0;

	float wL = kW1 * cL, wR = kW1 * cR, wU = kW1 * cU, wD = kW1 * cD;
	sum += gsAo[cy][cx - 1u] * wL + gsAo[cy][cx + 1u] * wR + gsAo[cy - 1u][cx] * wU + gsAo[cy + 1u][cx] * wD;
	w   += wL + wR + wU + wD;

	float wUL = kWD * cUL, wUR = kWD * cUR, wDL = kWD * cDL, wDR = kWD * cDR;
	sum += gsAo[cy - 1u][cx - 1u] * wUL + gsAo[cy - 1u][cx + 1u] * wUR + gsAo[cy + 1u][cx - 1u] * wDL + gsAo[cy + 1u][cx + 1u] * wDR;
	w   += wUL + wUR + wDL + wDR;

	float wL2 = kW2 * cL2, wR2 = kW2 * cR2, wU2 = kW2 * cU2, wD2 = kW2 * cD2;
	sum += gsAo[cy][cx - 2u] * wL2 + gsAo[cy][cx + 2u] * wR2 + gsAo[cy - 2u][cx] * wU2 + gsAo[cy + 2u][cx] * wD2;
	w   += wL2 + wR2 + wU2 + wD2;

	float wU2L = kWK * cU2L, wU2R = kWK * cU2R, wD2L = kWK * cD2L, wD2R = kWK * cD2R;
	float wL2U = kWK * cL2U, wR2U = kWK * cR2U, wL2D = kWK * cL2D, wR2D = kWK * cR2D;
	sum += gsAo[cy - 2u][cx - 1u] * wU2L + gsAo[cy - 2u][cx + 1u] * wU2R +
	       gsAo[cy + 2u][cx - 1u] * wD2L + gsAo[cy + 2u][cx + 1u] * wD2R +
	       gsAo[cy - 1u][cx - 2u] * wL2U + gsAo[cy - 1u][cx + 2u] * wR2U +
	       gsAo[cy + 1u][cx - 2u] * wL2D + gsAo[cy + 1u][cx + 2u] * wR2D;
	w   += wU2L + wU2R + wD2L + wD2R + wL2U + wR2U + wL2D + wR2D;

	uAoDenoised[dtid.xy] = sum / w;
}

// Pass 4: Unified composite for both 1x and MSAA (gLinZ mip 0 is already MSAA-resolved!).
float4 PsApply(VsOut i) : SV_Target {
	int2 px = clamp(int2(i.pos.xy), int2(0, 0), int2(fullSizeU) - int2(1, 1));
	if (isHalfRes < 0.5) {
		float ao = gAoDenoised.Load(int3(px, 0)).r;
		return float4(ao, ao, ao, 1.0);
	}
	float zFull = gLinZ.Load(int3(px, 0)).r;
	if (zFull <= 0.15 || zFull >= fadeEnd) return float4(1.0, 1.0, 1.0, 1.0);

	// Matches CsGtaoMed's exact fPx = min(aoPx * 2, fullSize - 1) lattice.
	float2 f = float2(px) * 0.5;
	int2 b0 = int2(floor(f));
	float2 w = f - float2(b0);
	int2 maxAo = int2(aoSizeU) - int2(1, 1);
	int2 maxFull = int2(fullSizeU) - int2(1, 1);
	int2 p00 = clamp(b0,              int2(0, 0), maxAo);
	int2 p10 = clamp(b0 + int2(1, 0), int2(0, 0), maxAo);
	int2 p01 = clamp(b0 + int2(0, 1), int2(0, 0), maxAo);
	int2 p11 = clamp(b0 + int2(1, 1), int2(0, 0), maxAo);

	float z00 = gLinZ.Load(int3(min(p00 * 2, maxFull), 0)).r;
	float z10 = gLinZ.Load(int3(min(p10 * 2, maxFull), 0)).r;
	float z01 = gLinZ.Load(int3(min(p01 * 2, maxFull), 0)).r;
	float z11 = gLinZ.Load(int3(min(p11 * 2, maxFull), 0)).r;

	float a00 = gAoDenoised.Load(int3(p00, 0)).r;
	float a10 = gAoDenoised.Load(int3(p10, 0)).r;
	float a01 = gAoDenoised.Load(int3(p01, 0)).r;
	float a11 = gAoDenoised.Load(int3(p11, 0)).r;

	float invTol = 1.0 / (0.035 * zFull + 0.04);
	float d00 = abs(z00 - zFull) * invTol;
	float d10 = abs(z10 - zFull) * invTol;
	float d01 = abs(z01 - zFull) * invTol;
	float d11 = abs(z11 - zFull) * invTol;

	float w00 = (1.0 - w.x) * (1.0 - w.y) * exp(-d00 * d00);
	float w10 = (      w.x) * (1.0 - w.y) * exp(-d10 * d10);
	float w01 = (1.0 - w.x) * (      w.y) * exp(-d01 * d01);
	float w11 = (      w.x) * (      w.y) * exp(-d11 * d11);
	float wSum = w00 + w10 + w01 + w11;

	float ao = 1.0;
	if (wSum > 1e-4) {
		ao = (a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11) / wSum;
	} else {
		float bestD = d00; ao = a00;
		if (d10 < bestD) { bestD = d10; ao = a10; }
		if (d01 < bestD) { bestD = d01; ao = a01; }
		if (d11 < bestD) { ao = a11; }
	}
	return float4(ao, ao, ao, 1.0);
}
)HLSL";

static const char kHbaoMsHlsl[] = R"HLSL(
cbuffer HbaoCb : register(b0) {
	float2 invProjXY; float2 projOffsetXY; float2 revZParams;
	float2 aoSize; float2 invAoSize; float2 fullSize; float2 invFullSize;
	uint2  fullSizeU; uint2 aoSizeU;
	float radiusMeters; float aoPower; float aoFloor; float maxRadFrac;
	float fadeStart; float fadeEnd; float isHalfRes; float3 pad0;
};

Texture2DMS<float>  gDepthMs : register(t0);
RWTexture2D<float>  uLinZ0   : register(u0);
RWTexture2D<float>  uLinZ1   : register(u1);
RWTexture2D<float>  uLinZ2   : register(u2);
RWTexture2D<float>  uLinZ3   : register(u3);

float RevZToViewZ(float revZ) {
	if (!(revZ > 1e-6)) return 10000.0;
	return min(revZParams.x / max(revZ + revZParams.y, 1e-6), 10000.0);
}

// Sample subsample 0 for MSAA depth: avoids dilating 1/8-covered foreground silhouettes
// (poles, trees, car edges) into 7/8-sky pixels as dark halos while keeping 8x faster prefilter.
float LoadMsaaViewZ(int2 px) {
	return RevZToViewZ(gDepthMs.Load(px, 0).r);
}

float DepthMipFilter(float z0, float z1, float z2, float z3) {
	float lo0 = min(z0, z1), hi0 = max(z0, z1);
	float lo1 = min(z2, z3), hi1 = max(z2, z3);
	float zMin = min(lo0, lo1);
	if (zMin >= 9999.0) return 10000.0;
	float zMax = max(hi0, hi1);
	if ((zMax - zMin) <= max(zMin * 0.18, 0.15)) {
		float iz = 1.0 / max(z0, 0.05) + 1.0 / max(z1, 0.05) +
		           1.0 / max(z2, 0.05) + 1.0 / max(z3, 0.05);
		return min(4.0 / max(iz, 1e-6), 10000.0);
	}
	return max(max(lo0, lo1), min(hi0, hi1));
}

groupshared float gsPrefilterMsZ[8][8];

[numthreads(8, 8, 1)]
void CsPrefilterDepthMs(uint3 dtid : SV_DispatchThreadID, uint3 gtid : SV_GroupThreadID) {
	uint2 base = dtid.xy * 2u;
	uint2 maxP = fullSizeU - 1u;
	int2 p00 = int2(min(base + uint2(0u, 0u), maxP));
	int2 p10 = int2(min(base + uint2(1u, 0u), maxP));
	int2 p01 = int2(min(base + uint2(0u, 1u), maxP));
	int2 p11 = int2(min(base + uint2(1u, 1u), maxP));

	float z00 = LoadMsaaViewZ(p00);
	float z10 = LoadMsaaViewZ(p10);
	float z01 = LoadMsaaViewZ(p01);
	float z11 = LoadMsaaViewZ(p11);

	if (base.x < fullSizeU.x && base.y < fullSizeU.y)             uLinZ0[base]                  = z00;
	if (base.x + 1u < fullSizeU.x && base.y < fullSizeU.y)        uLinZ0[base + uint2(1u, 0u)]  = z10;
	if (base.x < fullSizeU.x && base.y + 1u < fullSizeU.y)        uLinZ0[base + uint2(0u, 1u)]  = z01;
	if (base.x + 1u < fullSizeU.x && base.y + 1u < fullSizeU.y)   uLinZ0[base + uint2(1u, 1u)]  = z11;

	float z1 = DepthMipFilter(z00, z10, z01, z11);
	gsPrefilterMsZ[gtid.y][gtid.x] = z1;
	uint2 mip1Dim = max(fullSizeU >> 1u, 1u);
	if (dtid.x < mip1Dim.x && dtid.y < mip1Dim.y)
		uLinZ1[dtid.xy] = z1;

	GroupMemoryBarrierWithGroupSync();
	if (((gtid.x | gtid.y) & 1u) == 0u) {
		float z2 = DepthMipFilter(gsPrefilterMsZ[gtid.y][gtid.x],
		                          gsPrefilterMsZ[gtid.y][gtid.x + 1u],
		                          gsPrefilterMsZ[gtid.y + 1u][gtid.x],
		                          gsPrefilterMsZ[gtid.y + 1u][gtid.x + 1u]);
		gsPrefilterMsZ[gtid.y][gtid.x] = z2;
		uint2 mip2Dim = max(fullSizeU >> 2u, 1u);
		uint2 c2 = dtid.xy >> 1u;
		if (c2.x < mip2Dim.x && c2.y < mip2Dim.y)
			uLinZ2[c2] = z2;
	}

	GroupMemoryBarrierWithGroupSync();
	if (((gtid.x | gtid.y) & 3u) == 0u) {
		float z3 = DepthMipFilter(gsPrefilterMsZ[gtid.y][gtid.x],
		                          gsPrefilterMsZ[gtid.y][gtid.x + 2u],
		                          gsPrefilterMsZ[gtid.y + 2u][gtid.x],
		                          gsPrefilterMsZ[gtid.y + 2u][gtid.x + 2u]);
		uint2 mip3Dim = max(fullSizeU >> 3u, 1u);
		uint2 c3 = dtid.xy >> 2u;
		if (c3.x < mip3Dim.x && c3.y < mip3Dim.y)
			uLinZ3[c3] = z3;
	}
}
)HLSL";
#else
static const char kHbaoHlsl[] = "";
static const char kHbaoPostHlsl[] = "";
static const char kHbaoMsHlsl[] = "";
#endif

bool CompileMainVec(const char *entry, const char *target, std::vector<uint8_t> &outBc)
{
	return CompileHlsl(kHbaoHlsl, sizeof(kHbaoHlsl) - 1u, entry, target, outBc, false);
}

bool CompilePostVec(const char *entry, const char *target, std::vector<uint8_t> &outBc)
{
	return CompileHlsl(kHbaoPostHlsl, sizeof(kHbaoPostHlsl) - 1u, entry, target, outBc, false);
}

bool ValidateProjForAo(const D3DMATRIX &proj, float projScale, float &outEffScale, float &outRevA, float &outRevB)
{
	if (!isfinite(projScale) || !(fabsf(projScale) >= 0.05f && fabsf(projScale) <= 100.0f))
		return false;
	const float effScale = (fabsf(projScale - 1.0f) > 1e-4f) ? projScale : 1.0f;
	if (!isfinite(proj._11) || !isfinite(proj._22) || !isfinite(proj._31) || !isfinite(proj._32) ||
	    !isfinite(proj._33) || !isfinite(proj._34) || !isfinite(proj._43))
		return false;
	const float p34 = proj._34;
	if (!(fabsf(p34) > 0.5f && fabsf(p34) < 10.0f))
		return false;
	const float p11 = proj._11 * effScale;
	const float p22 = proj._22 * effScale;
	if (!(fabsf(p11) >= 0.1f && fabsf(p11) < 1e5f && fabsf(p22) >= 0.1f && fabsf(p22) < 1e5f))
		return false;
	const double revA = -static_cast<double>(proj._43) / fabs(static_cast<double>(p34));
	const double revB = (static_cast<double>(proj._33) / static_cast<double>(p34)) - 1.0;
	if (!isfinite(revA) || !isfinite(revB) || !(revA > 1e-5 && revA < 1e7 && revB >= -0.05 && revB < 1e5))
		return false;
	outEffScale = effScale;
	outRevA     = static_cast<float>(revA);
	outRevB     = static_cast<float>(revB);
	return true;
}

void FillHbaoCb(HbaoCb &cb, const D3DMATRIX &proj, float effScale, float revA, float revB,
                uint32_t rtW, uint32_t rtH, uint32_t aoW, uint32_t aoH, bool highQ, float fogEnd)
{
	cb = HbaoCb{};
	const float p34   = proj._34;
	const float p11   = proj._11 * effScale;
	const float p22   = proj._22 * effScale;
	cb.invProjXY[0]    = fabsf(p34 / p11);
	cb.invProjXY[1]    = fabsf(p34 / p22);
	cb.projOffsetXY[0] = proj._31 / p34;
	cb.projOffsetXY[1] = proj._32 / p34;
	cb.revZParams[0]   = revA;
	cb.revZParams[1]   = revB;
	cb.aoSize[0]       = static_cast<float>(aoW);
	cb.aoSize[1]       = static_cast<float>(aoH);
	cb.invAoSize[0]    = 1.0f / static_cast<float>(aoW);
	cb.invAoSize[1]    = 1.0f / static_cast<float>(aoH);
	cb.fullSize[0]     = static_cast<float>(rtW);
	cb.fullSize[1]     = static_cast<float>(rtH);
	cb.invFullSize[0]  = 1.0f / static_cast<float>(rtW);
	cb.invFullSize[1]  = 1.0f / static_cast<float>(rtH);
	cb.fullSizeU[0]    = rtW;
	cb.fullSizeU[1]    = rtH;
	cb.aoSizeU[0]      = aoW;
	cb.aoSizeU[1]      = aoH;
	cb.radiusMeters    = highQ ? 1.45f : 1.25f;
	cb.aoPower         = highQ ? 1.40f : 1.25f;
	cb.aoFloor         = highQ ? 0.28f : 0.34f;
	cb.maxRadFrac      = highQ ? 0.095f : 0.075f;
	const float baseEnd   = highQ ? 150.0f : 130.0f;
	const float baseStart = highQ ? 70.0f  : 55.0f;
	const float safeFog   = isfinite(fogEnd) ? fogEnd : 0.0f;
	const float effEnd    = (safeFog > 15.0f) ? (std::min)(baseEnd, safeFog * 0.85f) : baseEnd;
	cb.fadeEnd         = effEnd;
	cb.fadeStart       = (std::min)(baseStart, effEnd * 0.45f);
	cb.isHalfRes       = highQ ? 0.0f : 1.0f;
}

} // namespace

bool HbaoPass::Init(ID3D11Device *dev)
{
	m_dev = dev;
	return dev != nullptr;
}

void HbaoPass::ReleaseAoTargets()
{
	auto rel = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
	rel(m_aoUavA); rel(m_aoSrvA); rel(m_aoTexA);
	rel(m_aoUavB); rel(m_aoSrvB); rel(m_aoTexB);
	m_aoW = 0;
	m_aoH = 0;
}

void HbaoPass::ReleaseTargets()
{
	auto rel = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
	for (uint32_t m = 0; m < kLinZMips; ++m) rel(m_linZMipUav[m]);
	rel(m_linZFullSrv); rel(m_linZTex);
	m_linZW = 0;
	m_linZH = 0;
	ReleaseAoTargets();
	m_clQuality       = 0;
	m_clRtW           = 0;
	m_clRtH           = 0;
	m_clLastProjScale = -1.0f;
}

void HbaoPass::Shutdown()
{
	ReleaseTargets();
	auto rel = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
	rel(m_rsNoCull); rel(m_dsOff); rel(m_blendMul);
	rel(m_cb);
	rel(m_psApply); rel(m_csDenoise); rel(m_csGtao);
	rel(m_csPrefilterMs); rel(m_csPrefilter); rel(m_vsFull);
	m_shadersOk = false;
	m_shaderErr = false;
	m_dev = nullptr;
}

bool HbaoPass::EnsureShaders()
{
	if (m_shadersOk) return true;
	if (m_shaderErr || !m_dev) return false;

	std::vector<uint8_t> vsB, pfB, pfMsB, gtaoB, dnB, appB;
	const bool ok = CompilePostVec("VsFull",           "vs_5_0", vsB) &&
	                CompileMainVec("CsPrefilterDepth", "cs_5_0", pfB) &&
	                CompileHlsl(kHbaoMsHlsl, sizeof(kHbaoMsHlsl) - 1u, "CsPrefilterDepthMs", "cs_5_0", pfMsB, false) &&
	                CompileMainVec("CsGtao",           "cs_5_0", gtaoB) &&
	                CompilePostVec("CsDenoise",        "cs_5_0", dnB) &&
	                CompilePostVec("PsApply",          "ps_5_0", appB);
	if (ok) {
		ShaderCacheFlush();
		m_dev->CreateVertexShader(vsB.data(),     vsB.size(),   nullptr, &m_vsFull);
		m_dev->CreateComputeShader(pfB.data(),    pfB.size(),   nullptr, &m_csPrefilter);
		m_dev->CreateComputeShader(pfMsB.data(),  pfMsB.size(), nullptr, &m_csPrefilterMs);
		m_dev->CreateComputeShader(gtaoB.data(),  gtaoB.size(), nullptr, &m_csGtao);
		m_dev->CreateComputeShader(dnB.data(),    dnB.size(),   nullptr, &m_csDenoise);
		m_dev->CreatePixelShader(appB.data(),     appB.size(),  nullptr, &m_psApply);
	}

	D3D11_BUFFER_DESC cbd{};
	cbd.ByteWidth      = sizeof(HbaoCb);
	cbd.Usage          = D3D11_USAGE_DYNAMIC;
	cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
	cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	m_dev->CreateBuffer(&cbd, nullptr, &m_cb);

	D3D11_BLEND_DESC bd{};
	bd.RenderTarget[0].BlendEnable           = TRUE;
	bd.RenderTarget[0].SrcBlend              = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].DestBlend             = D3D11_BLEND_SRC_COLOR;
	bd.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ZERO;
	bd.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_ONE;
	bd.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
	bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
	m_dev->CreateBlendState(&bd, &m_blendMul);

	D3D11_DEPTH_STENCIL_DESC dsd{};
	dsd.DepthEnable    = FALSE;
	dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	m_dev->CreateDepthStencilState(&dsd, &m_dsOff);

	D3D11_RASTERIZER_DESC rd{};
	rd.FillMode = D3D11_FILL_SOLID;
	rd.CullMode = D3D11_CULL_NONE;
	m_dev->CreateRasterizerState(&rd, &m_rsNoCull);

	m_shadersOk = (m_vsFull && m_csPrefilter && m_csPrefilterMs && m_csGtao && m_csDenoise && m_psApply &&
	               m_cb && m_blendMul && m_dsOff && m_rsNoCull);
	if (!m_shadersOk) {
		m_shaderErr = true;
		LogError("HbaoPass: initialization failed");
		return false;
	}
	LogInfo("HbaoPass: native D3D11 Compute GTAO (%u-mip harmonic Linear-Z + 5x5 LDS denoise) ready", kLinZMips);
	return true;
}

bool HbaoPass::EnsureTargets(uint32_t rtW, uint32_t rtH, uint32_t aoW, uint32_t aoH)
{
	if (!m_dev || rtW < 128u || rtH < 128u || aoW < 64u || aoH < 64u)
		return false;

	if (!m_linZTex || m_linZW != rtW || m_linZH != rtH) {
		ReleaseTargets();
		D3D11_TEXTURE2D_DESC lzd{};
		lzd.Width      = rtW;
		lzd.Height     = rtH;
		lzd.MipLevels  = kLinZMips;
		lzd.ArraySize  = 1;
		lzd.Format     = DXGI_FORMAT_R32_FLOAT;
		lzd.SampleDesc = { 1, 0 };
		lzd.Usage      = D3D11_USAGE_DEFAULT;
		lzd.BindFlags  = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		if (FAILED(m_dev->CreateTexture2D(&lzd, nullptr, &m_linZTex))) { ReleaseTargets(); return false; }

		D3D11_SHADER_RESOURCE_VIEW_DESC lfs{};
		lfs.Format              = DXGI_FORMAT_R32_FLOAT;
		lfs.ViewDimension       = D3D11_SRV_DIMENSION_TEXTURE2D;
		lfs.Texture2D.MipLevels = kLinZMips;
		if (FAILED(m_dev->CreateShaderResourceView(m_linZTex, &lfs, &m_linZFullSrv))) { ReleaseTargets(); return false; }

		for (uint32_t m = 0; m < kLinZMips; ++m) {
			D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
			ud.Format             = DXGI_FORMAT_R32_FLOAT;
			ud.ViewDimension      = D3D11_UAV_DIMENSION_TEXTURE2D;
			ud.Texture2D.MipSlice = m;
			if (FAILED(m_dev->CreateUnorderedAccessView(m_linZTex, &ud, &m_linZMipUav[m]))) {
				ReleaseTargets();
				return false;
			}
		}
		m_linZW = rtW;
		m_linZH = rtH;
	}

	if (!m_aoTexA || !m_aoTexB || m_aoW != aoW || m_aoH != aoH) {
		ReleaseAoTargets();
		D3D11_TEXTURE2D_DESC tdA{};
		tdA.Width      = aoW;
		tdA.Height     = aoH;
		tdA.MipLevels  = 1;
		tdA.ArraySize  = 1;
		tdA.Format     = DXGI_FORMAT_R8G8_UNORM;
		tdA.SampleDesc = { 1, 0 };
		tdA.Usage      = D3D11_USAGE_DEFAULT;
		tdA.BindFlags  = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

		D3D11_TEXTURE2D_DESC tdB = tdA;
		tdB.Format     = DXGI_FORMAT_R8_UNORM;

		if (FAILED(m_dev->CreateTexture2D(&tdA, nullptr, &m_aoTexA)) ||
		    FAILED(m_dev->CreateShaderResourceView(m_aoTexA, nullptr, &m_aoSrvA)) ||
		    FAILED(m_dev->CreateUnorderedAccessView(m_aoTexA, nullptr, &m_aoUavA)) ||
		    FAILED(m_dev->CreateTexture2D(&tdB, nullptr, &m_aoTexB)) ||
		    FAILED(m_dev->CreateShaderResourceView(m_aoTexB, nullptr, &m_aoSrvB)) ||
		    FAILED(m_dev->CreateUnorderedAccessView(m_aoTexB, nullptr, &m_aoUavB))) {
			ReleaseAoTargets();
			return false;
		}
		m_aoW = aoW;
		m_aoH = aoH;
	}
	return true;
}

void HbaoPass::UpdateReplayClCbs(ID3D11DeviceContext *immCtx, float projScale, bool firstUpload,
                                 uint32_t *outMaps)
{
	if (!immCtx || !m_shadersOk || !m_cb || m_clQuality == 0u || m_clRtW < 128u || m_clRtH < 128u)
		return;
	if (!firstUpload && fabsf(projScale - m_clLastProjScale) < 1e-5f)
		return;

	float effScale = 1.0f, revA = 0.0f, revB = 0.0f;
	if (!ValidateProjForAo(m_clProj, projScale, effScale, revA, revB))
		return;

	const bool highQ   = (m_clQuality >= 2u);
	const uint32_t aoW = highQ ? m_clRtW : (m_clRtW + 1u) / 2u;
	const uint32_t aoH = highQ ? m_clRtH : (m_clRtH + 1u) / 2u;

	D3D11_MAPPED_SUBRESOURCE ms{};
	if (SUCCEEDED(immCtx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
		if (ms.pData) {
			HbaoCb cb{};
			FillHbaoCb(cb, m_clProj, effScale, revA, revB, m_clRtW, m_clRtH, aoW, aoH, highQ, m_clFogEnd);
			memcpy(ms.pData, &cb, sizeof(cb));
		}
		immCtx->Unmap(m_cb, 0);
		if (outMaps) ++(*outMaps);
		m_clLastProjScale = projScale;
	}
}

void HbaoPass::Apply(ID3D11DeviceContext *ctx, ID3D11RenderTargetView *colorRtv,
                     ID3D11DepthStencilView *curDsv, ID3D11ShaderResourceView *depthSrv,
                     const D3DVIEWPORT9 &vp, uint32_t rtW, uint32_t rtH,
                     const D3DMATRIX &proj, float projScale, uint32_t quality, float fogEnd,
                     bool recordingCl, bool *outClUsed, bool *outClAbort, bool dumpDiag)
{
	if (!ctx || !colorRtv || !depthSrv || quality == 0u || rtW < 128u || rtH < 128u)
		return;
	if (vp.X != 0u || vp.Y != 0u || vp.Width != rtW || vp.Height != rtH ||
	    fabsf(vp.MinZ) > 1e-4f || fabsf(vp.MaxZ - 1.0f) > 1e-4f)
		return;

	float effScale = 1.0f, revA = 0.0f, revB = 0.0f;
	if (!ValidateProjForAo(proj, projScale, effScale, revA, revB))
		return;

	const bool highQ   = (quality >= 2u);
	const uint32_t aoW = highQ ? rtW : (rtW + 1u) / 2u;
	const uint32_t aoH = highQ ? rtH : (rtH + 1u) / 2u;

	D3D11_SHADER_RESOURCE_VIEW_DESC dSrvDesc{};
	depthSrv->GetDesc(&dSrvDesc);
	const bool isMsaa = (dSrvDesc.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2DMS);

	if (recordingCl) {
		if (!m_shadersOk || !m_linZTex || m_linZW != rtW || m_linZH != rtH ||
		    !m_aoTexA || !m_aoTexB || m_aoW != aoW || m_aoH != aoH) {
			if (outClAbort) *outClAbort = true;
			return;
		}
		m_clVp            = vp;
		m_clRtW           = rtW;
		m_clRtH           = rtH;
		m_clQuality       = quality;
		m_clProj          = proj;
		m_clFogEnd        = fogEnd;
		m_clLastProjScale = -1.0f;
		if (outClUsed) *outClUsed = true;
	} else {
		if (!EnsureShaders())
			return;
		if (!EnsureTargets(rtW, rtH, aoW, aoH))
			return;
		D3D11_MAPPED_SUBRESOURCE ms{};
		if (SUCCEEDED(ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
			if (ms.pData) {
				HbaoCb cb{};
				FillHbaoCb(cb, proj, effScale, revA, revB, rtW, rtH, aoW, aoH, highQ, fogEnd);
				memcpy(ms.pData, &cb, sizeof(cb));
			}
			ctx->Unmap(m_cb, 0);
		}
	}

	ID3D11ShaderResourceView  *nullSrvs[4] = {};
	ID3D11UnorderedAccessView *nullUavs[4] = {};
	ID3D11Buffer              *nullCb      = nullptr;

	// Unbind RTV/DSV before CS reads depthSrv so D3D11 never hits a DSV/SRV binding hazard.
	ctx->OMSetRenderTargets(0, nullptr, nullptr);
	ctx->CSSetConstantBuffers(0, 1, &m_cb);

	// Pass 1: Linearize full-res depth (with MSAA nearest resolve) + build 4-mip harmonic pyramid in 1 dispatch.
	ctx->CSSetShader(isMsaa ? m_csPrefilterMs : m_csPrefilter, nullptr, 0);
	ctx->CSSetShaderResources(0, 1, &depthSrv);
	ctx->CSSetUnorderedAccessViews(0, kLinZMips, m_linZMipUav, nullptr);
	ctx->Dispatch((rtW + 15u) / 16u, (rtH + 15u) / 16u, 1u);
	ctx->CSSetUnorderedAccessViews(0, kLinZMips, nullUavs, nullptr);
	ctx->CSSetShaderResources(0, 1, nullSrvs);

	// Pass 2: Horizon-based GTAO + packed 4-neighbor geodesic edges -> m_aoTexA (R8G8_UNORM).
	ctx->CSSetShader(m_csGtao, nullptr, 0);
	ctx->CSSetShaderResources(1, 1, &m_linZFullSrv);
	ctx->CSSetUnorderedAccessViews(0, 1, &m_aoUavA, nullptr);
	ctx->Dispatch((aoW + 7u) / 8u, (aoH + 7u) / 8u, 1u);
	ctx->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
	ctx->CSSetShaderResources(1, 1, nullSrvs);

	// Pass 3: Single-pass 5x5 geodesic edge-stopping LDS denoise -> m_aoTexB (R8_UNORM).
	ctx->CSSetShader(m_csDenoise, nullptr, 0);
	ctx->CSSetShaderResources(2, 1, &m_aoSrvA);
	ctx->CSSetUnorderedAccessViews(0, 1, &m_aoUavB, nullptr);
	ctx->Dispatch((aoW + 7u) / 8u, (aoH + 7u) / 8u, 1u);
	ctx->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
	ctx->CSSetShaderResources(2, 1, nullSrvs);
	ctx->CSSetShader(nullptr, nullptr, 0);
	ctx->CSSetConstantBuffers(0, 1, &nullCb);

	if (dumpDiag && !recordingCl && m_dev && m_aoTexB && aoH >= 200u) {
		constexpr uint32_t kStripH = 160u;
		const uint32_t xCol   = aoW / 2u;
		const uint32_t yStart = aoH - kStripH;
		D3D11_TEXTURE2D_DESC stgDesc{};
		stgDesc.Width = 1u; stgDesc.Height = kStripH; stgDesc.MipLevels = 1u; stgDesc.ArraySize = 1u;
		stgDesc.Format = DXGI_FORMAT_R8_UNORM; stgDesc.SampleDesc = { 1, 0 };
		stgDesc.Usage = D3D11_USAGE_STAGING; stgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ID3D11Texture2D *stg = nullptr;
		if (SUCCEEDED(m_dev->CreateTexture2D(&stgDesc, nullptr, &stg)) && stg) {
			D3D11_BOX bx{ xCol, yStart, 0u, xCol + 1u, aoH, 1u };
			ctx->CopySubresourceRegion(stg, 0u, 0u, 0u, 0u, m_aoTexB, 0u, &bx);
			D3D11_MAPPED_SUBRESOURCE ms{};
			if (SUCCEEDED(ctx->Map(stg, 0u, D3D11_MAP_READ, 0u, &ms)) && ms.pData) {
				LogInfo("HBAO_DIAG: q=%u ao=%ux%u p11=%.4f p22=%.4f p33=%.6f p43=%.5f rev=(%.5f,%.6f)",
				        quality, aoW, aoH, proj._11 * effScale, proj._22 * effScale, proj._33, proj._43, revA, revB);
				for (uint32_t r = 0u; r < kStripH; r += 8u) {
					const uint8_t ao8 = static_cast<const uint8_t *>(ms.pData)[r * ms.RowPitch];
					LogInfo("HBAO_ROW y=%u ao=%.3f", yStart + r, static_cast<float>(ao8) / 255.0f);
				}
				ctx->Unmap(stg, 0u);
			}
			stg->Release();
		}
	}

	// Pass 4: Multiply-blend AO onto colorRtv (1-tap for High, 4-tap depth-aware bilateral upsample for Medium).
	const float bf[4] = { 0, 0, 0, 0 };
	D3D11_VIEWPORT vpFull{ 0.0f, 0.0f, static_cast<float>(rtW), static_cast<float>(rtH), 0.0f, 1.0f };
	ctx->IASetInputLayout(nullptr);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ctx->VSSetShader(m_vsFull, nullptr, 0);
	ctx->RSSetState(m_rsNoCull);
	ctx->RSSetViewports(1, &vpFull);
	ctx->OMSetDepthStencilState(m_dsOff, 0);
	ctx->OMSetBlendState(m_blendMul, bf, 0xFFFFFFFFu);
	ctx->OMSetRenderTargets(1, &colorRtv, nullptr);
	ctx->PSSetConstantBuffers(0, 1, &m_cb);
	ctx->PSSetShader(m_psApply, nullptr, 0);
	ID3D11ShaderResourceView *applySrvs[4] = { nullptr, m_linZFullSrv, nullptr, m_aoSrvB };
	ctx->PSSetShaderResources(0, 4, applySrvs);
	ctx->Draw(3, 0);

	// Cleanly unbind SRVs and restore main RTV + DSV + exact caller Reversed-Z viewport.
	ctx->PSSetShaderResources(0, 4, nullSrvs);
	ctx->OMSetRenderTargets(1, &colorRtv, curDsv);
	D3D11_VIEWPORT rvp{
		static_cast<float>(vp.X), static_cast<float>(vp.Y),
		static_cast<float>(vp.Width), static_cast<float>(vp.Height),
		1.0f - vp.MaxZ, 1.0f - vp.MinZ
	};
	ctx->RSSetViewports(1, &rvp);
}

} // namespace mc::gfx
