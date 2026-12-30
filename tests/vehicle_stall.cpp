// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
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
#include "sim/subtick_engine.cpp"
#include <cstdio>

namespace {
using mc::input::Camera1000Hz;
using namespace mc::retained;

constexpr int64_t kPub = 1000000, kPeriod = 10000;
constexpr uint32_t kSeq = 17;

struct Fixture {
	friend void SeedRecovery(Fixture, int16_t, int64_t, int64_t, float);
	friend void Seed(Fixture, int16_t, int64_t, float, float);
	friend void SeedSnapped(Fixture, int16_t, int64_t, float);
	friend bool CheckSubCamLeadAcrossOctaQueue(Fixture);
};
template<auto Slots, auto Sub, auto Cached>
struct Access {
	friend void SeedSnapped(Fixture, int16_t mode, int64_t pub, float posX)
	{
		auto &cam = Camera1000Hz::Instance();
		cam.*Cached = UINT64_MAX;
		auto &s = (cam.*Slots)[3];
		s.frameId = 3;
		s.mode = mode;
		s.hasTarget = s.subTickAllowed = s.mouseIgnored = true;
		s.snapped = true;
		s.publishQpc = pub;
		s.simPeriodQpc = kPeriod;
		s.prevTargetPos[0] = posX;
		s.currTargetPos[0] = posX;
		(cam.*Sub).valid = false;
	}
	friend void SeedRecovery(Fixture, int16_t mode, int64_t pub, int64_t period, float travel)
	{
		auto &cam = Camera1000Hz::Instance();
		cam.*Cached = UINT64_MAX;
		auto &s = (cam.*Slots)[2];
		s.frameId = 2;
		s.mode = mode;
		s.hasTarget = s.subTickAllowed = s.mouseIgnored = true;
		s.snapped = false;
		s.publishQpc = pub;
		s.simPeriodQpc = period;
		s.prevTargetPos[0] = 0;
		s.currTargetPos[0] = travel;
		(cam.*Sub).valid = false;
	}
	friend void Seed(Fixture, int16_t mode, int64_t pub, float start, float end)
	{
		auto &cam = Camera1000Hz::Instance();
		cam.*Cached = UINT64_MAX;
		auto &s = (cam.*Slots)[1];
		s.frameId = 1;
		s.mode = mode;
		s.hasTarget = s.subTickAllowed = s.mouseIgnored = true;
		s.snapped = false;
		s.publishQpc = kPub - kPeriod;
		s.simPeriodQpc = kPeriod;
		auto &sub = cam.*Sub;
		sub.baseFrameId = 1;
		sub.valid = sub.mouseIgnored = true;
		sub.mode = mode;
		sub.publishQpc = pub;
		sub.periodQpc = pub == kPub + 311200 ? 200000 : kPeriod;
		sub.prevTargetPos[0] = start;
		sub.currTargetPos[0] = end;
	}
	friend bool CheckSubCamLeadAcrossOctaQueue(Fixture)
	{
		// When RenderThread hits a 20-50ms ExecSlow burst, SimThread can advance 3-6 frames ahead
		// in the 8-slot presenter queue. BuildLiveView must stay on sub instead of dropping useSub
		// to 0 and snapping camera backwards to stale s (#258/#486140).
		auto &cam = Camera1000Hz::Instance();
		cam.*Cached = UINT64_MAX;
		auto &s = (cam.*Slots)[1];
		s = {};
		s.frameId = 1;
		s.mode = 18;
		s.hasTarget = s.subTickAllowed = s.mouseIgnored = true;
		s.snapped = false;
		s.publishQpc = kPub - 3 * kPeriod;
		s.simPeriodQpc = kPeriod;
		s.prevTargetPos[0] = 0.0f;
		s.currTargetPos[0] = 1.0f;
		auto &sub = cam.*Sub;
		sub = {};
		sub.valid = sub.mouseIgnored = true;
		sub.mode = 18;
		sub.publishQpc = kPub;
		sub.periodQpc = kPeriod;
		sub.prevTargetPos[0] = 4.0f;
		sub.currTargetPos[0] = 6.0f;
		auto evalX = [&](uint64_t lead, float &outX) -> bool {
			cam.*Cached = UINT64_MAX;
			sub.baseFrameId = 1u + lead;
			D3DMATRIX view{};
			float alpha{}, scale{}, radar{}, pos[3]{};
			if (!cam.BuildLiveView(view, alpha, scale, radar, kPub + kPeriod / 2, 1)) return false;
			mc::input::ExtractViewCamPos(view, pos);
			outX = pos[0];
			return true;
		};
		float x3 = 0.0f, x6 = 0.0f, x7 = 0.0f;
		if (!evalX(3u, x3) || fabsf(x3 - 5.0f) > 0.01f) { std::printf("FAIL octa lead+3 got %.3f expected 5.0\n", x3); return false; }
		if (!evalX(6u, x6) || fabsf(x6 - 5.0f) > 0.01f) { std::printf("FAIL octa lead+6 got %.3f expected 5.0\n", x6); return false; }
		if (!evalX(7u, x7) || fabsf(x7 - 1.0f) > 0.01f) { std::printf("FAIL octa lead+7 got %.3f expected fallback 1.0\n", x7); return false; }
		return true;
	}
};
template struct Access<&Camera1000Hz::m_snaps, &Camera1000Hz::m_subCam, &Camera1000Hz::m_rtCachedFrameId>;

bool Check(int64_t now, float expected, bool visible)
{
	D3DMATRIX view{};
	float alpha{}, scale{}, radar{}, pos[3]{}, root[3]{}, bone[3]{};
	if (!Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, now, 1)) return false;
	mc::input::ExtractViewCamPos(view, pos);
	LiveRigidDelta d{};
	const bool veh = ReadLocalVehicleLiveDeltaOnly(kSeq, d, now);
	const bool driver = ReadLocalPedLiveBoneDeltaOnly(kSeq, 0, bone, now);
	const bool tracked = ReadRtLocalVehRootPos(root, now);
	if (ReadLocalVehicleLiveDeltaOnly(kSeq + kAnchorSlots, d, now)) return false;
	if (veh != visible || driver != visible || tracked != visible ||
	    (visible && (fabsf(pos[0] - expected) > 0.0001f || fabsf(root[0] - expected) > 0.0001f ||
	                 fabsf(bone[0] - expected) > 0.0001f || fabsf(d.deltaPos[0] - expected) > 0.0001f))) {
		std::printf("age=%lld us camera=%.4f chassis=%.4f driver=%.4f active=%d/%d/%d expected=%.4f\n",
		            now - kPub, pos[0], d.deltaPos[0], bone[0], veh, driver, tracked, expected);
		return false;
	}
	return true;
}

