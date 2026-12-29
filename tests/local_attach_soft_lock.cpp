// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/retained/local_attach_soft_lock.h"
#include <math.h>
#include <stdio.h>

static int g_fail = 0;

static void Expect(bool cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		++g_fail;
	}
}

static void YawQuat(float rad, float q[4])
{
	q[0] = 0.0f;
	q[1] = 0.0f;
	q[2] = sinf(0.5f * rad);
	q[3] = cosf(0.5f * rad);
}

int main()
{
	using namespace mc::retained;

	// 1. Turning in place (zero pelvis translation, 15 deg yaw turn) with wings 0.4 m behind back + 1 cm bob:
	//    Old translation-only soft lock failed here; rotation-aware soft lock MUST acquire.
	float qPrev[4]{}, qCurr[4]{};
	YawQuat(0.0f, qPrev);
	YawQuat(0.261799f, qCurr); // +15 deg
	const float bPrev[3] = { 10.0f, 20.0f, 5.0f };
	const float bCurr[3] = { 10.0f, 20.0f, 5.0f };
	const float wPrev[3] = { 10.0f, 19.6f, 5.3f }; // 0.4 m behind pelvis
	float rel[3] = { 0.0f, -0.4f, 0.3f }, rRel[3]{};
	QuatRotVec(qCurr, rel, rRel);
	const float wCurr[3] = { bCurr[0] + rRel[0], bCurr[1] + rRel[1], bCurr[2] + rRel[2] + 0.01f };
	Expect(MatchSoftLocalRootAttach(wCurr, wPrev, bCurr, qCurr, bPrev, qPrev, false),
	       "Turning in place with back wings + 1 cm bob must acquire soft lock");

	// 2. Sticky hold when player stops moving after acquiring soft lock.
	const float wPause[3] = { wCurr[0], wCurr[1], wCurr[2] + 0.015f };
	Expect(MatchSoftLocalRootAttach(wPause, wCurr, bCurr, qCurr, bCurr, qCurr, true),
	       "Already soft-locked bobbing wings must stay locked while player pauses");

	// 3. Stationary world prop near walking player MUST NOT acquire soft lock.
	const float bWalk[3] = { 10.12f, 20.0f, 5.0f };
	const float propPos[3] = { 10.5f, 20.2f, 5.0f };
	Expect(!MatchSoftLocalRootAttach(propPos, propPos, bWalk, qPrev, bPrev, qPrev, false),
	       "Stationary world prop near walking player must be rejected");

	// 4. Dropped/detached object that stops following walking player MUST immediately unlatch.
	Expect(!MatchSoftLocalRootAttach(propPos, propPos, bWalk, qPrev, bPrev, qPrev, true),
	       "Previously soft-locked object that stops following walking player must unlatch");

	// 5. Far object (>= 1.5 m from pelvis) MUST be rejected even if moving in parallel.
	const float farPrev[3] = { 12.0f, 20.0f, 5.0f };
	const float farCurr[3] = { 12.12f, 20.0f, 5.0f };
	Expect(!MatchSoftLocalRootAttach(farCurr, farPrev, bWalk, qPrev, bPrev, qPrev, false),
	       "Object >= 1.5 m from pelvis must be rejected");

	if (g_fail) return 1;
	puts("PASS: local_attach_soft_lock");
	return 0;
}
