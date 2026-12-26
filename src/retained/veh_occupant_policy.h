// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <math.h>

namespace mc::retained {

// Pure OBB + velocity classifier for remote peds surfing in a moving truck bed / on a roof
// (e.g. SA-MP gang-war Walton/Bobcat where m_pContactEntity flickers NULL and SA-MP SetPosn
// often leaves remotePed->m_vecMoveSpeed at 0 even above 72 km/h, #429/#457033).
inline bool IsRemoteSurfOccupantInVehObb(float lx, float ly, float lz,
                                         float relVelSq, float pedVelSq) noexcept
{
	if (fabsf(lx) > 2.4f || fabsf(ly) > 4.8f || lz < -0.5f || lz > 2.6f)
		return false;
	if (relVelSq <= 0.64f)
		return true;
	// SA-MP remote surfing peds positioned via SetPosn often report zero velocity vector;
	// accept them strictly inside the tighter bed/roof box of a moving vehicle.
	return pedVelSq < 0.0025f &&
	       fabsf(lx) <= 2.1f && fabsf(ly) <= 4.5f && lz >= -0.2f && lz <= 2.4f;
}

// Decides whether an attachment or weapon rendered on/near a moving local vehicle should weld
// to the 100 Hz live vehicle timeline instead of falling back to 60 Hz SimHz or local ped root (#457033).
inline bool ShouldWeldAttachToLocalVeh(bool hasLocalVeh, bool isLocalAttach, bool isLocalWeapon,
                                       bool isAnyVeh, bool isRemoteAttachOnOcc,
                                       bool isRemoteWeapon, bool weaponPedIsOcc,
                                       bool isCObjectRender, bool matchesOccPoint,
                                       bool nearLocalPedOnVeh) noexcept
{
	if (!hasLocalVeh || isLocalAttach || isLocalWeapon || isAnyVeh)
		return false;
	if (isRemoteAttachOnOcc)
		return true;
	if (isRemoteWeapon && (weaponPedIsOcc || matchesOccPoint))
		return true;
	if (isCObjectRender && (matchesOccPoint || nearLocalPedOnVeh))
		return true;
	return false;
}

} // namespace mc::retained