int Run(int16_t mode, float step)
{
	g_rtSnapValid = false;
	g_snap.prevVeh.pos[0] = g_snap.prevNode[0].pos[0] = 0;
	g_snap.hasVeh = g_snap.hasPrevVeh = g_snap.hasPrev = true;
	g_snap.vehPublishQpc = g_snap.publishQpc = kPub;
	g_snap.vehPeriodQpc = g_snap.periodQpc = kPeriod;
	g_snap.boneCount = 1;
	g_snap.currVeh.pos[0] = g_snap.currNode[0].pos[0] = step;
	g_snap.prevVeh.quat[3] = g_snap.currVeh.quat[3] = 1;
	g_snap.prevNode[0].quat[3] = g_snap.currNode[0].quat[3] = 1;
	auto &a = g_snap.anchors[kSeq & (kAnchorSlots - 1)];
	a.frameSeq = kSeq;
	a.capQpc = kPub - kPeriod;
	a.hasVeh = a.hasPed = true;
	a.capVeh.quat[3] = 1;
	a.vehCount = a.pedBoneCount = 1;
	a.vehIds[0] = 11;
	Seed(Fixture{}, mode, kPub, 0, step);
	int errors = !Check(kPub + 5000, step / 2, true);
	for (const int age : { 10000, 101300, 237000, 249999, 250000, 250001, 260300, 311200, 366667 })
		errors += !Check(kPub + age, step, true);
	Seed(Fixture{}, mode, kPub + 1, 0, step);
	errors += !Check(kPub + 311200, step, false);
	Seed(Fixture{}, 4, kPub, 0, step);
	errors += !Check(kPub + 311200, step, false);
	// After a long gap the live pose discards its history even for travel below the 60 m cut.
	constexpr int64_t resume = kPub + 311200;
	RigidPose next = g_snap.currVeh;
	next.pos[0] = step + 28.0f;
	AdvanceVehSnapLocked(next, resume, 200000, true);
	AdvancePedSnapLocked(&next, 1, resume, 200000, true);
	Seed(Fixture{}, mode, resume, step, next.pos[0]);
	errors += !Check(resume, next.pos[0], true);
	errors += !Check(resume + 5000, next.pos[0], true);
	errors += !Check(resume + 10000, next.pos[0], true);
	errors += !Check(resume + 100000, next.pos[0], true);
	errors += !Check(resume + 200000, next.pos[0], true);
	return errors;
}
bool CheckOccupant(float carStep, float pedStep, bool pedFirst, bool sameTick, bool follows)
{
	g_rtSnapValid = false;
	g_snap.hasPrev = g_snap.hasPrevVeh = false;
	g_snap.hasVeh = true;
	g_snap.boneCount = 1;
	g_snap.vehPublishQpc = g_snap.publishQpc = kPub;
	g_snap.vehPeriodQpc = g_snap.periodQpc = kPeriod;
	RigidPose car{};
	car.quat[3] = car.scale[0] = car.scale[1] = car.scale[2] = 1;
	g_snap.currVeh = g_snap.currNode[0] = car;
	g_reg.invBind[0].right.x = g_reg.invBind[0].up.y = g_reg.invBind[0].at.z = 1;
	RigidPose ped = car;
	car.pos[0] = carStep;
	ped.pos[0] = pedStep;
	constexpr int64_t pub = kPub + kPeriod;
	const int64_t carTime = sameTick ? pub : pub - 1;
	if (pedFirst) AdvancePedSnapLocked(&ped, 1, pub, kPeriod, true);
	AdvanceVehSnapLocked(car, carTime, kPeriod, true);
	if (!pedFirst) AdvancePedSnapLocked(&ped, 1, pub, kPeriod, true);

	// The render thread consumes both the skinned mesh and the world-space root.
	float root[3]{}, skinned[kMaxLocalLiveBones * 12]{};
	uint32_t count = 0;
	if (!ReadRtLocalPedRootPos(root, pub + kPeriod / 2) ||
	    !ReadLocalPedLivePose(skinned, count, pub + kPeriod / 2) || count != 1) return false;
	const float expected = follows ? pedStep / 2 : pedStep;
	return fabsf(root[0] - expected) < 0.0001f && fabsf(skinned[3] - expected) < 0.0001f;
}

bool CheckStalledScene(Fixture f, int16_t mode, int64_t sceneUs, int64_t recoveryUs, float travel)
{
	g_rtSnapValid = false;
	g_snap.boneCount = g_reg.boneCount = 1;
	g_snap.hasPrev = g_snap.hasPrevVeh = g_snap.hasVeh = true;
	g_snap.vehPublishQpc = g_snap.publishQpc = kPub;
	g_snap.vehPeriodQpc = g_snap.periodQpc = kPeriod;
	RigidPose base{};
	base.quat[3] = base.scale[0] = base.scale[1] = base.scale[2] = 1;
	g_snap.prevVeh = g_snap.currVeh = g_snap.prevNode[0] = g_snap.currNode[0] = base;
	g_snap.prevVeh.pos[0] = g_snap.prevNode[0].pos[0] = -1;
	g_reg.invBind[0].right.x = g_reg.invBind[0].up.y = g_reg.invBind[0].at.z = 1;
	g_reg.hasCapBones = g_mreg.hasCapVeh = true;
	g_reg.capBones[0] = g_mreg.capVeh = base;
	g_mreg.vehCount = 1;
	g_mreg.vehIds[0] = 11;
	g_preSyncedPed = g_preSyncedVeh = true;
	const int64_t cut = kPub + sceneUs;
	// PreRender already published both roots. At Present the full camera cuts on an expired interval.
	SyncLocalLivePoseFrameSeq(kSeq, cut, 0, true);

	constexpr int64_t period = 32000;
	const int64_t next = cut + recoveryUs;
	g_reg.capBones[0].pos[0] = g_mreg.capVeh.pos[0] = travel;
	// The game normally samples the hierarchy here. Supply the same one-bone pose without a GTA process.
	AdvancePedSnapLocked(g_reg.capBones, 1, next, period, true);
	g_preSyncedPed = true;
	SyncLocalLivePoseFrameSeq(kSeq + 1, next, period, false);
	SeedRecovery(f, mode, next, period, travel);
	bool ok = true;
	for (int64_t us : { 0, 4096, 16000, 32000, 42000 }) {
		const int64_t now = next + us;
		D3DMATRIX view{};
		float alpha{}, scale{}, radar{}, pos[3]{}, root[3]{}, bone[3]{};
		if (!Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, now, 2)) return false;
		mc::input::ExtractViewCamPos(view, pos);
		LiveRigidDelta d{};
		if (!ReadRtLocalVehRootPos(root, now) || !ReadLocalVehicleLiveDeltaOnly(kSeq + 1, d, now) ||
		    !ReadLocalPedLiveBoneDeltaOnly(kSeq + 1, 0, bone, now)) return false;
		const float expected = travel * (std::min)(1.0f, float(us) / float(period));
		if (fabsf(pos[0] - expected) > 0.001f || fabsf(root[0] - expected) > 0.001f ||
		    fabsf(d.deltaPos[0] + travel - expected) > 0.001f || fabsf(bone[0] + travel - expected) > 0.001f) {
			std::printf("mode=%d gap=%lld offset=%lld camera=%.4f car=%.4f driver=%.4f error=%.4fm\n",
			            mode, sceneUs, us, pos[0], root[0], bone[0] + travel, fabsf(pos[0] - root[0]));
			ok = false;
		}
	}
	return ok;
}

