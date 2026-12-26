// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "retained/veh_occupant_policy.h"
#include <cstdio>

namespace {
int g_fail = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		std::printf("FAIL: %s\n", msg);
		++g_fail;
	}
}
} // namespace

int main()
{
	using mc::retained::IsRemoteSurfOccupantInVehObb;
	using mc::retained::ShouldWeldAttachToLocalVeh;

	// 1. Remote surfing ped on Walton/Bobcat bed at >72 km/h whose SA-MP SetPosn leaves m_vecMoveSpeed=0 (#429/#457033).
	Check(IsRemoteSurfOccupantInVehObb(0.6f, -1.8f, 1.1f, 0.85f, 0.0f),
	      "SA-MP zero-vel remote surfer inside truck bed matches above 72 km/h");
	Check(!IsRemoteSurfOccupantInVehObb(2.3f, -1.8f, 1.1f, 0.85f, 0.0f),
	      "zero-vel ped outside tight inner bed X width is rejected (bystander)");
	Check(!IsRemoteSurfOccupantInVehObb(0.6f, -1.8f, 1.1f, 0.85f, 0.25f),
	      "moving bystander with mismatched velocity is rejected");
	Check(IsRemoteSurfOccupantInVehObb(0.8f, -2.5f, 1.2f, 0.40f, 0.30f),
	      "turning surfer with moderate relative velocity delta still matches");
	Check(!IsRemoteSurfOccupantInVehObb(3.0f, 0.0f, 1.0f, 0.0f, 0.0f),
	      "ped outside vehicle OBB is rejected");

	// 2. Remote ped weapon in hand on moving truck welds to localVeh even when 3mm bone match missed.
	Check(ShouldWeldAttachToLocalVeh(true, false, false, false, false, true, true, false, false, false),
	      "remote occupant weapon (CurrentWeaponPed) welds to localVeh");
	Check(ShouldWeldAttachToLocalVeh(true, false, false, false, false, true, false, false, true, false),
	      "remote weapon near occupant point welds to localVeh");
	Check(!ShouldWeldAttachToLocalVeh(true, false, false, false, false, true, false, false, false, false),
	      "unrelated remote weapon far from vehicle does not weld");

	// 3. Remote/animated CObject accessory on occupant or near local ped on truck welds to localVeh.
	Check(ShouldWeldAttachToLocalVeh(true, false, false, false, false, false, false, true, true, false),
	      "CObject accessory on occupant ped welds to localVeh");
	Check(ShouldWeldAttachToLocalVeh(true, false, false, false, false, false, false, true, false, true),
	      "animated CObject accessory within 1.5m of local ped on truck welds to localVeh");
	Check(!ShouldWeldAttachToLocalVeh(true, false, false, false, false, false, false, true, false, false),
	      "world CObject far from occupants does not weld to localVeh");

	// 4. Local exact bone-locked attachments & local weapons keep their dedicated local bone timeline.
	Check(!ShouldWeldAttachToLocalVeh(true, true, false, false, false, false, false, true, true, true),
	      "exact local attach stays on local bone timeline");
	Check(!ShouldWeldAttachToLocalVeh(true, false, true, false, false, false, false, false, true, true),
	      "local weapon stays on local hand timeline");
	Check(!ShouldWeldAttachToLocalVeh(false, false, false, false, true, true, true, true, true, true),
	      "nothing welds to localVeh when on foot");

	if (g_fail == 0) std::puts("PASS: veh_occupant_attach");
	return g_fail ? 1 : 0;
}
