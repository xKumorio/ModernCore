// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test (#429): RegisterLocalPedSkeleton arriving mid-interval (alpha ~0.82) after
// PublishLocalPedRootPreRender must NOT overwrite g_snap.currNode in-place (which caused an instant
// alpha*(nodes - currNode) ped root jump and limb snap every origIdle frame at SimHz=60 / PedTick=200).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "retained/local_live_pose.cpp"
#include <cmath>
#include <cstdio>

namespace {

int g_failures = 0;

void Check(bool cond, const char *msg)
{
	if (!cond) {
		++g_failures;
		std::printf("  FAIL: %s\n", msg);
	}
}

mc::rw::RwMatrix MakeIdentity(float tx = 0.0f, float ty = 0.0f, float tz = 0.0f)
{
	mc::rw::RwMatrix m{};
	m.right.x = 1.0f; m.up.y = 1.0f; m.at.z = 1.0f;
	m.pos.x = tx; m.pos.y = ty; m.pos.z = tz;
	return m;
}

} // namespace

int main()
{
	std::puts("[local_ped_artic_c0]");
	using namespace mc::retained;

	ResetLocalLivePose();
	g_qpcFreq.store(10000000LL, std::memory_order_release);
	mc::g_cfg.cameraPoseDelay = true;

	// Build a minimal 2-bone RpHAnimHierarchy with world-space bone matrices.
	mc::rw::RwMatrix invBind[2]{ MakeIdentity(), MakeIdentity() };
	mc::rw::RwMatrix boneMats[2]{ MakeIdentity(10.0f, 0.0f, 1.0f), MakeIdentity(10.0f, 0.0f, 1.8f) };
	mc::rw::RpHAnimHierarchy hier{};
	hier.flags = 0;
	hier.numNodes = 2;
	hier.pMatrixArray = boneMats;
	int dummyClump = 1;

	// Seed registration & active snapshot (simulating PublishLocalPedRootPreRender at t0=1000ms, per=6ms).
	Check(RegisterLocalPedSkeleton(&dummyClump, &hier, nullptr, invBind, 2u, false, false, 1u), "initial register");
	const int64_t t0 = 10000000LL;
	const int64_t per = 60000LL; // 6 ms
	RigidPose prevN[2]{}, currN[2]{};
	MatrixToRigidPose(MakeIdentity(9.97f, 0.0f, 1.0f), prevN[0]);
	MatrixToRigidPose(MakeIdentity(9.97f, 0.0f, 1.8f), prevN[1]);
	MatrixToRigidPose(MakeIdentity(10.00f, 0.0f, 1.0f), currN[0]);
	MatrixToRigidPose(MakeIdentity(10.00f, 0.0f, 1.8f), currN[1]);
	{
		const uint32_t s = SeqlockWriteBegin();
		memcpy(g_snap.prevNode, prevN, sizeof(prevN));
		memcpy(g_snap.currNode, currN, sizeof(currN));
		memcpy(g_snap.invBind, invBind, sizeof(invBind));
		g_snap.boneCount = 2u;
		g_snap.hasPrev = true;
		g_snap.isRootOnly = false;
		g_snap.publishQpc = t0;
		g_snap.periodQpc = per;
		g_snap.pedMaxD2 = 16.0f;
		SeqlockWriteEnd(s);
	}
	g_active.store(true, std::memory_order_release);
	g_preSyncedPed = true;
	g_preSyncedPedArticPending = true;
	g_pendingArticValid = false;

	// Now simulate CPed::Render updating RpHAnimHierarchy 4.9ms later (alpha = 0.82) with a +0.08m pelvis
	// shift and rotated limb bone. RegisterLocalPedSkeleton must NOT overwrite g_snap.currNode in-place!
	boneMats[0] = MakeIdentity(10.08f, 0.0f, 1.0f);
	boneMats[1] = MakeIdentity(10.08f, 0.15f, 1.8f);
	Check(RegisterLocalPedSkeleton(&dummyClump, &hier, nullptr, invBind, 2u, false, false, 2u), "wantArtic register");

	Check(!g_preSyncedPedArticPending, "g_preSyncedPedArticPending cleared");
	Check(g_pendingArticValid, "g_pendingArticValid latched for fallback back-to-back PreRender");
	Check(std::fabs(g_snap.currNode[0].pos[0] - 10.00f) < 1e-5f,
	      "g_snap.currNode[0] preserved (zero mid-interval alpha*delta root teleport)");
	Check(std::fabs(g_snap.currNode[1].pos[1] - 0.00f) < 1e-5f,
	      "g_snap.currNode[1] preserved (zero mid-interval alpha*delta limb snap)");
	Check(std::fabs(g_reg.capBones[0].pos[0] - 10.08f) < 1e-5f,
	      "g_reg.capBones still records freshly articulated post-Render pose");

	// Verify SyncLocalLivePoseFrameSeq at Present does NOT discard g_pendingArticValid.
	g_preSyncedPed = false;
	SyncLocalLivePoseFrameSeq(10u, 0, 0, false);
	Check(g_pendingArticValid, "SyncLocalLivePoseFrameSeq preserves g_pendingArticValid across Present");

	// Verify ResetLocalLivePose clears g_pendingArticValid.
	ResetLocalLivePose();
	Check(!g_pendingArticValid, "ResetLocalLivePose clears g_pendingArticValid");

	// Regression test (#442): zeroed/NaN root or bone matrices must be rejected by SampleHierarchyWorldPoses
	// and SampleFramePose so degenerate mod/animation matrices never collapse/hide the local ped or weapon.
	SkeletonReg testReg{};
	testReg.hier = &hier;
	testReg.boneCount = 2u;
	RigidPose sampled[2]{};
	boneMats[0] = MakeIdentity(10.0f, 0.0f, 1.0f);
	boneMats[1] = MakeIdentity(10.0f, 0.0f, 1.8f);
	Check(SampleHierarchyWorldPoses(testReg, sampled), "valid hierarchy samples cleanly");

	// Zero-scaled non-root dummy bone is still tolerated (custom skins), while zero-scaled root is rejected.
	mc::rw::RwMatrix zeroMat{};
	boneMats[1] = zeroMat;
	Check(SampleHierarchyWorldPoses(testReg, sampled), "zero-scaled dummy non-root bone tolerated");
	boneMats[0] = zeroMat;
	boneMats[1] = MakeIdentity(10.0f, 0.0f, 1.8f);
	Check(!SampleHierarchyWorldPoses(testReg, sampled), "zero-scaled root bone rejected (#442)");

	// NaN position in any bone must be rejected.
	boneMats[0] = MakeIdentity(10.0f, 0.0f, 1.0f);
	boneMats[1] = MakeIdentity(std::nanf(""), 0.0f, 1.8f);
	Check(!SampleHierarchyWorldPoses(testReg, sampled), "NaN bone matrix rejected (#442)");

	// SampleFramePose rejects zero/NaN RwFrame ltm (clean LTM flag = 0 so fnGetLtm is not invoked).
	mc::rw::RwFrame cleanFr{};
	cleanFr.object.privateFlags = 0u;
	cleanFr.ltm = MakeIdentity(1.0f, 2.0f, 3.0f);
	RigidPose frPose{};
	Check(SampleFramePose(&cleanFr, frPose), "valid clean RwFrame samples cleanly");
	cleanFr.ltm = zeroMat;
	Check(!SampleFramePose(&cleanFr, frPose), "zero RwFrame ltm rejected (#442)");
	cleanFr.ltm = MakeIdentity(1.0f, std::nanf(""), 3.0f);
	Check(!SampleFramePose(&cleanFr, frPose), "NaN RwFrame ltm rejected (#442)");

	if (g_failures != 0) {
		std::printf("FAILED: %d check(s)\n", g_failures);
		return 1;
	}
	std::puts("OK");
	return 0;
}