bool CheckSceneCut(bool forceSnap)
{
	g_preSyncedPed = g_preSyncedVeh = true;
	g_snap.hasPrev = g_snap.hasPrevVeh = g_snap.hasVeh = true;
	g_snap.vehPublishQpc = g_snap.publishQpc = kPub;
	g_snap.vehPeriodQpc = g_snap.periodQpc = kPeriod;
	g_reg.hasCapBones = g_mreg.hasCapVeh = true;
	g_reg.boneCount = g_snap.boneCount = g_mreg.vehCount = 1;
	g_snap.currVeh.pos[0] = g_snap.currNode[0].pos[0] = 2;
	g_reg.capBones[0].pos[0] = g_mreg.capVeh.pos[0] = 3;
	const int64_t present = kPub + 6000;
	SyncLocalLivePoseFrameSeq(kSeq, present, kPeriod, forceSnap);
	const auto expectedTime = forceSnap ? present : kPub;
	const float expectedX = forceSnap ? 3.0f : 2.0f;
	return g_snap.publishQpc == expectedTime && g_snap.vehPublishQpc == expectedTime &&
	       g_snap.currVeh.pos[0] == expectedX && g_snap.currNode[0].pos[0] == expectedX &&
	       g_snap.hasPrev == !forceSnap && g_snap.hasPrevVeh == !forceSnap;
}

bool CheckDormantEntrySeeding()
{
	DeactivateLocalLivePose();
	mc::sim::g_subtickActive.store(false, std::memory_order_release);
	mc::g_cfg.pedTickHz = 100u;
	g_rtSnapValid = false;
	g_rtFrameSeq = 0u;
	RigidPose p0{};
	p0.pos[0] = 10.0f; p0.quat[3] = p0.scale[0] = p0.scale[1] = p0.scale[2] = 1.0f;
	g_reg.boneCount = 1u; g_reg.hasCapBones = true; g_reg.capBones[0] = p0;
	g_reg.invBind[0].right.x = g_reg.invBind[0].up.y = g_reg.invBind[0].at.z = 1.0f;
	g_mreg.hasCapVeh = true; g_mreg.capVeh = p0; g_mreg.vehCount = 1u; g_mreg.vehIds[0] = 11u;
	// While modePedTick is dormant, SyncLocalLivePoseFrameSeq must seed g_snap without activating g_active.
	SyncLocalLivePoseFrameSeq(kSeq, kPub, kPeriod, false);
	if (g_active.load(std::memory_order_acquire) || g_snap.vehPublishQpc != kPub || g_snap.publishQpc != kPub)
		return false;
	// First subtick after entering modePedTick must interpolate smoothly from p0 -> p1 (zero entry jump).
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	RigidPose p1 = p0; p1.pos[0] = 12.0f;
	AdvanceVehSnapLocked(p1, kPub + kPeriod, kPeriod, true, false);
	AdvancePedSnapLocked(&p1, 1u, kPub + kPeriod, kPeriod, true, false);
	g_active.store(true, std::memory_order_release);
	const int64_t mid = kPub + kPeriod + kPeriod / 2;
	BeginRtLocalLivePoseFrame(mid, kSeq);
	LiveRigidDelta d{};
	float pedRoot[3]{};
	const bool okV = ReadLocalVehicleLiveDeltaOnly(kSeq, d, mid);
	const bool okP = ReadRtLocalPedRootPos(pedRoot, mid);
	return okV && okP && g_snap.hasPrevVeh && g_snap.hasPrev &&
	       fabsf(d.deltaPos[0] - 1.0f) < 0.001f && fabsf(pedRoot[0] - 11.0f) < 0.001f;
}

