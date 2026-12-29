// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "rw_quat_math.h"
#include <algorithm>

namespace mc::retained {

// Rotation-aware soft root-lock detector for animated/bobbing/flapping local ped accessories
// (e.g. wings, halos, floating backpacks on Amazing Online / Arizona) whose per-tick animation
// exceeds strict 6-DOF bone-lock tolerances (4.7 mm / 2.8 deg).
// Accounts for root bone yaw/rotation dq * (prevPos - bonePrevPos) + boneCurrPos so turning in
// circles keeps the accessory locked to LocalLivePose, while strictly rejecting stationary world props.
inline bool MatchSoftLocalRootAttach(const float currPos[3], const float prevPos[3],
                                     const float boneCurrPos[3], const float boneCurrQuat[4],
                                     const float bonePrevPos[3], const float bonePrevQuat[4],
                                     bool wasSoftAttached) noexcept
{
	const float rdx = currPos[0] - boneCurrPos[0];
	const float rdy = currPos[1] - boneCurrPos[1];
	const float rdz = currPos[2] - boneCurrPos[2];
	if (rdx * rdx + rdy * rdy + rdz * rdz >= 2.25f)
		return false;

	float dq[4]{};
	QuatMulConjB(boneCurrQuat, bonePrevQuat, dq);
	const float rel[3] = {
		prevPos[0] - bonePrevPos[0],
		prevPos[1] - bonePrevPos[1],
		prevPos[2] - bonePrevPos[2]
	};
	float rRel[3]{};
	QuatRotVec(dq, rel, rRel);

	const float predPos[3] = {
		boneCurrPos[0] + rRel[0],
		boneCurrPos[1] + rRel[1],
		boneCurrPos[2] + rRel[2]
	};
	const float pdx = predPos[0] - prevPos[0];
	const float pdy = predPos[1] - prevPos[1];
	const float pdz = predPos[2] - prevPos[2];
	const float odx = currPos[0] - prevPos[0];
	const float ody = currPos[1] - prevPos[1];
	const float odz = currPos[2] - prevPos[2];
	const float ex  = currPos[0] - predPos[0];
	const float ey  = currPos[1] - predPos[1];
	const float ez  = currPos[2] - predPos[2];

	const float pd2   = pdx * pdx + pdy * pdy + pdz * pdz;
	const float od2   = odx * odx + ody * ody + odz * odz;
	const float err2  = ex * ex + ey * ey + ez * ez;
	const float dotOP = odx * pdx + ody * pdy + odz * pdz;

	if (wasSoftAttached) {
		if (pd2 <= 2.5e-5f)
			return err2 < 0.01f; // Stay locked while player pauses/stands still (< 10 cm drift).
		const float maxErr2 = (std::min)(0.0225f, 0.35f * pd2 + 0.0009f);
		return od2 > 1e-6f && dotOP > 0.35f * pd2 && err2 < maxErr2;
	}

	const float maxErr2 = (std::min)(0.0225f, 0.30f * pd2 + 0.0004f);
	return od2 > 2.5e-5f && pd2 > 2.5e-5f && dotOP > 0.5f * pd2 && err2 < maxErr2;
}

} // namespace mc::retained
