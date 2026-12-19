// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include <d3d9.h>
#include <d3d11.h>
#include <vector>
#pragma comment(lib, "user32.lib")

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
bool PatchTrampoline(uintptr_t, size_t, const uint8_t *, void *, void **) { return false; }
void LogInfo(const char *, ...) {}
}

namespace mc::retained {
bool HasLocalLivePose() { return false; }
bool EvalLocalVehLiveDeltaForPoint(uint32_t, const float *, int64_t, float *) { return false; }
bool EvalLocalPedLiveDeltaForPoint(uint32_t, uint32_t, const float *, int64_t, float *) { return false; }
MotionTracker::MotionTracker() = default;
MotionTracker &MotionTracker::Instance() { static MotionTracker mt; return mt; }
bool MotionTracker::GetDeltaNegPos(uint32_t id, float out[3]) const { out[0] = static_cast<float>(id); return true; }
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
	collector.RecordCalcScreenAnchor(0.0f, 0.0f, 5.0f, 280.0f, 150.0f, 5.0f);
	collector.RecordCalcScreenAnchor(0.0f, 0.0f, 5.0f, 320.0f, 150.0f, 5.0f);
	submit(1920);
	check(label(1920) && sink.first.prevScreenPos[0] == 320.0f,
	      "preserve first history match when two anchors have zero distance");
	collector.RecordCalcScreenAnchor(0.6f, 0.0f, 5.0f, 240.0f, 150.0f, 5.0f);
	submit(1920);
	check((sink.first.flags & 0x10u) != 0u && sink.first.prevScreenPos[0] == 200.0f,
	      "preserve nonzero history matches across world grid cells");
	collector.Shutdown();

	static mc::gfx::World2DReproj render;
	render.m_active = render.m_hasPrevFrame = true;
	render.m_prevClusters.emplace_back();
	render.m_currClusters.emplace_back();
	render.m_matchedRects.emplace_back();
	render.ClearFrame();
	check(!render.m_hasPrevFrame && render.m_prevClusters.empty() && render.m_currClusters.empty() &&
	      render.m_matchedRects.empty(), "discard old HUD classifications and parent bars across a gap");
	return failures;
}