bool CheckDeferredExitHandoff()
{
	DeactivateLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtSnapValid = false;
	RigidPose p0{}; p0.pos[0] = 20.0f; p0.quat[3] = p0.scale[0] = p0.scale[1] = p0.scale[2] = 1.0f;
	RigidPose p1 = p0; p1.pos[0] = 22.0f;
	g_reg.boneCount = g_snap.boneCount = 1u;
	g_reg.invBind[0].right.x = g_reg.invBind[0].up.y = g_reg.invBind[0].at.z = 1.0f;
	g_reg.hasCapBones = true; g_reg.capBones[0] = p0;
	g_mreg.hasCapVeh = true; g_mreg.capVeh = p0; g_mreg.vehCount = 1u; g_mreg.vehIds[0] = 11u;
	g_snap.prevVeh = g_snap.prevNode[0] = p0;
	g_snap.currVeh = g_snap.currNode[0] = p1;
	g_snap.hasVeh = g_snap.hasPrevVeh = g_snap.hasPrev = true;
	g_snap.vehPublishQpc = g_snap.publishQpc = kPub;
	g_snap.vehPeriodQpc = g_snap.periodQpc = kPeriod;
	auto &a17 = g_snap.anchors[17u & (kAnchorSlots - 1u)];
	a17 = {}; a17.frameSeq = 17u; a17.capQpc = kPub; a17.hasVeh = a17.hasPed = true;
	a17.capVeh = p0; a17.vehCount = 1u; a17.vehIds[0] = 11u; a17.pedBoneCount = 1u;
	memcpy(a17.capPedBonePos[0], p0.pos, 12u);
	auto &a18 = g_snap.anchors[18u & (kAnchorSlots - 1u)];
	a18 = a17; a18.frameSeq = 18u;

	const int64_t mid = kPub + kPeriod / 2;
	HandoffLocalLivePoseOnExit(mid, 18u);
	mc::sim::g_subtickActive.store(false, std::memory_order_release);

	// Frame 17 (still replaying before SubmitSlot(18)) must stay seamlessly on live pose!
	BeginRtLocalLivePoseFrame(mid, 17u);
	LiveRigidDelta d{}; float skinned[kMaxLocalLiveBones * 12u]{}; uint32_t cnt = 0u; float boneD[3]{};
	const bool f17Veh  = ReadLocalVehicleLiveDeltaOnly(17u, d, mid);
	const bool f17Ped  = ReadLocalPedLivePose(skinned, cnt, mid);
	const bool f17Bone = ReadLocalPedLiveBoneDeltaOnly(17u, 0u, boneD, mid);

	// Frame 18 (the exit handoff frame) must atomically deactivate live pose!
	BeginRtLocalLivePoseFrame(mid + 100, 18u);
	const bool f18Veh  = ReadLocalVehicleLiveDeltaOnly(18u, d, mid + 100);
	const bool f18Ped  = ReadLocalPedLivePose(skinned, cnt, mid + 100);
	const bool f18Bone = ReadLocalPedLiveBoneDeltaOnly(18u, 0u, boneD, mid + 100);

	// Even if modePedTick immediately reactivates before frame 19, frame 18 (which has no anchor) stays
	// consistently on MotionTracker while frame 19 cleanly resumes live pose and clears exitFrameSeq.
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	const bool f18StillOff = !ReadLocalPedLivePose(skinned, cnt, mid + 150) && !ReadLocalVehicleLiveDeltaOnly(18u, d, mid + 150);
	SyncLocalLivePoseFrameSeq(19u, mid + 200, kPeriod, false);
	const bool reentryCleared = g_exitFrameSeq.load(std::memory_order_acquire) == 0u;

	// Normal stay-off exit: frame 20 exits, frame 21 clears g_active and exitFrameSeq.
	HandoffLocalLivePoseOnExit(mid + 250, 20u);
	mc::sim::g_subtickActive.store(false, std::memory_order_release);
	SyncLocalLivePoseFrameSeq(21u, mid + 300, kPeriod, false);
	const bool cleared = !g_active.load(std::memory_order_acquire) && g_exitFrameSeq.load(std::memory_order_acquire) == 0u;
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtFrameSeq = 0u;
	return f17Veh && f17Ped && f17Bone && !f18Veh && !f18Ped && !f18Bone && f18StillOff && reentryCleared && cleared &&
	       fabsf(d.deltaPos[0] - 1.0f) < 0.001f && fabsf(skinned[3] - 21.0f) < 0.001f;
}

bool CheckSnapFallbackLocksPedAndVeh(Fixture f)
{
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_exitFrameSeq.store(0u, std::memory_order_release);
	g_rtSnapValid = false;
	g_rtFrameSeq = kSeq;
	RigidPose p0{}; p0.pos[0] = 5.0f; p0.quat[3] = p0.scale[0] = p0.scale[1] = p0.scale[2] = 1.0f;
	RigidPose p1 = p0; p1.pos[0] = 7.0f;
	g_snap.prevVeh = g_snap.prevNode[0] = p0; g_snap.currVeh = g_snap.currNode[0] = p1;
	g_snap.hasVeh = g_snap.hasPrevVeh = g_snap.hasPrev = true; g_snap.boneCount = 1u;
	g_snap.vehPublishQpc = g_snap.publishQpc = kPub; g_snap.vehPeriodQpc = g_snap.periodQpc = kPeriod;
	auto &a = g_snap.anchors[kSeq & (kAnchorSlots - 1u)];
	a = {}; a.frameSeq = kSeq; a.capQpc = kPub; a.hasVeh = a.hasPed = true;
	a.capVeh = p0; a.vehCount = 1u; a.vehIds[0] = 11u; a.pedBoneCount = 1u;
	memcpy(a.capPedBonePos[0], p0.pos, 12u);

	SeedSnapped(f, 18, kPub, 5.0f);
	D3DMATRIX view{}; float alpha{}, scale{}, radar{};
	const int64_t now = kPub + kPeriod / 2;
	if (!Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, now, 3)) return false;
	LiveRigidDelta d{}; float skinned[kMaxLocalLiveBones * 12u]{}; uint32_t cnt = 0u; float boneD[3]{};
	const bool veh  = ReadLocalVehicleLiveDeltaOnly(kSeq, d, now);
	const bool ped  = ReadLocalPedLivePose(skinned, cnt, now);
	const bool bone = ReadLocalPedLiveBoneDeltaOnly(kSeq, 0u, boneD, now);
	return !veh && !ped && !bone;
}

bool CheckPedExitBoneDeltaHandoff()
{
	DeactivateLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtSnapValid = false;
	RigidPose prev{}; prev.pos[0] = 10.0f; prev.quat[3] = prev.scale[0] = prev.scale[1] = prev.scale[2] = 1.0f;
	RigidPose curr = prev; curr.pos[0] = 10.40f;
	RigidPose cap  = prev; cap.pos[0]  = 10.46f;
	g_reg.boneCount = g_snap.boneCount = 1u;
	g_reg.hasCapBones = true; g_reg.capBones[0] = cap;
	g_snap.prevNode[0] = prev; g_snap.currNode[0] = curr;
	g_snap.hasPrev = true; g_snap.publishQpc = kPub; g_snap.periodQpc = kPeriod;
	g_snap.pedMaxD2 = 16.0f; g_snap.vehMaxD2 = 16.0f;

	// At mid-tick (alpha=0.5), displayed ped bone is 10.20m while captured bone is 10.46m -> delta = -0.26m!
	LiveRigidDelta out[4]{}; uint32_t cnt = 0u;
	const bool ok = EvalLocalPedExitBoneDeltas(kPub + kPeriod / 2, out, 4u, cnt);
	// Also verify HasLocalLivePoseForFrame(frameSeq) gates ReplayCL cleanly on exitFrameSeq.
	HandoffLocalLivePoseOnExit(kPub + kPeriod / 2, 25u);
	mc::sim::g_subtickActive.store(false, std::memory_order_release);
	const bool beforeExit = HasLocalLivePoseForFrame(24u);
	const bool atExit     = HasLocalLivePoseForFrame(25u);
	const bool pending    = IsLocalLivePosePendingExit();
	DeactivateLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	return ok && cnt == 1u &&
	       fabsf(out[0].pivot[0] - 10.46f) < 0.0001f &&
	       fabsf(out[0].deltaPos[0] - (-0.26f)) < 0.001f &&
	       beforeExit && !atExit && pending;
}

