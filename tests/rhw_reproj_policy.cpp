// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/gfx/rhw_reproj_policy.h"
#include <stdio.h>

static int g_fail = 0;

static void Expect(bool cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL: %s\n", msg);
		++g_fail;
	}
}

int main()
{
	using namespace mc::gfx;
	constexpr uint32_t kCmpLessEqual = 4u;
	constexpr uint32_t kBlendInvSrcA = 6u;

	// 1. Genuine 3D RHW corona (Z-tested or additive, no Z-mask yet) -> reproject.
	Expect(ShouldReprojRhwDraw(false, 0u, false, 1u, kCmpLessEqual, 1u, kBlendInvSrcA),
	       "Z-tested RHW corona before Z-mask must reproject");
	Expect(ShouldReprojRhwDraw(false, 0u, false, 0u, kD3dCmpAlways, 1u, kD3dBlendOne),
	       "Additive RHW corona before Z-mask must reproject");

	// 2. Amazing Online / GTA full-screen map: Z=(1,1,8) RHW Z-mask write sets sawRhwZMask=true,
	//    then Z=(1,0,4) map tiles MUST NOT be 3D-reprojected even when w2dSuppress=false.
	bool sawMask = false;
	sawMask = NextSawRhwZMask(sawMask, true, true, false, 1u, 1u);
	Expect(sawMask, "RHW Z-write on main RT must latch sawRhwZMask");
	Expect(!ShouldReprojRhwDraw(false, 0u, sawMask, 1u, kCmpLessEqual, 1u, kBlendInvSrcA),
	       "Z-masked RHW map tile must NOT 3D-reproject");
	Expect(!ShouldReprojRhwDraw(false, 0u, sawMask, 0u, kD3dCmpAlways, 1u, kD3dBlendOne),
	       "Additive RHW draw after Z-mask must NOT 3D-reproject");

	// 3. Offscreen RHW Z-write must NOT poison main RT state.
	Expect(!NextSawRhwZMask(false, false, true, false, 1u, 1u),
	       "Offscreen RHW Z-write must not set main-RT sawRhwZMask");

	// 4. Subsequent 3D perspective Z-write pass clears sawRhwZMask.
	sawMask = NextSawRhwZMask(sawMask, true, false, true, 1u, 1u);
	Expect(!sawMask, "3D perspective Z-write on main RT must clear sawRhwZMask");
	Expect(ShouldReprojRhwDraw(false, 0u, sawMask, 1u, kCmpLessEqual, 1u, kBlendInvSrcA),
	       "Corona after new 3D pass must reproject again");

	// 5. Nested CHud::Draw + CRadar::DrawMap suppression depth counter.
	uint32_t depth = 0u;
	Expect(StepW2dSuppressDepth(depth, true) && depth == 1u, "Outer CHud::Draw push");
	Expect(StepW2dSuppressDepth(depth, true) && depth == 2u, "Inner CRadar::DrawMap push");
	Expect(StepW2dSuppressDepth(depth, false) && depth == 1u, "Inner CRadar::DrawMap pop keeps outer active");
	Expect(!StepW2dSuppressDepth(depth, false) && depth == 0u, "Outer CHud::Draw pop clears");
	Expect(!StepW2dSuppressDepth(depth, false) && depth == 0u, "Extra pop saturates at 0");

	// 6. Explicit suppression or radar mode blocks RHW reprojection.
	Expect(!ShouldReprojRhwDraw(true, 0u, false, 1u, kCmpLessEqual, 1u, kBlendInvSrcA),
	       "w2dSuppress blocks RHW reprojection");
	Expect(!ShouldReprojRhwDraw(false, 1u, false, 1u, kCmpLessEqual, 1u, kBlendInvSrcA),
	       "radarMode!=0 blocks RHW reprojection");

	if (g_fail) return 1;
	puts("PASS: rhw_reproj_policy");
	return 0;
}
