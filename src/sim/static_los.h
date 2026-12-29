// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {

struct LosRayInput {
	float target[3];
	bool  testLos;
};

using GtaLineOfSightClearFn = bool(__cdecl *)(const float *origin, const float *target,
                                              bool buildings, bool vehicles, bool peds,
                                              bool objects, bool dummies,
                                              bool seeThrough, bool ignoreSome);

// Exact vanilla SA-MP CLabel::HasLOS parity (0x10067530 -> 0x06BD -> CWorld::GetIsLineOfSightClear):
// origin = label target, target = camera eye, buildings=1, vehicles=0, peds=0, objects=1,
// dummies=0, seeThrough=0, ignoreSome=0. Non-finite inputs, null LOS fn, or SEH faults fail closed (0).
void QueryWorldLabelLosBatchWithFn(const float eyePos[3], const LosRayInput *rays, uint32_t count,
                                   uint8_t *outVisible, GtaLineOfSightClearFn losFn);

// SimThread batch LOS query for SA-MP 3D text labels using GTA:SA's native CWorld::GetIsLineOfSightClear.
// Honors FLA, Open Limit Adjuster, MixSets, and custom collision models with zero cache lag.
void PureStaticLosQueryBatch(const float eyePos[3], const LosRayInput *rays, uint32_t count,
                             uint8_t *outVisible);

} // namespace mc::sim