bool CheckCpuBoundPedLatchNoFlap()
{
	constexpr int64_t kFreq = 1000000LL; // 1 us/tick
	mc::sim::CpuBoundPedLatch latch{};
	int64_t t = 0;
	// 20 fast frames (7.5 ms): must stay OFF.
	for (int i = 0; i < 20; ++i, t += 10000)
		if (latch.Update(t, kFreq, 7500, 100u, 100u, 100.0f, false)) return false;
	// 3 slow frames (22 ms): must engage ON even while lagged measHz is still 98 Hz.
	bool engaged = false;
	for (int i = 0; i < 3; ++i, t += 22000)
		engaged = latch.Update(t, kFreq, 22000, 100u, 100u, 98.0f, false);
	if (!engaged) return false;
	// Simulate 43 Hz spikes repeating every 2.24s (0.6s slow + 1.64s fast at 100 Hz) for 5 laps: ZERO exits!
	for (int lap = 0; lap < 5; ++lap) {
		for (int i = 0; i < 27; ++i, t += 22000) {
			// Lagged measHz briefly reporting 92 Hz mid-stall must NEVER abort modePedTick!
			if (!latch.Update(t, kFreq, 22000, 100u, 100u, 92.0f, false)) return false;
		}
		for (int i = 0; i < 164; ++i, t += 10000) {
			if (!latch.Update(t, kFreq, 7500, 100u, 100u, 100.0f, false)) return false;
		}
	}
	// Sustained clean 100 Hz for 3.0s (> 2.5s hold + >= 30 fast frames): must exit cleanly!
	bool stillOn = true;
	for (int i = 0; i < 300; ++i, t += 10000)
		stillOn = latch.Update(t, kFreq, 7500, 100u, 100u, 100.0f, false);
	return !stillOn;
}

// 100 Hz world that takes workUs(i) per frame, measured over 500 ms windows like DecoupledLoop does.
template <typename WorkUs>
bool PedTickEngages(int64_t untilUs, WorkUs workUs)
{
	mc::sim::CpuBoundPedLatch latch{};
	int64_t t = 0, window = 0, work = 4000;
	int ticks = 0;
	float hz = 100.0f;
	for (int i = 0; t < untilUs; ++i) {
		if (latch.Update(t, 1000000LL, work, 100u, 100u, hz, false)) return true;
		work = workUs(i);
		t += (std::max)(work, int64_t{ 10000 });
		++ticks;
		if (t - window >= 500000) {
			hz = static_cast<float>(ticks * 1.0e6 / static_cast<double>(t - window));
			ticks = 0;
			window = t;
		}
	}
	return false;
}

bool CheckSingleFreezeKeepsPedTickOff()
{
	// One freeze (Alt+Enter, a cold shader) is not a slow world, wherever it falls in the window.
	for (const int64_t freeze : { 100000, 130000, 210000, 600000, 1500000 })
		for (int at = 100; at < 150; at += 7)
			if (PedTickEngages(6000000, [&](int i) { return (i == at) ? freeze : int64_t{ 4000 }; })) return false;
	// Leaving the window mode costs two long frames in a row.
	if (PedTickEngages(6000000, [](int i) { return int64_t{ i == 120 ? 55000 : i == 121 ? 130000 : 4000 }; })) return false;
	// A world that stays under 85 Hz still engages, even when slow frames never come three in a row.
	return PedTickEngages(1500000, [](int i) { return int64_t{ (i & 1) ? 18000 : 8000 }; }) &&
	       PedTickEngages(200000, [](int) { return int64_t{ 22000 }; });
}

bool CheckCpuBoundPedLatchNoSelfLockIssue308()
{
	// Issue #308 (#401463): once CpuBoundPedLatch engages on a transient spike, subticks themselves
	// depress full-frame MeasuredSimHz() below 85 Hz on a 94 Hz (10.6 ms) scene. The latch must exit
	// cleanly after the 2.5 s hold when full frames are <= 11.0 ms instead of self-locking forever,
	// while still staying locked during genuinely slow alternating 18 ms / 8 ms (77 Hz) crowds.
	constexpr int64_t kFreq = 1000000LL;
	mc::sim::CpuBoundPedLatch latch{};
	int64_t t = 0;
	for (int i = 0; i < 3; ++i, t += 22000)
		latch.Update(t, kFreq, 22000, 100u, 100u, 90.0f, false);
	if (!latch.active) return false;
	for (int i = 0; i < 120; ++i, t += 13000) {
		const int64_t work = (i & 1) ? 18000 : 8000;
		if (!latch.Update(t, kFreq, work, 100u, 100u, 77.0f, false)) return false;
	}
	// After the crowd clears to 10.6 ms (94 Hz natural full frames), subticks keep measHz depressed at 82 Hz
	// while active, and one 500 ms window after exit still reports stale 82 Hz before rebounding to 94 Hz.
	int64_t exitAt = -1;
	for (int i = 0; i < 400; ++i, t += 10600) {
		const float hz = (exitAt < 0 || (t - exitAt) < 500000) ? 82.0f : 94.0f;
		const bool on = latch.Update(t, kFreq, 10600, 100u, 100u, hz, false);
		if (!on && exitAt < 0) exitAt = t;
		if (on && exitAt >= 0) return false; // Must not re-trigger on the stale 500 ms window after exit!
	}
	return exitAt >= 0 && !latch.active;
}

