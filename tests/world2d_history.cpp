// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include <d3d9.h>
#include <d3d11.h>
#include <vector>
#include <utility>
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "d3d11.lib")

// Inspect the CPU history without creating a swap chain or depending on the desktop cursor.
#define private public
#include "gfx/world2d_reproj.h"
#undef private
#include "gfx/d3d11_device9.h"
#include "retained/motion_tracker.h"
#include "retained/local_live_pose.h"

namespace mc::gfx {
class AnchorRecorder {
public:
	MoonProjection moon{};
	void MarkMoonProjection(float x, float y) { moon = {0u, x, y}; }
	MoonProjection CurrentMoon() const { return moon; }
	uint32_t count = 0;
	World2DAnchor first{};
	void SubmitWorld2DAnchors(const D3DMATRIX &, const D3DMATRIX &, uint32_t, uint32_t,
	                          const World2DAnchor *anchors, uint32_t n)
	{
		count = n;
		if (n) first = anchors[0];
	}
};
}

#define ProxyD3D11Device9 AnchorRecorder
#include "retained/world2d_anchors.cpp"
#undef ProxyD3D11Device9
#include "gfx/world2d_reproj.cpp"

namespace mc {
Config g_cfg{};
std::atomic<bool> g_debugSessionActive{false};
bool IsRenderDumpActive() { return false; }
void DebugDumpLine(const char *, ...) {}
void DebugSessionRecordW2dEvent(uint8_t, bool, bool, float, float, float, float, uint32_t, uint32_t, uint32_t) {}
bool gfx::D3D11Executor::IsRhwPosAtZero(const D11VertexDecl9 *, DWORD) { return false; }
input::Camera1000Hz &input::Camera1000Hz::Instance() { static Camera1000Hz camera; return camera; }
uint32_t GetMaxFps() { return 0; }
bool IsGta10US() { return false; }
bool PatchTrampoline(uintptr_t, size_t, const uint8_t *, void *, void **, const char *) { return false; }
void LogInfo(const char *, ...) {}
}

namespace mc::retained {
bool HasLocalLivePose() { return false; }
bool HasLocalLivePoseForFrame(uint32_t) { return false; }
bool EvalLocalVehLiveDeltaForPoint(uint32_t, const float *, int64_t, float *) { return false; }
bool EvalLocalPedLiveDeltaForPoint(uint32_t, uint32_t, const float *, int64_t, float *) { return false; }
MotionTracker::MotionTracker() = default;
MotionTracker &MotionTracker::Instance() { static MotionTracker mt; return mt; }
static uint32_t g_testMatchMid = 0u;
static float    g_testMatchNeg[3]{};
bool MotionTracker::GetDeltaNegPos(uint32_t id, float out[3]) const { out[0] = static_cast<float>(id); out[1] = 0.0f; out[2] = 0.0f; return true; }
bool MotionTracker::GetDeltaNegPosAtPoint(uint32_t id, const float *, float out[3]) const
{
	if (id == g_testMatchMid && id != 0u) { memcpy(out, g_testMatchNeg, sizeof(g_testMatchNeg)); return true; }
	return GetDeltaNegPos(id, out);
}
bool MotionTracker::MotionIdMatchesVelocityAtPoint(uint32_t id, const float *, float dx, float dy, float dz) const
{
	return id != 0u && id == g_testMatchMid && (dx * (-g_testMatchNeg[0]) + dy * (-g_testMatchNeg[1]) + dz * (-g_testMatchNeg[2]) > 0.0f);
}
uint32_t MotionTracker::FindNearestMovingMotionIdByVelocity(float, float, float, float, float, float, float) const { return 0; }
bool IsLocalVehicleMotionId(uint32_t) { return false; }
bool MatchLocalPedSimPoint(const float *, bool, const float *, uint8_t &) { return false; }
}

