// From an x86 MSVC Native Tools prompt, run
// cl /std:c++20 /EHsc /O2 /W4 /WX /Isrc tests\vehicle_camera.cpp && vehicle_camera.exe
#ifdef NDEBUG
#error This test requires assertions
#endif
#include "input/camera_1000hz.h"
#include "sim/subtick_policy.h"

#include <cassert>
#include <cstdio>

static int64_t WorldSpan(int16_t mode, int64_t dt, int64_t prevTick, int64_t tick, float raw, int64_t prevSpan, int64_t maxSpan)
{
	mc::input::WorldHandoff h{};
	h.Update(raw, dt, 10800, 1000000);
	return mc::input::WorldTravelSpanQpc(mode, dt, prevTick, tick, h.TargetU(mode, raw), prevSpan, 5000, maxSpan);
}

static int CheckHandoff()
{
	using namespace mc::input;
	int failures = 0;
	auto check = [&](bool ok, const char *name) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", name); }
	};
	// After a late vehicle update, position already stopped at the last published
	// target. The next segment must start with its full travel time.
	constexpr int16_t modes[] = {3, 18, 22};
	for (int16_t mode : modes) {
		const float late = 1.0f - MapSmoothAlpha(135.59f / 15.36f);
		check(TargetTravelSpanQpc(mode, 50000, late, 15360) == 50000, "long stall compressed vehicle travel");
		check(TargetTravelSpanQpc(mode, 14000, 1.0f - MapSmoothAlpha(14.1f / 13.9f), 13900) == 14000,
		      "slightly late update shortened the next vehicle step");
		check(TargetTravelSpanQpc(mode, 10000, 0.25f, 12000) == 13000, "early sample lost pending motion");
	}
	check(TargetTravelSpanQpc(4, 14000, -0.25f, 12000) == 14000, "on-foot late tick must clamp negative carry (#163)");
	check(TargetTravelSpanQpc(53, 14000, -0.25f, 12000) == 14000, "aim late tick must clamp negative carry (#163)");
	// Arizona #180513. The scene took 31.865 ms after a normal 873 mm step.
	// The 2803 mm step arrived 5.607 ms later, on the next physics tick.
	for (int16_t mode : modes) {
		const float late = 1.0f - MapSmoothAlpha(36921.0f / 10000.0f);
		check(WorldSpan(mode, 36921, 100000, 110136, late, 10000, 22500) == 10136,
		      "scene delay stretched the preceding vehicle step");
		check(WorldSpan(mode, 5607, 110136, 142001, 0.5f, 10136, 21250) == 21250,
		      "short publish interval compressed the catch-up step");
		check(WorldSpan(mode, 15000, 0, 0, -0.25f, 10000, 20000) == 15000,
		      "missing tick clock charged phantom extrapolation");
		check(WorldSpan(mode, 10000, 20000, 20000, 0.25f, 10000, 20000) == 12500,
		      "repeated tick clock lost real carry");
		check(WorldSpan(mode, 53000, 10000, 20000, 0.25f, 10000, 22500) == 10000,
		      "discarded carry stretched the recovery step");
	}
	for (int16_t mode : {int16_t(0), int16_t(4), int16_t(53)})
		check(WorldSpan(mode, 15000, 10000, 20000, -0.25f, 10000, 20000) == 15000,
		      "on-foot/aim late tick must not subtract phantom extrapolation (#163)");
	WorldHandoff h{};
	h.Update(0.35f, 69300, 5400, 1000000);
	check(h.u == 0.0f && h.TargetU(18, 0.35f) == 0.0f, "stall discards incoming carry");
	h.Update(0.14f, 25200, 5400, 1000000);
	check(h.u == 0.14f, "recovery accepts fresh carry for labels");
	for (auto mode : modes) {
		const float start[] = {10.0f, 5.0f, 0.0f}, end[] = {14.0f, 5.0f, 0.0f};
		float target[3]{};
		InterpolateCameraTarget(mode, start, end, h.TargetU(mode, 0.14f), target);
		check(target[0] == end[0] + (start[0] - end[0]) * h.u, "camera uses the same recovery carry as the vehicle");
	}
	check(h.TargetU(4, 0.14f) == 0.14f && h.TargetU(53, -0.2f) == 0.14f, "universal handoff uses clamped WorldHandoff::u");
	h.Update(0.06f, 22900, 5400, 1000000);
	check(h.u == 0.06f && h.TargetU(18, 0.06f) == 0.06f, "resume on fresh motion");
	h.Update(0.2f, 40000, 10800, 1000000);
	check(h.u == 0.2f, "40 ms threshold");
	h.Update(0.1f, 50000, 54000, 1000000);
	check(h.u == 0.1f, "20 Hz is on time");
	h.Update(-0.1f, 10500, 10800, 1000000);
	check(h.u == 0.0f, "late tick without history reset");
	h.Update(0.99f, 1000, 10800, 1000000);
	check(h.u == 0.98f, "early tick carry cap");

	// Issue #429 (60 Hz Sim / 100 Hz PedTick): back-to-back 0-subtick PreRender->PreRender cycles
	// must play full 16-17 ms span at 1.00x instead of dividing by 1.15 into 13.9/14.8 ms.
	constexpr int64_t kNom100 = 10000, kHi100 = 10800;
	check(ResolveSubtickPlaybackPeriodQpc(13500, kNom100, kHi100, 16700, 17000, 13500, true, true, false) == 17000,
	      "0-subtick PreRender->PreRender cycle compressed 17ms span (#429)");
	check(ResolveSubtickPlaybackPeriodQpc(13500, kNom100, kHi100, 16600, 16000, 13500, true, true, false) == 16000,
	      "0-subtick PreRender->PreRender cycle compressed 16ms span (#429)");
	// Healthy 200 Hz C-bug PreRender (realDt <= onTargetHi, preRenderGap <= onTargetHi) keeps /1.15 catch-up.
	check(ResolveSubtickPlaybackPeriodQpc(5000, 5000, 5400, 5000, 5750, 5000, true, false, false) == 5000,
	      "200 Hz C-bug PreRender should not inflate period on minor carry");
	// Issue #429 (#476412): Final subtick before Game+List (SimHz=60 / PedTick=200, nomPer=5ms, gameGap=8ms)
	// must extend playback to cover Game+List instead of freezing at alpha=1.0 during Game+List,
	// while non-final subticks keep low-latency nomPer and extreme stalls cap stretch at 2x span.
	check(ResolveSubtickPlaybackPeriodQpc(5000, 5000, 5400, 5000, 6500, 6800, false, false, false, 8000, true, 30000) == 8000,
	      "final subtick before Game+List did not extend to gameGapEmaQpc (#429)");
	check(ResolveSubtickPlaybackPeriodQpc(5000, 5000, 5400, 5000, 5000, 6800, false, false, false, 8000, false, 30000) == 5000,
	      "non-final subtick inflated period unnecessarily");
	check(ResolveSubtickPlaybackPeriodQpc(2000, 2000, 2160, 2000, 2000, 2000, false, false, false, 20000, true, 30000) == 4000,
	      "extreme gameGap stretch must cap at 2x span (0.50x velocity floor)");
	check(mc::sim::IsLastSubtickBeforeRender(10000, 10000, 16667, 1000, 5000, 16667, 1500, 500, 1, 8),
	      "IsLastSubtickBeforeRender missed final subtick before nextRenderQpc (#429)");
	check(!mc::sim::IsLastSubtickBeforeRender(5000, 5000, 16667, 1000, 5000, 16667, 1500, 500, 0, 8),
	      "IsLastSubtickBeforeRender false positive when another subtick fits");
	// Issue #442 (#477435): sensfix.asi lowers accelH (0.0001124) in m53 without lowering accelV (0.000630),
	// which previously seeded m53 pitch at +0.002520 (9x yaw -0.000281). Vanilla & Y-Axis fix must stay untouched.
	check(fabsf(ComputeSeedScalePitch(53, -2.5f, 4.0f, 0.0001124f, 0.000630f, 1.0f, 1.0f) - 0.000281f) < 1e-6f,
	      "sensfix.asi m53 unscaled accelV seeded 9x pitch kick (#442)");
	check(fabsf(ComputeSeedScalePitch(53, -2.5f, 4.0f, 0.0025f, 0.0015f, 1.0f, 1.0f) - 0.0060f) < 1e-6f,
	      "vanilla m53 pitch seed altered");
	check(fabsf(ComputeSeedScalePitch(53, -2.5f, 4.0f, 0.0025f, 0.0025f, 1.0f, 1.0f) - 0.0100f) < 1e-6f,
	      "Y-Axis fix m53 pitch seed altered");
	// Mixed 10 ms / 16.7 ms cadence uses symmetric 3:1 EMA; >2x spike recovery still decays 1:1.
	check(UpdatePreRenderGapEmaQpc(16000, 10000, kNom100) == 14500,
	      "normal cadence PreRender gap EMA biased downward (#429)");
	check(UpdatePreRenderGapEmaQpc(30000, 10000, kNom100) == 20000,
	      "post-spike PreRender gap EMA lost fast 1:1 decay");
	// #258/#462717: Large aircraft far V-zoom camera arm (-41.04, 0, 19.96) -> 45.64 m (armSq=2082.7) must not be
	// rejected as rej=3 in vehicle modes, while detached >80 m arms and >40 m on-foot arms are still rejected.
	const float planeArmSq = 41.04f * 41.04f + 19.96f * 19.96f;
	check(planeArmSq <= MaxSubtickCameraArmSq(18) && planeArmSq <= MaxSubtickCameraArmSq(3) &&
	      planeArmSq <= MaxSubtickCameraArmSq(22) && planeArmSq <= MaxSubtickCameraArmSq(15),
	      "large aircraft 45.6m camera arm rejected in vehicle mode (#258/#462717)");
	check(85.0f * 85.0f > MaxSubtickCameraArmSq(18) && planeArmSq > MaxSubtickCameraArmSq(4),
	      "detached camera arm still rejected cleanly");
	// #258/#538528: When RenderThread evaluates ahead of wall clock (+2.5 ms simEvalLeadQpc) and
	// PreRender publishes a slower post-freeze period (V_new < V_old), anchoring pubQpc at rtLastEvalQpc
	// guarantees monotonic forward pose (X_2 >= X_1) with zero backwards teleport.
	constexpr int64_t kFreq = 1000000LL;
	check(ResolveVehicleSubtickPublishQpc(1000000, 1002500, 992000, kFreq) == 1002500,
	      "vehicle subtick publishQpc did not advance to RenderThread +2.5ms frontier (#258/#538528)");
	check(ResolveVehicleSubtickPublishQpc(1000000, 1020000, 992000, kFreq) == 1000000,
	      "vehicle subtick publishQpc accepted implausible >8ms future frontier");
	check(ResolveVehicleSubtickPublishQpc(1000000, 998000, 1001000, kFreq) == 1001000,
	      "vehicle subtick publishQpc moved backwards below prevPubQpc");
	{
		// Exact #538528 f=93165 scenario: Exec 1 at T_wall + 2.5 ms (alpha=0.565, X1=5.65m),
		// then PreRender publishes at T_wall with period stretched 10ms -> 30ms (V_new < V_old).
		const int64_t prevPub = 996850, prevPer = 10000, wallNow = 1000000, eval1 = 1002500, nextPer = 30000;
		const float p0[3] = { 0.0f, 0.0f, 0.0f }, p1[3] = { 10.0f, 0.0f, 0.0f }, p2[3] = { 13.0f, 0.0f, 0.0f };
		const float a1 = static_cast<float>(eval1 - prevPub) / static_cast<float>(prevPer);
		float x1[3]{};
		InterpolateCameraTarget(18, p0, p1, 1.0f - a1, x1);
		const int64_t pubNew = ResolveVehicleSubtickPublishQpc(wallNow, eval1, prevPub, kFreq);
		const float uPrev = 1.0f - static_cast<float>(pubNew - prevPub) / static_cast<float>(prevPer);
		float ancPrev[3]{}, x2[3]{};
		InterpolateCameraTarget(18, p0, p1, uPrev, ancPrev);
		const float a2 = (eval1 > pubNew) ? (static_cast<float>(eval1 - pubNew) / static_cast<float>(nextPer)) : 0.0f;
		InterpolateCameraTarget(18, ancPrev, p2, 1.0f - a2, x2);
		check(x2[0] + 1e-4f >= x1[0], "post-freeze period stretch teleported camera backwards (#258/#538528)");
	}
	// #258/#607953: Entry origIdle when SubtickEngine flips active before any subtick has run has prevSubPeriod=0.
	// ResolveHandoffSubtickPeriodQpc must fall back to usePeriod (never 0) so Subtick #1 keeps exact uPrev carry
	// instead of snapping the camera +3m ahead of the vehicle.
	check(ResolveHandoffSubtickPeriodQpc(true, 0, 25000) == 25000,
	      "entry origIdle with keepSubTimeline=true and prevSubPeriod=0 seeded periodQpc=0 (#258/#607953)");
	check(ResolveHandoffSubtickPeriodQpc(true, 10000, 25000) == 10000,
	      "active subtick handoff lost live prevSubPeriod");
	check(ResolveHandoffSubtickPeriodQpc(false, 10000, 25000) == 25000,
	      "non-subtick handoff ignored usePeriod");
	// #258/#607953 (f=14049->14050, f=15189->15190): A 48ms Game+List stall advances CTimer::m_snTimeInMilliseconds
	// by 48ms on the next 6ms wall-dt subtick, then a 7ms PRE follows with uPrev=0.83. Both the 48ms physics step
	// and the carried prevSpan must survive into spanQpc so playback drains smoothly at 1.15x instead of warping 3.3x.
	constexpr int64_t kMaxValid = 250000LL;
	const int64_t step48 = ResolveSubtickGameStepQpc(48000, 6000, kNom100, 1000, kMaxValid, kFreq, false);
	check(step48 == 48000, "48ms post-stall physics step was compressed to realDt (#258/#607953)");
	const int64_t stepCap = ResolveSubtickGameStepQpc(180000, 6000, kNom100, 1000, kMaxValid, kFreq, false);
	check(stepCap == 100000, "extreme >100ms dtGame was not capped at GTA 100ms tick limit");
	const int64_t spanFollow = ResolveSubtickTravelSpanQpc(18, 7000, 0.83f, 48000, 14000, 7000, 1000, kMaxValid);
	check(spanFollow >= 46000 && spanFollow <= 47500,
	      "short PRE after 48ms step truncated carried prevSpan to 2*usePer (#258/#607953)");
	return failures;
}

int main()
{
	using namespace mc::input;
	const float prev[3] = {100.0f, 20.0f, 5.0f};
	const float curr[3] = {101.0f, 18.0f, 5.5f};
	const float next[3] = {102.0f, 16.0f, 6.0f};
	const float late = 1.0f - MapSmoothAlpha(2.0f);
	float target[3]{};
	constexpr int16_t vehicleModes[] = {3, 18, 22};
	for (int16_t mode : vehicleModes) {
		InterpolateCameraTarget(mode, prev, curr, 0.5f, target);
		assert(target[0] == 100.5f && target[1] == 19.0f && target[2] == 5.25f);

		// On a delayed tick the vehicle is still at curr. The next tick must start there too.
		float handoff[3]{};
		InterpolateCameraTarget(mode, prev, curr, late, handoff);
		InterpolateCameraTarget(mode, handoff, next, 1.0f, target);
		for (int axis = 0; axis < 3; ++axis) assert(target[axis] == curr[axis]);
	}

	InterpolateCameraTarget(4, prev, curr, late, target);
	for (int axis = 0; axis < 3; ++axis) assert(target[axis] == curr[axis]);
	return CheckHandoff();
}