bool CheckPassthroughNoSkeletonLivePose(Fixture f)
{
	// Amazing Online / RetainedDynamic=0: Skin=0 so RegisterLocalPedSkeleton is never called (g_reg.clump == nullptr).
	// Vehicle & passthrough-ped LocalLivePose must still activate, serve deltas/root pos, and keep GPU skinning off.
	ResetLocalLivePose();
	ResetLocalLivePoseStats();
	mc::g_cfg.pedTickHz = 100u;
	mc::sim::g_subtickActive.store(false, std::memory_order_release);

	mc::rw::RwFrame vehFr{};
	vehFr.ltm.right.x = vehFr.ltm.up.y = vehFr.ltm.at.z = 1.0f;
	vehFr.ltm.pos.x = 10.0f;
	vehFr.object.privateFlags = 0u; // clean LTM (IsFrameLtmClean == true)

	RigidPose ped0{};
	ped0.pos[0] = 20.0f; ped0.quat[3] = ped0.scale[0] = ped0.scale[1] = ped0.scale[2] = 1.0f;
	RigidPose ped1 = ped0; ped1.pos[0] = 22.0f;

	g_mreg.vehRoot = &vehFr;
	g_mreg.hasCapVeh = SampleFramePose(&vehFr, g_mreg.capVeh);
	RecordLocalVehicleMotionId(7u);
	g_reg.hasCapPedRoot = true;
	g_reg.capPedRoot = ped0;
	RecordLocalAttachMotionId(9u, 0u);

	// Dormant origIdle seeds frame anchor 31 + prevVeh/prevNode with isRootOnly=true.
	SyncLocalLivePoseFrameSeq(31u, kPub, kPeriod, false);
	if (!g_snap.isRootOnly || !g_snap.hasVeh || !g_snap.hasWeap) return false;

	// Subtick advances vehicle via PublishLocalLivePose with g_reg.clump == nullptr!
	vehFr.ltm.pos.x = 12.0f;
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	const uint32_t pubsBefore = ReadLocalLivePoseStats().subPublishes;
	PublishLocalLivePose(kPeriod, true, kPub + kPeriod, false, false);
	const bool activated = HasLocalLivePose() && (ReadLocalLivePoseStats().subPublishes == pubsBefore + 1u);

	// Advance root-only ped pose to ped1 at the same subtick timestamp (simulating GetLocalPedRootFrame in-game).
	{
		const uint32_t s = SeqlockWriteBegin();
		AdvancePedSnapLocked(&ped1, 1u, kPub + kPeriod, kPeriod, true, false, true);
		g_snap.hasWeap = true;
		SeqlockWriteEnd(s);
	}

	const int64_t mid = kPub + kPeriod + kPeriod / 2;
	Seed(f, 18, kPub + kPeriod, 0.0f, 1.0f);
	D3DMATRIX view{}; float alpha{}, scale{}, radar{};
	if (!Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, mid, 1)) return false;
	BeginRtLocalLivePoseFrame(mid, 31u);
	uint32_t vehIds[4]{}; uint32_t vehCnt = 0u; LiveRigidDelta vehD{};
	const bool okVeh = ReadLocalVehicleLiveDelta(31u, vehIds, vehCnt, vehD, mid);
	LiveAttachBatch att{};
	const bool okAtt = ReadLocalAttachLiveDeltas(31u, att, mid);
	float boneD[3]{}, pedRoot[3]{}, vehRoot[3]{};
	const bool okBone = ReadLocalPedLiveBoneDeltaOnly(31u, 0u, boneD, mid);
	const bool okPRoot = ReadRtLocalPedRootPos(pedRoot, mid);
	const bool okVRoot = ReadRtLocalVehRootPos(vehRoot, mid);
	float skinned[kMaxLocalLiveBones * 12u]{}; uint32_t skinCnt = 0u;
	const bool skinRejected = !ReadLocalPedLivePose(skinned, skinCnt, mid);

	// Vehicle-only exit handoff with periodQpc == 0 && vehPeriodQpc > 0 must still arm deferred exit.
	g_snap.periodQpc = 0;
	HandoffLocalLivePoseOnExit(mid, 32u);
	const bool exitArmed = IsLocalLivePosePendingExit();

	DeactivateLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtFrameSeq = 0u;
	return activated && okVeh && vehCnt == 1u && vehIds[0] == 7u && fabsf(vehD.deltaPos[0] - 1.0f) < 0.001f &&
	       okAtt && att.idCount == 1u && att.ids[0] == 9u && fabsf(att.deltas[0].deltaPos[0] - 1.0f) < 0.001f &&
	       okBone && fabsf(boneD[0] - 1.0f) < 0.001f &&
	       okPRoot && fabsf(pedRoot[0] - 21.0f) < 0.001f &&
	       okVRoot && fabsf(vehRoot[0] - 11.0f) < 0.001f &&
	       skinRejected && exitArmed;
}

bool CheckAttachPreVsPostRenderCapturePose(Fixture fix)
{
	// #429/#444501: Two attachments bound to the same ped bone, one captured BEFORE CPed::Render at P_old
	// (e.g. Evolve back-weapon positioned in PreRender) and one AFTER CPed::Render at P_fresh, must each keep
	// their exact capture bone pose in FrameAnchor so GPU replay transforms both to the exact live bone pose.
	ResetLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	const uint32_t seq = 41u;
	g_reg.boneCount = 2u; g_reg.hasCapBones = true; g_reg.clump = reinterpret_cast<const void *>(0x1000u);
	g_reg.hier = reinterpret_cast<const mc::rw::RpHAnimHierarchy *>(0x2000u);
	for (uint32_t b = 0; b < 2u; ++b) {
		g_reg.capBones[b] = {};
		g_reg.capBones[b].pos[0] = 10.5f; // P_fresh (post-CPed::Render)
		g_reg.capBones[b].quat[3] = 1.0f;
		g_reg.capBones[b].scale[0] = g_reg.capBones[b].scale[1] = g_reg.capBones[b].scale[2] = 1.0f;
	}
	LocalBonePose preBone{}; preBone.pos[0] = 10.0f; preBone.quat[3] = 1.0f;   // P_old (50 cm behind P_fresh)
	LocalBonePose postBone{}; postBone.pos[0] = 10.5f; postBone.quat[3] = 1.0f; // P_fresh
	g_mreg.attachCount = 0u; g_mreg.vehCount = 0u; g_mreg.hasCapVeh = false;
	RecordLocalAttachMotionId(11u, 1u, &preBone);
	RecordLocalAttachMotionId(12u, 1u, &postBone);
	g_preSyncedPed = true; g_preSyncedVeh = true;
	SyncLocalLivePoseFrameSeq(seq, kPub, kPeriod, false);

	// Live ped bone at mid-period (alpha=0.5 between 10.5 and 11.5 -> live=11.0).
	g_snap.boneCount = 2u; g_snap.isRootOnly = false; g_snap.hasPrev = true;
	g_snap.publishQpc = kPub; g_snap.periodQpc = kPeriod; g_snap.pedMaxD2 = 16.0f;
	for (uint32_t b = 0; b < 2u; ++b) {
		g_snap.prevNode[b] = {}; g_snap.prevNode[b].pos[0] = 10.5f; g_snap.prevNode[b].quat[3] = 1.0f;
		g_snap.currNode[b] = {}; g_snap.currNode[b].pos[0] = 11.5f; g_snap.currNode[b].quat[3] = 1.0f;
	}
	Seed(fix, 18, kPub, 10.5f, 11.5f);
	const int64_t mid = kPub + kPeriod / 2;
	D3DMATRIX view{}; float alpha{}, scale{}, radar{};
	Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, mid, 1);
	BeginRtLocalLivePoseFrame(mid, seq);
	LiveAttachBatch batch{};
	const bool ok = ReadLocalAttachLiveDeltas(seq, batch, mid);
	// Attachment 11 (captured at 10.0) must get deltaPos=+1.0 (10.0 + 1.0 = 11.0);
	// Attachment 12 (captured at 10.5) must get deltaPos=+0.5 (10.5 + 0.5 = 11.0).
	const bool splitOk = ok && batch.boneCount == 2u && batch.idCount == 2u &&
	                     batch.ids[0] == 11u && batch.ids[1] == 12u &&
	                     fabsf(batch.deltas[batch.groupOfId[0]].pivot[0] - 10.0f) < 0.001f &&
	                     fabsf(batch.deltas[batch.groupOfId[0]].deltaPos[0] - 1.0f) < 0.001f &&
	                     fabsf(batch.deltas[batch.groupOfId[1]].pivot[0] - 10.5f) < 0.001f &&
	                     fabsf(batch.deltas[batch.groupOfId[1]].deltaPos[0] - 0.5f) < 0.001f;
	ResetLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtFrameSeq = 0u;
	return splitOk;
}