int main()
{
	int failures = 0;
	auto check = [&](bool ok, const char *name) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", name); }
	};
	mc::g_cfg.cameraInterp = true;
	mc::g_cfg.simHz = 100;
	auto &collector = mc::retained::World2DAnchorCollector::Instance();
	collector.Install();
	mc::gfx::AnchorRecorder sink;
	D3DMATRIX identity{};
	identity._11 = identity._22 = identity._33 = identity._44 = 1.0f;
	auto submit = [&](uint32_t w = 1280) {
		sink.count = 0;
		collector.FinalizeAndSubmit(&sink, identity, identity, w, 720, 0.0f);
	};
	const float car[] = {0.25f, 0.25f, 3.0f};
	for (uint32_t tick = 1; tick <= 3; ++tick) {
		collector.RecordVehicleAnchor(car, 1.0f, 0);
		collector.RecordVehicleAnchor(car, 1.0f, tick);
		submit();
		check(sink.count == 1 && sink.first.negDeltaPos[0] == static_cast<float>(tick),
		      "deduplicate vehicle atomics only within the same frame");
	}
	for (uint32_t tick = 0; tick < 65536; ++tick) {
		collector.RecordVehicleAnchor(car, 1.0f, 7);
		submit();
		if (sink.count != 1 || sink.first.negDeltaPos[0] != 7.0f) {
			check(false, "vehicle survives grid generation wrap");
			break;
		}
	}
	auto label = [&](uint32_t width = 1280) {
		collector.RecordCalcScreenAnchor(0.0f, 0.0f, 5.0f, 200.0f, 150.0f, 5.0f);
		submit(width);
		check(sink.count == 1, "visible label submitted");
		return (sink.first.flags & 0x10u) != 0u;
	};
	check(!label() && label(), "preserve history between consecutive frames");
	collector.ResetFrame();
	check(!label(), "discard label history across a disabled frame");
	check(!label(1920), "discard screen positions across a viewport resize");
	collector.ResetFrame();
	// Remote/spectated tall scooter rider (#319/#432161): nametag z=13.4 above ped head z=13.2 inherits
	// velocity-verified ped motionId even when IsLocalVehicleMotionId is false and pivot > 1.5m below.
	{
		mc::retained::g_testMatchMid = 42u;
		mc::retained::g_testMatchNeg[0] = -0.18f; mc::retained::g_testMatchNeg[1] = 0.0f; mc::retained::g_testMatchNeg[2] = 0.0f;
		const float pedHead0[3] = { 1369.52f, 2904.2f, 12.25f };
		const float pedHead1[3] = { 1369.70f, 2904.2f, 12.25f };
		collector.RecordCalcScreenAnchor(1369.42f, 2904.2f, 13.4f, 640.0f, 240.0f, 4.5f);
		collector.RecordPedAnchor(pedHead0, 0.95f, 42u);
		submit();
		collector.RecordCalcScreenAnchor(1369.60f, 2904.2f, 13.4f, 640.0f, 240.0f, 4.5f);
		collector.RecordPedAnchor(pedHead1, 0.95f, 42u);
		submit();
		check(sink.count >= 1 && fabsf(sink.first.negDeltaPos[0] - (-0.18f)) < 1e-4f,
		      "moving scooter nametag inherits velocity-verified remote ped motionId");
		mc::retained::g_testMatchMid = 0u;
	}
	// Untracked moving CalcScreen anchor (mid==0) uses 2-tick consistent self-displacement + uPrev carry,
	// while stationary 3D labels stay at zero velocity.
	collector.ResetFrame();
	{
		auto submitU = [&](float uPrev) {
			sink.count = 0;
			collector.FinalizeAndSubmit(&sink, identity, identity, 1280, 720, uPrev);
		};
		collector.RecordCalcScreenAnchor(10.0f, 20.0f, 5.0f, 300.0f, 200.0f, 5.0f);
		submitU(0.0f);
		check(sink.count == 1 && sink.first.negDeltaPos[0] == 0.0f, "frame-1 untracked anchor has zero delta");
		collector.RecordCalcScreenAnchor(10.2f, 20.0f, 5.0f, 300.0f, 200.0f, 5.0f);
		submitU(0.0f);
		check(sink.count == 1 && sink.first.negDeltaPos[0] == 0.0f, "1-tick jump stays zero until 2nd consistent tick");
		collector.RecordCalcScreenAnchor(10.4f, 20.0f, 5.0f, 300.0f, 200.0f, 5.0f);
		submitU(0.5f);
		check(sink.count == 1 && fabsf(sink.first.negDeltaPos[0] - (-0.30f)) < 1e-4f,
		      "2-tick consistent moving anchor gets exact self-displacement + uPrev carry");
		// Stationary label stays strictly zero across ticks.
		collector.RecordCalcScreenAnchor(50.0f, 60.0f, 5.0f, 500.0f, 200.0f, 5.0f);
		submitU(0.5f);
		collector.RecordCalcScreenAnchor(50.0f, 60.0f, 5.0f, 500.0f, 200.0f, 5.0f);
		submitU(0.5f);
		check(sink.count == 1 && sink.first.negDeltaPos[0] == 0.0f && sink.first.negDeltaPos[1] == 0.0f,
		      "stationary anchor never gains synthetic velocity");
	}
	collector.Shutdown();

	static mc::gfx::World2DReproj render;
	render.m_active = render.m_hasPrevFrame = true;
	render.m_prevClusters.emplace_back();
	render.m_currClusters.emplace_back();
	render.m_matchedRects.emplace_back();
	render.ClearFrame();
	check(!render.m_hasPrevFrame && render.m_prevClusters.empty() && render.m_currClusters.empty() &&
	      render.m_matchedRects.empty(), "discard old HUD classifications and parent bars across a gap");
	// A rounded cap is outside the viewport but shares an edge with a visible HP bar.
	render.m_active = render.m_hasCalcScreenAnchors = true;
	render.m_vpW = 1920;
	render.m_vpH = 1080;
	render.m_anchorCount = 1;
	render.m_anchors[1].flags = mc::gfx::kW2DKindCalcScreen;
	render.m_anchors[1].screenPos[0] = 50.0f;
	render.m_anchors[1].screenPos[1] = 300.0f;
	const float bar[][4] = {
		{-9, 304, 0, 1}, {-2, 300, 0, 1}, {-2, 308, 0, 1}, {102, 300, 0, 1}, {102, 308, 0, 1},
	};
	const uint16_t indices[] = {0, 1, 2, 1, 2, 3, 2, 3, 4};
	// With no tag VB, TryUploadTags returns before touching the context.
	auto *ctx = reinterpret_cast<ID3D11DeviceContext *>(&render);
	uint32_t base = 0;
	render.TagIndexedDraw(ctx, reinterpret_cast<const uint8_t *>(bar), sizeof(bar), sizeof(bar[0]),
	                      reinterpret_cast<const uint8_t *>(indices), sizeof(indices), DXGI_FORMAT_R16_UINT,
	                      D3DPT_TRIANGLELIST, 3, 0, 0, 5, 0, true, identity, 0, 0, 1920, 1080, false, {}, base);
	check(render.m_scratchTags == std::vector<uint16_t>({1}), "indexed HP cap must move with the bar");
	render.TagNonIndexedDraw(ctx, reinterpret_cast<const uint8_t *>(bar), sizeof(bar), sizeof(bar[0]),
	                         D3DPT_TRIANGLESTRIP, 3, 0, true, identity, 0, 0, 1920, 1080, false, {}, base);
	check(render.m_scratchTags == std::vector<uint16_t>({1}), "strip HP cap must move with the bar");
	const auto oldHistory = render.m_currClusters.size();
	render.m_anchors[1].screenPos[0] = 0.0f;
	check(!render.TagNonIndexedDraw(ctx, reinterpret_cast<const uint8_t *>(bar), sizeof(bar), sizeof(bar[0]),
	                               D3DPT_TRIANGLELIST, 1, 0, true, identity, 0, 0, 1920, 1080, false, {}, base) &&
	      render.m_currClusters.size() == oldHistory, "fully offscreen UI must stay out of anchor history");
	float mirrored[5][4]{};
	for (unsigned i = 0; i < 5; ++i) {
		mirrored[i][0] = 1920.0f - bar[i][0];
		mirrored[i][1] = 500.0f + bar[i][1];
		mirrored[i][3] = 1.0f;
	}
	render.m_anchors[1].screenPos[0] = 1870.0f;
	render.m_anchors[1].screenPos[1] = 800.0f;
	render.m_scratchTags.clear();
	render.TagNonIndexedDraw(ctx, reinterpret_cast<const uint8_t *>(mirrored), sizeof(mirrored), sizeof(mirrored[0]),
	                         D3DPT_TRIANGLESTRIP, 3, 0, true, identity, 0, 0, 1920, 1080, false, {}, base);
	check(render.m_scratchTags == std::vector<uint16_t>({1}), "right edge HP cap must stay attached");

	// Real compact orthographic badges from Amazing #173505. Two candidate screen positions are simulated.
	using namespace mc::gfx;
	struct Piece {
		int l, r, t, b, n;
	};
	struct Badge {
		Piece parent, icon, text;
		float x, y, x2;
	};
	const Badge badges[] = {
	    {{845, 918, 305, 336, 178}, {854, 866, 315, 326, 2}, {870, 908, 316, 325, 12}, 882, 320, 860},
	    {{919, 993, 300, 331, 178}, {929, 940, 310, 321, 2}, {944, 984, 312, 320, 12}, 956, 310, 938},
	    {{923, 990, 274, 300, 178}, {932, 946, 281, 293, 2}, {950, 975, 283, 292, 10}, 956, 310, 938},
	};
	static World2DReproj r;
	r.m_active = r.m_hasPrevFrame = r.m_hasCalcScreenAnchors = true;
	r.m_simView = r.m_prevSimView = identity;
	r.m_vpW = 1920;
	r.m_vpH = 1080;
	r.m_anchorCount = 2;
	auto init = [&](Badge pair, float frameShift, bool proven = false) {
		r.m_matchedRects.clear();
		r.m_prevClusters.clear();
		r.m_currClusters.clear();
		for (unsigned i = 1; i <= 2; ++i) {
			auto &a = r.m_anchors[i];
			a.flags = kW2DKindCalcScreen | 0x10u;
			a.screenPos[0] = a.prevScreenPos[0] = (i == 1) ? pair.x : pair.x2;
			a.screenPos[1] = a.prevScreenPos[1] = pair.y;
		}
		for (auto p : {pair.parent, pair.icon, pair.text})
			r.m_prevClusters.push_back({(p.l + p.r) * 0.5f + frameShift, (p.t + p.b) * 0.5f, float(p.r - p.l),
			                            float(p.b - p.t), unsigned(p.n), uint8_t(proven && p.n == 2)});
	};
	auto draw = [&](Piece p, bool rhw = false, bool verts = false) {
		r.m_clusters.clear();
		r.m_clusters.push_back({float(p.l), float(p.t), float(p.r), float(p.b), unsigned(p.n), 0, 0});
		if (verts) {
			float cam[3]{};
			return r.MatchClusterToAnchor(r.m_clusters.back(), rhw, false, {}, false, cam, cam, true, nullptr);
		}
		r.MatchCurrentClusters(rhw, false, {}, 0, 0, 1920, 1080);
		return r.m_clusters.back().anchorId;
	};
	for (const auto &b : badges) {
		for (float shift : {0.0f, 2.0f}) {
			init(b, shift);
			const auto a = draw(b.parent);
			const auto i = draw(b.icon);
			const auto txt = draw(b.text);
			check(a == 1 && i == a && txt == a, "orthographic badge icon and glyphs follow parent");
		}
		init(b, 0.0f, true);
		check(draw(b.parent) == 1 && draw(b.icon) == 0, "known fixed HUD is never reattached");
		init(b, 0.0f);
		r.m_anchors[2].prevScreenPos[0] += 4.0f;
		check(draw(b.parent) == 1 && draw(b.icon) == 0, "stationary icon rejected for moving anchor");
		init(b, 0.0f);
		check(draw(b.parent) == 1 && draw(b.icon, false, true) == 2, "verts-only unaffected");
		init(b, 0.0f);
		check(draw(b.parent) == 1 && draw(b.icon, true) == 2, "RHW unaffected");
		init(b, 0.0f);
		check(draw(b.icon) == 2, "no parent keeps nearest anchor");
		init(b, 0.0f);
		check(draw(b.parent) == 1 && draw(b.text) == 1 && draw(b.icon) == 2,
		      "a stale parent cannot grab a later icon");
	}
	// Evolve RP (#429/#445788): 25x25 icon strictly inside a 31px-tall Ortho nametag pill matched a neighbouring Ped
	// anchor (anc=267) instead of inheriting the pill's anchor (anc=39) when sprinting straight toward the player.
	{
		const Badge ev{{786, 945, 364, 395, 306}, {789, 814, 367, 392, 2}, {820, 938, 370, 389, 40}, 865.0f, 380.0f, 801.0f};
		init(ev, 0.0f);
		r.m_anchors[2].flags = kW2DKindPed | 0x10u;
		const auto pAnc = draw(ev.parent);
		const auto iAnc = draw(ev.icon);
		check(pAnc == 1 && iAnc == pAnc,
		      "Evolve 25x25 embedded Ortho badge icon inherits parent anchor even against neighbouring Ped anchor");
	}
	// Evolve RP (#429/#449299): while running & rotating camera (movingOrtho, even panning across top-right),
	// embedded 25x25 icon must still coalesce onto the parent badge, and an exact Ped anchor directly under the
	// nametag must beat an unrelated CalcScreen anchor 100+ px away.
	{
		const Badge evMove{{1542, 1717, 158, 189, 346}, {1545, 1570, 161, 186, 2}, {1576, 1710, 164, 183, 40}, 1630.0f, 195.0f, 1558.0f};
		init(evMove, 0.0f);
		r.m_simCamPos[0] = 2.0f; // camMoved=true while panning
		// Shift previous clusters so this badge is proven moving (!isStaticHud && camMoved).
		for (auto &pc : r.m_prevClusters) { pc.cx -= 18.0f; pc.cy += 6.0f; }
		r.m_anchors[1].flags = kW2DKindPed | 0x10u;
		r.m_anchors[2].flags = kW2DKindPed | 0x10u;
		const auto pAnc = draw(evMove.parent);
		const auto iAnc = draw(evMove.icon);
		check(pAnc == 1 && iAnc == pAnc,
		      "moving Evolve Ortho nametag coalesces embedded icon onto parent even in top-right zone (#449299)");

		// Distant unrelated CalcScreen anchor 110px away must NOT hijack an Evolve nametag from its exact Ped anchor.
		r.m_matchedRects.clear();
		r.m_currClusters.clear();
		r.m_anchorCount = 2;
		r.m_anchors[1].flags = kW2DKindCalcScreen;
		r.m_anchors[1].screenPos[0] = 1520.0f; r.m_anchors[1].screenPos[1] = 175.0f; // 110px above box
		r.m_anchors[2].flags = kW2DKindPed;
		r.m_anchors[2].screenPos[0] = 1520.0f; r.m_anchors[2].screenPos[1] = 325.0f; // directly beneath box
		const auto badgeAnc = draw({1444, 1596, 281, 312, 296});
		check(badgeAnc == 2,
		      "exact Ped anchor beneath Evolve nametag beats distant unrelated CalcScreen anchor (#449299)");

		// Evolve RP (#429/#451576): static top-right Ortho HUD (Saint-Louis logo, fist, HP/armor bars) must NOT be
		// hijacked by a passing Ped anchor or distant CalcScreen anchor, nor chain-propagate to adjacent HUD widgets.
		r.m_matchedRects.clear();
		r.m_currClusters.clear();
		r.m_prevClusters.clear();
		r.m_hasPrevFrame = false;
		r.m_anchorCount = 2;
		r.m_anchors[1].flags = kW2DKindPed;
		r.m_anchors[1].screenPos[0] = 1830.0f; r.m_anchors[1].screenPos[1] = 80.0f;
		r.m_anchors[2].flags = kW2DKindCalcScreen;
		r.m_anchors[2].screenPos[0] = 1710.0f; r.m_anchors[2].screenPos[1] = 165.0f; // >24px away from both HUD boxes
		const auto hudLogoAnc = draw({1798, 1872, 0, 80, 2});
		const auto hudBarAnc  = draw({1635, 1763, 94, 130, 2});
		check(hudLogoAnc == 0 && hudBarAnc == 0,
		      "static Evolve top-right Ortho HUD must not be hijacked by Ped or distant CalcScreen anchors (#451576)");
		// Adjacent top-right HUD stars (1631..1740, 149..195) must not be grabbed by a CalcScreen anchor 10px outside.
		r.m_anchors[2].screenPos[0] = 1685.0f; r.m_anchors[2].screenPos[1] = 205.0f;
		check(draw({1631, 1676, 149, 195, 2}) == 0 && draw({1694, 1740, 149, 195, 2}) == 0,
		      "static top-right HUD star boxes reject nearby outside CalcScreen anchors (#455045)");

		// Evolve RP (#429/#455045): right-side sub-badge (1415..1431, 344..360) p=58 & icon (1418..1428, 347..357) p=2
		// strictly inside an anchored nametag (1276..1447, 329..360) p=282 must inherit parent anchor even when crossing x>0.72*W.
		r.m_matchedRects.clear();
		r.m_currClusters.clear();
		r.m_prevClusters.clear();
		r.m_hasPrevFrame = false;
		r.m_anchorCount = 1;
		r.m_anchors[1].flags = kW2DKindPed;
		r.m_anchors[1].screenPos[0] = 1310.0f; r.m_anchors[1].screenPos[1] = 395.0f; // >96px left of 1415..1431
		const auto ntParent = draw({1276, 1447, 329, 360, 282});
		const auto ntLeft   = draw({1279, 1304, 332, 357, 2});
		const auto ntRight  = draw({1415, 1431, 344, 360, 58});
		const auto ntRIcon  = draw({1418, 1428, 347, 357, 2});
		check(ntParent == 1 && ntLeft == 1 && ntRight == 1 && ntRIcon == 1,
		      "Evolve right-side sub-badge and icon inside anchored nametag inherit parent anchor across 0.72*W (#455045)");
		r.m_anchorCount = 2;
		r.m_simCamPos[0] = 0.0f;
		r.m_simView = r.m_prevSimView = identity;
		r.m_hasPrevFrame = true;
	}

	for (const auto [dx, dy] : {std::pair{157, 115}, std::pair{-766, 547}, std::pair{840, -205}}) {
		auto b = badges[0];
		for (auto part : {&b.parent, &b.icon, &b.text}) {
			part->l += dx;
			part->r += dx;
			part->t += dy;
			part->b += dy;
		}
		b.x += dx;
		b.x2 += dx;
		b.y += dy;
		init(b, 0.0f);
		check(draw(b.parent) == 1 && draw(b.icon) == 2,
		      "crosshair, radar and upper right HUD preserve independent anchors");
	}

	// Evolve RP 2D nametag outline + fill regression: two overlapping +/-1px passes near two close peds
	// must ALWAYS resolve to the exact same anchorId (both across separate draw calls and within one draw call).
	{
		r.m_matchedRects.clear();
		r.m_prevClusters.clear();
		r.m_currClusters.clear();
		r.m_hasPrevFrame = false;
		r.m_anchorCount = 2;
		r.m_anchors[1].flags = kW2DKindCalcScreen;
		r.m_anchors[1].screenPos[0] = 500.0f; r.m_anchors[1].screenPos[1] = 300.0f;
		r.m_anchors[2].flags = kW2DKindCalcScreen;
		r.m_anchors[2].screenPos[0] = 502.0f; r.m_anchors[2].screenPos[1] = 300.0f;
		// Separate RHW draw calls: black outline shifted -1px (closer to ped 1) and white fill shifted +1px (closer to ped 2).
		const uint16_t outlineAnc = draw({460, 540, 290, 306, 16}, true, false);
		const uint16_t fillAnc    = draw({462, 542, 291, 307, 16}, true, false);
		check(outlineAnc != 0u && outlineAnc == fillAnc,
		      "Evolve 2D nametag outline and fill across draw calls must lock to the same anchor");
		// Single batched draw call with 10 unrelated clusters between outline pass and fill pass (>8 window).
		r.m_matchedRects.clear();
		std::vector<float> vb;
		auto pushQuad = [&](float x0, float y0, float x1, float y1) {
			const float q[6][4] = {
				{x0, y0, 0, 1}, {x1, y0, 0, 1}, {x0, y1, 0, 1},
				{x1, y0, 0, 1}, {x1, y1, 0, 1}, {x0, y1, 0, 1},
			};
			for (const auto &v : q) vb.insert(vb.end(), v, v + 4);
		};
		pushQuad(460.0f, 290.0f, 540.0f, 306.0f); // outline pass
		for (int k = 0; k < 12; ++k) {
			const float ox = 80.0f + static_cast<float>(k) * 40.0f;
			pushQuad(ox, 100.0f, ox + 12.0f, 112.0f);
		}
		pushQuad(462.0f, 291.0f, 542.0f, 307.0f); // fill pass >8 clusters later
		uint32_t tagBase = 0u;
		auto *dummyCtx = reinterpret_cast<ID3D11DeviceContext *>(&r);
		r.TagNonIndexedDraw(dummyCtx, reinterpret_cast<const uint8_t *>(vb.data()),
		                    static_cast<uint32_t>(vb.size() * sizeof(float)), 16u,
		                    D3DPT_TRIANGLELIST, 28u, 0u, true, identity, 0, 0, 1920, 1080, false, {}, tagBase);
		const size_t fillFirstVert = static_cast<size_t>(13 * 6);
		check(r.m_scratchTags.size() > fillFirstVert &&
		      r.m_scratchTags[0] != 0u && r.m_scratchTags[0] == r.m_scratchTags[fillFirstVert],
		      "Evolve 2D nametag outline and fill inside one draw call (>8 clusters apart) must share one anchor");

		// SA-MP vOnly nametag + RHW HP bar regression (#489/#539131):
		// 1) Central integer-snapped ID3DXFont nametag must NOT be poisoned as provenHud on <2px float anchor drift.
		// 2) High-poly RHW HP bars directly below matched vOnly nametags (even near crosshair) inherit parent anchor.
		r.m_matchedRects.clear();
		r.m_prevClusters.clear();
		r.m_currClusters.clear();
		r.m_hasPrevFrame = true;
		r.m_simCamPos[0] = 0.05f;
		r.m_prevCamPos[0] = 0.0f;
		r.m_anchorCount = 2;
		r.m_anchors[1] = {};
		r.m_anchors[1].flags = kW2DKindCalcScreen | 0x10u;
		r.m_anchors[1].screenPos[0] = 612.85f; r.m_anchors[1].screenPos[1] = 436.0f;
		r.m_anchors[1].prevScreenPos[0] = 612.0f; r.m_anchors[1].prevScreenPos[1] = 436.0f;
		r.m_anchors[2] = {};
		r.m_anchors[2].flags = kW2DKindCalcScreen | 0x10u;
		r.m_anchors[2].screenPos[0] = 1016.0f; r.m_anchors[2].screenPos[1] = 524.0f;
		r.m_anchors[2].prevScreenPos[0] = 1016.0f; r.m_anchors[2].prevScreenPos[1] = 524.0f;
		r.m_prevClusters.push_back({ 612.5f, 436.5f, 135.0f, 11.0f, 128u, 0u });
		r.m_prevClusters.push_back({ 1016.0f, 524.0f, 100.0f, 12.0f, 180u, 0u });
		const uint16_t ntOutline = draw({545, 680, 431, 442, 128}, false, true);
		const uint16_t ntCenter  = draw({966, 1066, 518, 530, 180}, false, true);
		const uint16_t hpBar1    = draw({594, 629, 443, 447, 900}, true, false);
		const uint16_t hpBar2    = draw({1002, 1026, 531, 535, 600}, true, false);
		check(ntOutline == 1u && hpBar1 == 1u,
		      "central integer-snapped vOnly nametag avoids provenHud poisoning and locks its RHW HP bar (#489)");
		check(ntCenter == 2u && hpBar2 == 2u,
		      "RHW HP bar directly below matched vOnly nametag inherits anchor even near crosshair (#489)");
	}

	{
		using namespace mc::gfx;
		ID3D11Device *device = nullptr;
		ID3D11DeviceContext *warpCtx = nullptr;
		static World2DReproj sky;
		if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
		                            D3D11_SDK_VERSION, &device, nullptr, &warpCtx)) || !sky.Init(device)) return 1;
		D3D11_BUFFER_DESC desc{};
		sky.m_cbDelta->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		desc.BindFlags = 0;
		ID3D11Buffer *read = nullptr;
		if (FAILED(device->CreateBuffer(&desc, nullptr, &read))) return 1;
		sky.m_active = true;
		sky.m_anchorCount = 1;
		sky.m_simView = identity;
		sky.m_simProj = identity;
		sky.m_simProj._34 = 1;
		sky.m_simProj._44 = 0;
		collector.Install();
		mc::g_cfg.simHz = 20;
		sink.MarkMoonProjection(640, 360);
		collector.FinalizeAndSubmit(&sink, identity, sky.m_simProj, 1280, 720, 0);
		check(sink.count == 1 && sink.first.flags == kW2DKindMoon && sink.first.worldPos[2] == 1.0f,
		      "capture moon even when there are no name tags");
		sky.m_anchors[1] = sink.first;
		sink.moon = {};
		submit();
		check(sink.count == 0, "no stale moon between frames");
		collector.Shutdown();
		MoonLayers layers{};
		layers.Observe(32, true, false, D3DBLEND_SRCALPHA, D3DBLEND_ONE);
		layers.Observe(88, true, true, D3DBLEND_SRCALPHA, D3DBLEND_ONE);
		sky.BindMoonLayers(warpCtx, layers);
		check(sky.MoonTag(32) == UINT32_MAX, "partial moon is left alone");
		auto interrupted = layers;
		interrupted.Observe(120, true, true, D3DBLEND_SRCALPHA, D3DBLEND_INVSRCALPHA);
		interrupted.Observe(144, true, true, D3DBLEND_DESTALPHA, D3DBLEND_ONE);
		check(!interrupted.Complete(), "unexpected HUD cannot become a moon layer");
		layers.Observe(144, true, true, D3DBLEND_DESTALPHA, D3DBLEND_ONE);
		sky.BindMoonLayers(warpCtx, layers);
		check(sky.MoonTag(32) != UINT32_MAX && sky.MoonTag(32) == sky.MoonTag(88) &&
		      sky.MoonTag(88) == sky.MoonTag(144) && sky.MoonTag(152) == UINT32_MAX, "one shared tag, HUD excluded");
		auto delta = [&](const D3DMATRIX &view, float expected, const char *name) {
			sky.UploadDeltaCb(warpCtx, view, 1.0f, 0.5f, nullptr, 0u);
			warpCtx->CopyResource(read, sky.m_cbDelta);
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (FAILED(warpCtx->Map(read, 0, D3D11_MAP_READ, 0, &mapped))) { check(false, name); return; }
			const auto *d = static_cast<const float *>(mapped.pData);
			check(d[0] == 0 && d[1] == 0 && d[2] == 1 && fabsf(d[4] - expected) < 1e-5f &&
			      d[5] == 0 && d[6] == 1, name);
			warpCtx->Unmap(read, 0);
		};
		auto live = identity;
		live._41 = 6;
		delta(live, 0, "camera translation must not drag the moon between ticks");
		for (int step = 1; step <= 5; ++step) {
			const float yaw = step * 0.005f;
			live._11 = live._33 = cosf(yaw);
			live._31 = sinf(yaw);
			live._13 = -live._31;
			delta(live, tanf(yaw), "moon follows each render camera yaw, HUD stays put");
		}
		sky.m_anchors[1].worldPos[2] = 100.0f;
		sky.m_anchors[1].flags = kW2DKindVehicle;
		live = identity;
		live._41 = 6;
		delta(live, 0.06f, "translation remains active for vehicles");
		sky.ClearFrame();
		check(sky.MoonTag(32) == UINT32_MAX, "old offsets must not move next frame HUD");
		read->Release();
		sky.Shutdown();
		warpCtx->Release();
		device->Release();
	}
	return failures;
}
