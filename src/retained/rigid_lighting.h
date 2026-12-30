// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/rw_types.h"
#include <algorithm>
#include <math.h>

namespace mc::retained {

struct RwLightSnap {
	float amb[3] = { 0.45f, 0.45f, 0.45f }, sun[3] = { 0.0f, 0.0f, 0.0f }, dir[3] = { 0.0f, 0.0f, -1.0f };
	bool  valid  = false;
};

// World buildings/roads use per-pixel spatial light volumes so nearby entity lights never tint
// whole buildings. Vehicles, peds, weapons, and CObjects (including SA-MP Attach Objects, #174/#514)
// receive per-entity SetupLighting() extra directional RpLights (kLightExtraDirs[0..5]).
inline bool UseWorldLights(bool carPipe, bool vehicle, bool ped, bool weapon, bool cObject = false)
{
	return !carPipe && !vehicle && !ped && !weapon && !cObject;
}

inline void AddRigidPointLights(RwLightSnap &out, bool spatial,
                                const rw::RpLight *const *pEx, rw::RwMatrix *(__cdecl *fnGetLtm)(rw::RwFrame *))
{
	// GTA's extra directionals belong to a nearby entity. Baking them into world ambient
	// tints entire buildings and bypasses the zero diffuse term on meshes without normals.
	if (spatial) return;

	float sumDir[3] = { 0.0f, 0.0f, 0.0f }, sumCol[3] = { 0.0f, 0.0f, 0.0f }, wSum = 0.0f;
	for (int i = 0; i < 6; ++i) {
		const rw::RpLight *l = pEx[i];
		if (!l || reinterpret_cast<uintptr_t>(l) < 0x10000u ||
		    !(l->object.object.flags & rw::kRpLightAtomicsFlag) || !l->object.object.parent)
			continue;
		auto *fr = static_cast<rw::RwFrame *>(l->object.object.parent);
		const rw::RwMatrix *lm = rw::IsFrameLtmClean(fr) ? &fr->ltm : fnGetLtm(fr);
		const float w = (std::max)((std::max)(l->color.r, l->color.g), l->color.b);
		if (!lm || !(w > 0.0f)) continue;
		sumDir[0] += w * lm->at.x; sumDir[1] += w * lm->at.y; sumDir[2] += w * lm->at.z; wSum += w;
		sumCol[0] += l->color.r;   sumCol[1] += l->color.g;   sumCol[2] += l->color.b;
	}
	if (wSum > 0.0f) {
		const float sunMax = (std::max)(out.sun[0], (std::max)(out.sun[1], out.sun[2]));
		const float len = sqrtf(sumDir[0] * sumDir[0] + sumDir[1] * sumDir[1] + sumDir[2] * sumDir[2]);
		if (sunMax < 0.05f && len > 1e-4f) {
			const float k = (std::min)(len / wSum, 1.0f);
			out.dir[0] = sumDir[0] / len; out.dir[1] = sumDir[1] / len; out.dir[2] = sumDir[2] / len;
			out.sun[0] += sumCol[0] * k;  out.sun[1] += sumCol[1] * k;  out.sun[2] += sumCol[2] * k;
			out.amb[0] += sumCol[0] * (1.0f - k) * 0.5f;
			out.amb[1] += sumCol[1] * (1.0f - k) * 0.5f;
			out.amb[2] += sumCol[2] * (1.0f - k) * 0.5f;
		} else {
			// When primary directional sun is already active, fold nearby point-light energy into ambient fill.
			out.amb[0] += sumCol[0] * 0.45f;
			out.amb[1] += sumCol[1] * 0.45f;
			out.amb[2] += sumCol[2] * 0.45f;
		}
	}
}

} // namespace mc::retained