bool CheckTowedTrailerLivePoseAndLink(Fixture fix)
{
	// #489040: Towed trailer (+0x4C8) or towing tractor (+0x4C4) must resolve cleanly via
	// ResolveLinkedTrailerVehicle and advance on the exact same live subtick timeline as the tractor
	// while keeping its own independent articulated pose, resetting cleanly on trailer swap/unhitch.
	alignas(16) uint8_t tractorBuf[0x500]{}, trailerBuf[0x500]{}, trailer2Buf[0x500]{}, pedBuf[0x500]{};
	tractorBuf[0x36u]  = 2u; // ENTITY_TYPE_VEHICLE
	trailerBuf[0x36u]  = 2u;
	trailer2Buf[0x36u] = 2u;
	pedBuf[0x36u]      = 3u; // ENTITY_TYPE_PED
	const void *pTrailer = trailerBuf;
	const void *pTractor = tractorBuf;
	const void *pPed     = pedBuf;
	memcpy(tractorBuf + 0x4C8u, &pTrailer, sizeof(pTrailer));
	memcpy(trailerBuf + 0x4C4u, &pTractor, sizeof(pTractor));
	const bool linkTrailerOk = ResolveLinkedTrailerVehicle(tractorBuf) == trailerBuf;
	const bool linkTractorOk = ResolveLinkedTrailerVehicle(trailerBuf) == tractorBuf;
	memcpy(tractorBuf + 0x4C8u, &pTractor, sizeof(pTractor)); // self-link rejected
	const bool selfRejOk = ResolveLinkedTrailerVehicle(tractorBuf) == nullptr;
	memcpy(tractorBuf + 0x4C8u, &pPed, sizeof(pPed)); // non-vehicle rejected
	const bool nonVehRejOk = ResolveLinkedTrailerVehicle(tractorBuf) == nullptr;
	const bool nullRejOk = ResolveLinkedTrailerVehicle(nullptr) == nullptr;

	// Live pose test: tractor advances +2.0 m along X while articulated trailer advances +1.6 m along X and +0.4 m along Y.
	ResetLocalLivePose();
	mc::g_cfg.pedTickHz = 100u;
	mc::sim::g_subtickActive.store(false, std::memory_order_release);
	mc::rw::RwFrame vehFr{}, trFr{}, trFr2{};
	vehFr.ltm.right.x = vehFr.ltm.up.y = vehFr.ltm.at.z = 1.0f;
	vehFr.ltm.pos.x = 100.0f;
	trFr.ltm.right.x = trFr.ltm.up.y = trFr.ltm.at.z = 1.0f;
	trFr.ltm.pos.x = 88.0f; trFr.ltm.pos.y = 10.0f; // 12 m behind tractor cab!
	trFr2.ltm.right.x = trFr2.ltm.up.y = trFr2.ltm.at.z = 1.0f;
	trFr2.ltm.pos.x = 200.0f;

	g_mreg.vehRoot = &vehFr; g_mreg.hasCapVeh = SampleFramePose(&vehFr, g_mreg.capVeh);
	g_mreg.trailerRoot = &trFr; g_mreg.hasCapTrailer = SampleFramePose(&trFr, g_mreg.capTrailer);
	RecordLocalVehicleMotionId(7u);
	RecordLocalTrailerMotionId(19u);
	RecordLocalTrailerMotionId(20u);
	SyncLocalLivePoseFrameSeq(51u, kPub, kPeriod, false);

	vehFr.ltm.pos.x = 102.0f;
	trFr.ltm.pos.x  = 89.6f; trFr.ltm.pos.y = 10.4f;
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	PublishLocalLivePose(kPeriod, true, kPub + kPeriod, false, false);

	const int64_t mid = kPub + kPeriod + kPeriod / 2;
	Seed(fix, 18, kPub + kPeriod, 100.0f, 102.0f);
	D3DMATRIX view{}; float alpha{}, scale{}, radar{};
	Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, mid, 1);
	BeginRtLocalLivePoseFrame(mid, 51u);

	uint32_t vehIds[4]{}, trIds[4]{}; uint32_t vehCnt = 0u, trCnt = 0u;
	LiveRigidDelta vehD{}, trD{};
	const bool okVeh = ReadLocalVehicleLiveDelta(51u, vehIds, vehCnt, vehD, mid);
	const bool okTr  = ReadLocalTrailerLiveDelta(51u, trIds, trCnt, trD, mid);
	const bool interpOk = okVeh && okTr && trCnt == 2u && trIds[0] == 19u && trIds[1] == 20u &&
	                      fabsf(vehD.deltaPos[0] - 1.0f) < 0.001f &&
	                      fabsf(trD.deltaPos[0] - 0.8f) < 0.001f &&
	                      fabsf(trD.deltaPos[1] - 0.2f) < 0.001f;

	// Swapping to a different trailer resets trailer history (no interpolation jump from 89.6 -> 200.0).
	g_mreg.trailerRoot = &trFr2; g_mreg.hasCapTrailer = SampleFramePose(&trFr2, g_mreg.capTrailer);
	g_mreg.trailerCount = 0u; RecordLocalTrailerMotionId(25u);
	SyncLocalLivePoseFrameSeq(52u, kPub + 2 * kPeriod, kPeriod, false);
	const bool swapResetOk = g_snap.hasTrailer && !g_snap.hasPrevTrailer && fabsf(g_snap.currTrailer.pos[0] - 200.0f) < 0.001f;

	// Unhitching clears trailer live pose without disrupting tractor.
	g_mreg.trailerRoot = nullptr; g_mreg.hasCapTrailer = false; g_mreg.trailerCount = 0u;
	PublishLocalLivePose(kPeriod, true, kPub + 3 * kPeriod, false, false);
	const bool unhitchOk = g_snap.hasVeh && !g_snap.hasTrailer && !g_snap.hasPrevTrailer;

	ResetLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtFrameSeq = 0u;
	return linkTrailerOk && linkTractorOk && selfRejOk && nonVehRejOk && nullRejOk &&
	       interpOk && swapResetOk && unhitchOk;
}

