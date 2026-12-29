// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "static_los.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"

#include <math.h>
#include <windows.h>

namespace mc::sim {

namespace {

inline bool IsFiniteVec3(const float v[3])
{
	return v != nullptr && isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}

uint8_t CallGtaLosSeh(GtaLineOfSightClearFn fn, const float tgt[3], const float eye[3])
{
	__try {
		// Exact vanilla SA-MP CLabel::HasLOS (0x10067530 -> SCM 0x06BD -> 0x0056A490) parity:
		// origin = labelPos, target = camPos, buildings=true, vehicles=false, peds=false,
		// objects=true, dummies=false, seeThrough=false, ignoreSome=false.
		return fn(tgt, eye, true, false, false, true, false, false, false) ? 1u : 0u;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return 0u; // Fail-closed: never reveal occluded labels through walls on fault.
	}
}

} // namespace

void QueryWorldLabelLosBatchWithFn(const float eyePos[3], const LosRayInput *rays, uint32_t count,
                                   uint8_t *outVisible, GtaLineOfSightClearFn losFn)
{
	if (!rays || !outVisible || count == 0u) return;

	const bool canTest = (losFn != nullptr) && IsFiniteVec3(eyePos);
	for (uint32_t i = 0; i < count; ++i) {
		if (!rays[i].testLos) {
			outVisible[i] = 1u;
			continue;
		}
		if (!canTest || !IsFiniteVec3(rays[i].target)) {
			outVisible[i] = 0u;
			continue;
		}
		outVisible[i] = CallGtaLosSeh(losFn, rays[i].target, eyePos);
	}
}

void PureStaticLosQueryBatch(const float eyePos[3], const LosRayInput *rays, uint32_t count,
                             uint8_t *outVisible)
{
	if (!rays || !outVisible || count == 0u) return;

	if (IsGta10US()) {
		auto fn = reinterpret_cast<GtaLineOfSightClearFn>(gta::kWorldGetIsLineOfSightClear);
		ScopedSehProbe probe;
		QueryWorldLabelLosBatchWithFn(eyePos, rays, count, outVisible, fn);
		return;
	}
	QueryWorldLabelLosBatchWithFn(eyePos, rays, count, outVisible, nullptr);
}

} // namespace mc::sim