bool CheckPostFreezeCarryAndCameraParity(Fixture)
{
	// #258/#538528 f=93161..93162: 88.9ms freeze (16.5m) followed 13.5ms later by another tick (18.35m total
	// segment from carried prevVeh). vehMaxD2 must account for unfinished carry span instead of rejecting at 12m.
	ResetLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	g_rtSnapValid = false;
	RigidPose p{}; p.quat[3] = p.scale[0] = p.scale[1] = p.scale[2] = 1.0f;
	AdvanceVehSnapLocked(p, kPub, kPeriod, true);
	p.pos[0] = 16.5f;
	AdvanceVehSnapLocked(p, kPub + 88900, 33400, true);
	p.pos[0] = 25.0f; // from carried prevVeh (~6.65m) -> currVeh (25.0m) = 18.35m (> 12m base, <= carry span)
	const int64_t t2 = kPub + 88900 + 13500;
	AdvanceVehSnapLocked(p, t2, 33400, true);
	float vehMid[3]{};
	const bool carryOk = ReadRtLocalVehRootPos(vehMid, t2 + 16700) && vehMid[0] > 10.0f && vehMid[0] < 22.0f;
	if (!carryOk) std::printf("FAIL post-freeze carry snapped vehMid=%.3f vehMaxD2=%.1f\n", vehMid[0], g_snap.vehMaxD2);

	// #258/#538149: When vehicle InterpRigidPose rejects a real >vehMaxD2 teleport (snapping chassis to currVeh),
	// RtVehicleHistoryReset must return true so BuildLiveView also cuts camera target (0.0 cm separation).
	RigidPose tp = p;
	tp.pos[0] = 95.0f; // 70m real teleport (> 60m cap)
	const int64_t t3 = t2 + 10000;
	AdvanceVehSnapLocked(tp, t3, kPeriod, true);
	Seed(Fixture{}, 18, t3, 25.0f, 95.0f);
	D3DMATRIX view{};
	float alpha{}, scale{}, radar{}, camPos[3]{}, vehPos[3]{};
	const int64_t evalTp = t3 + kPeriod / 2;
	const bool camOk = Camera1000Hz::Instance().BuildLiveView(view, alpha, scale, radar, evalTp, 1);
	mc::input::ExtractViewCamPos(view, camPos);
	const bool vehOk = ReadRtLocalVehRootPos(vehPos, evalTp);
	const bool parityOk = camOk && vehOk && fabsf(camPos[0] - 95.0f) < 0.01f && fabsf(vehPos[0] - 95.0f) < 0.01f;
	if (!parityOk) std::printf("FAIL veh/cam cut parity cam=%.3f veh=%.3f\n", camPos[0], vehPos[0]);

	ResetLocalLivePose();
	mc::sim::g_subtickActive.store(true, std::memory_order_release);
	g_active.store(true, std::memory_order_release);
	return carryOk && parityOk;
}

}

int main()
{
	mc::g_cfg.cameraInterp = true;
	mc::g_cfg.rawInput1000Hz = false;
	mc::sim::g_subtickActive = 1;
	mc::retained::g_active.store(true);
	mc::retained::g_qpcFreq = 1000000;
	int errors = 0;
	constexpr int16_t modes[]{3, 18, 22};
	for (const int16_t mode : modes)
		errors += Run(mode, 669.0f / 360.0f);
	for (bool pedFirst : { false, true }) {
		for (float step : { 5.30f, 8.0f, 11.0f, -6.0f, 12.0f })
			errors += !CheckOccupant(step, step, pedFirst, true, true);
		errors += !CheckOccupant(5.30f, 5.35f, pedFirst, true, true);
		errors += !CheckOccupant(0, 6, pedFirst, true, false);
		errors += !CheckOccupant(6, -6, pedFirst, true, false);
		errors += !CheckOccupant(6, 6, pedFirst, false, false);
		errors += !CheckOccupant(13, 13, pedFirst, true, false);
		errors += !CheckOccupant(2, 2, pedFirst, true, true);
	}
	errors += !CheckSceneCut(false);
	errors += !CheckSceneCut(true);
	for (const int16_t mode : modes) {
		errors += !CheckStalledScene(Fixture{}, mode, 639500, 62800, 10.52f);
		errors += !CheckStalledScene(Fixture{}, mode, 385900, 10000, -1.27f);
		errors += !CheckStalledScene(Fixture{}, mode, 252900, 10000, 1.85f);
	}
	errors += !CheckDormantEntrySeeding();
	errors += !CheckDeferredExitHandoff();
	errors += !CheckSnapFallbackLocksPedAndVeh(Fixture{});
	errors += !CheckPedExitBoneDeltaHandoff();
	errors += !CheckCpuBoundPedLatchNoFlap();
	errors += !CheckSingleFreezeKeepsPedTickOff();
	errors += !CheckCpuBoundPedLatchNoSelfLockIssue308();
	errors += !CheckPassthroughNoSkeletonLivePose(Fixture{});
	errors += !CheckAttachPreVsPostRenderCapturePose(Fixture{});
	errors += !CheckSubCamLeadAcrossOctaQueue(Fixture{});
	errors += !CheckTowedTrailerLivePoseAndLink(Fixture{});
	errors += !CheckPostFreezeCarryAndCameraParity(Fixture{});
	std::printf("vehicle_stall errors=%d\n", errors);
	return errors != 0;
}
