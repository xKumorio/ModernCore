// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for GitHub Issue #9: At SimHz > 1:1, character stutters while running & FPS boost disappears.
// Exercises:
//   1. Real subtick_policy.h pacing on #74784 CPU-bound driving (SimHz=110, effPedHz=100, origIdle=15-18.5ms)
//      and SimHz=100/PedTick=100 CPU-bound frames (no 25-40 Hz collapse or 8-12ms dead sleep).
//   2. Real D3D11Executor + VsFfp3D + RetainedGpuRenderer motion table on D3D11 WARP:
//      - Coalesced dynamic VB primitives across SetPassthroughMotion boundary must NOT inherit new motionId.
//      - Empty-motion Sim frame must reset MotionDeltaCount() to 1 (never leak prior frame's deltas).
//      - Pure passthrough >128 distinct ambient/light states (#74711 vsFrameSlots overflow) must fit without cap thrash.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

#include "core/config.h"
#include "core/debug_diag.h"
#include "core/debug_session.h"
#include "core/debug_session_cam_deep.h"
#include "core/log.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/shader_cache.h"
#include "input/camera_1000hz.h"
#include "retained/capture_policy.h"
#include "retained/local_live_pose.h"
#include "sim/subtick_policy.h"

namespace mc {

Config g_cfg{};
std::atomic<bool> g_debugSessionActive{ false };
const char *PluginDir() { return ""; }
const wchar_t *PluginDirW() { return L""; }
void LogInfo(const char *, ...) {}
void LogWarn(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "  [LogWarn] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
	va_end(ap);
}
void LogError(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "  [LogError] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
	va_end(ap);
}
void AppendModForAddr(char *, size_t, uintptr_t) {}
uint32_t SentinelQueryFreeVaMB() { return 0u; }
DiagCounters &Diag() { static DiagCounters d{}; return d; }

bool ShouldLogAnomaly(std::atomic<uint32_t> &, uint32_t) { return false; }
bool DebugDumpBeginRenderExec(uint32_t, bool) { return false; }
void DebugDumpLine(const char *, ...) {}
void DebugSessionRecordExecInfo(const DebugExecSnapshot &) {}
void DebugSessionRecordGpu(uint32_t, uint32_t, const double *, bool) {}
void DebugSessionRecordExecSlow(uint32_t, bool, float, float, uint32_t, float, uint32_t, float, uint32_t, float, float, float, float, uint32_t, uint32_t) {}
void DebugSessionRecordMsaaFrame(uint32_t, bool, uint32_t, uint32_t) {}
void DebugSessionRecordBlitGamma() {}
void DebugSessionRecordCfReject(uint32_t, const char *) {}
void DebugSessionRecordClInvalidation(uint32_t, const char *) {}
void DebugSessionRecordPassthrough(bool, bool, bool, bool, bool) {}
void DebugSessionRecordVisualDraw(bool, uint32_t, uint32_t, float, float, uint32_t, uint8_t, bool, bool, bool) {}
void DebugDeepRecordClSkip(uint8_t) {}

namespace input {
Camera1000Hz &Camera1000Hz::Instance() { static Camera1000Hz s; return s; }
} // namespace input

namespace retained {
bool HasLocalLivePose() { return false; }
bool HasLocalLivePoseForFrame(uint32_t) { return false; }
bool ReadLocalVehicleLiveDeltaOnly(uint32_t, LiveRigidDelta &, int64_t) { return false; }
bool ReadLocalPedLiveBoneDeltaOnly(uint32_t, uint32_t, float[3], int64_t) { return false; }
void BeginRtLocalLivePoseFrame(int64_t, uint32_t) {}
bool ReadLocalAttachLiveDeltas(uint32_t, LiveAttachBatch &, int64_t) { return false; }
bool ReadLocalVehicleLiveDelta(uint32_t, uint32_t[kMaxLocalMotionSlots], uint32_t &, LiveRigidDelta &, int64_t) { return false; }
bool ReadLocalTrailerLiveDelta(uint32_t, uint32_t *, uint32_t &, LiveRigidDelta &, int64_t) { return false; }
} // namespace retained

namespace gfx {
void RawByteBufRecycle(uint8_t *, size_t) noexcept { std::abort(); }
bool ShaderCacheLookup(const char *, size_t, const char *, const char *, std::vector<uint8_t> &) { return false; }
void ShaderCacheStore(const char *, size_t, const char *, const char *, const std::vector<uint8_t> &) {}
void ShaderCacheFlush() {}

void TexArrayPool::Shutdown() {}
ID3D11ShaderResourceView *TexArrayPool::BuildMippedCopy(ID3D11ShaderResourceView *, uint32_t, uint32_t) { return nullptr; }
void D11Texture9::DropWorldMips(bool) {}
void TexArrayPool::SetMipGenPipeline(ID3D11VertexShader *, ID3D11PixelShader *, ID3D11SamplerState *, ID3D11BlendState *, ID3D11DepthStencilState *, ID3D11RasterizerState *) {}

// Minimal RetainedGpuRenderer harness that initializes the REAL motion delta GPU ring via InitMotionResources()
// and delegates BeginFrame motion state so WARP tests exercise real VsFfp3D t7 passthrough motion!
bool RetainedGpuRenderer::Init(ID3D11Device *dev, ID3D11DeviceContext *ctx, bool isVirtualGpu, bool, bool, uint32_t, bool)
{
	m_dev = dev;
	m_ctx = ctx;
	m_useDefaultSrvRing = isVirtualGpu;
	m_ringCount = isVirtualGpu ? 2u : kRingCount;
	m_ringIdx = 0u;
	return InitMotionResources();
}
void RetainedGpuRenderer::Shutdown() { ShutdownMotionResources(); }
void RetainedGpuRenderer::SetNextBatchRawEnv(const RetainedFrameEnv &, bool) {}
void RetainedGpuRenderer::BindWorldLights(const WorldLightFrame &, uint32_t, bool) {}
void RetainedGpuRenderer::BeginReplayClRecord() {}
bool RetainedGpuRenderer::EndReplayClRecord(bool &, float[3]) { return true; }
bool RetainedGpuRenderer::UpdateReplayClFrameCbs(ID3D11DeviceContext *, const D3DMATRIX *, float, float, bool, uint32_t, uint32_t *) { return true; }
void RetainedGpuRenderer::FlushPrepSkipUploads() {}
bool RetainedGpuRenderer::IsReplayViewInWideGuard(const D3DMATRIX &, float) const { return true; }
void RetainedGpuRenderer::UploadMeshVerts(uint32_t, const CanonicalRigidVertex *, uint32_t) {}
void RetainedGpuRenderer::UploadMeshIndices(uint32_t, const uint32_t *, uint32_t) {}
void RetainedGpuRenderer::UploadSkinnedVerts(uint32_t, const CanonicalSkinnedVertex *, uint32_t) {}
void RetainedGpuRenderer::UploadSkinnedIndices(uint32_t, const uint32_t *, uint32_t) {}
void RetainedGpuRenderer::EvictTexture(uint64_t) {}
void RetainedGpuRenderer::TrimPools(bool) {}
void RetainedGpuRenderer::BeginFrame(uint32_t frameSeq, bool isReplay, float subTickAlpha, bool hasLiveView)
{
	m_curFrameSeq = frameSeq;
	m_curIsReplay = isReplay;
	m_curHasLiveView = hasLiveView;
	m_subTickBackAlpha = (subTickAlpha < 0.0f) ? 1.0f : ((subTickAlpha > 1.0f) ? 0.0f : (1.0f - subTickAlpha));
	if (!isReplay) {
		m_ringIdx = (m_ringIdx + 1u) % m_ringCount;
		ResetMotionDeltas();
		m_motionBufDiscarded = false;
	}
}
void RetainedGpuRenderer::InvalidateCache() {}
void RetainedGpuRenderer::ExecuteBatch(const RetainedFrameEnv &, const RetainedDrawSubmit *, uint32_t,
                                       ID3D11RenderTargetView *, ID3D11DepthStencilView *, ID3D11ShaderResourceView *, bool, uint32_t) {}
void RetainedGpuRenderer::ExecuteSkinnedBatch(const RetainedFrameEnv &, const SkinnedDrawSubmit *, uint32_t,
                                              const float *, uint32_t, bool, uint32_t) {}
void RetainedGpuRenderer::ExecuteIm3DBatch(const RetainedFrameEnv &, const WorldIm3DVertex *, uint32_t,
                                           const uint32_t *, uint32_t, const Im3DDrawSubmit *, uint32_t, bool, uint32_t) {}

bool WorldTextGpuRenderer::Init(ID3D11Device *, bool) { return false; }
void WorldTextGpuRenderer::Shutdown() {}
void WorldTextGpuRenderer::Draw(ID3D11DeviceContext *, const D3DMATRIX &, const D3DMATRIX &, uint32_t, uint32_t,
	                            const WorldTextAnchor *, uint32_t, float, uint64_t, bool, bool *, bool *, const char *,
	                            const WorldTextLiveMotion *) {}
void WorldTextGpuRenderer::UpdateReplayClCb(ID3D11DeviceContext *, const D3DMATRIX &, const D3DMATRIX &,
                                            uint32_t, uint32_t, float, uint32_t *, const WorldTextLiveMotion *) {}
uint32_t WorldTextGpuRenderer::PedBoneSlots(uint8_t[4]) const { return 0u; }

bool HbaoPass::Init(ID3D11Device *) { return false; }
void HbaoPass::Shutdown() {}
void HbaoPass::ReleaseTargets() {}
void HbaoPass::Apply(ID3D11DeviceContext *, ID3D11RenderTargetView *, ID3D11DepthStencilView *, ID3D11ShaderResourceView *,
                     const D3DVIEWPORT9 &, uint32_t, uint32_t, const D3DMATRIX &, float, uint32_t, float, bool, bool *, bool *, bool) {}
void HbaoPass::UpdateReplayClCbs(ID3D11DeviceContext *, float, bool, uint32_t *) {}

bool World2DReproj::Init(ID3D11Device *) { return false; }
void World2DReproj::Shutdown() {}
void World2DReproj::BindMoonLayers(ID3D11DeviceContext *, const MoonLayers &) {}
void World2DReproj::BeginSimFrame(const CmdWorld2DAnchors *, const World2DAnchor *, uint32_t) {}
void World2DReproj::ClearFrame() {}
bool World2DReproj::TagIndexedDraw(ID3D11DeviceContext *, const uint8_t *, uint32_t, uint32_t, const uint8_t *, uint32_t, DXGI_FORMAT,
                                   uint32_t, uint32_t, int32_t, uint32_t, uint32_t, uint32_t, bool, const D3DMATRIX &,
                                   uint32_t, uint32_t, uint32_t, uint32_t, bool, const RECT &, uint32_t &) { return false; }
bool World2DReproj::TagNonIndexedDraw(ID3D11DeviceContext *, const uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                      bool, const D3DMATRIX &, uint32_t, uint32_t, uint32_t, uint32_t, bool, const RECT &, uint32_t &) { return false; }
bool World2DReproj::TagVertsOnlyDraw(ID3D11DeviceContext *, const uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t,
                                     bool, const D3DMATRIX &, uint32_t, uint32_t, uint32_t, uint32_t, bool, const RECT &, uint32_t &) { return false; }
void World2DReproj::UploadDeltaCb(ID3D11DeviceContext *, const D3DMATRIX &, float, float, uint32_t *, uint32_t) {}

void D3D11Executor::TryTagW2dIndexed(const uint8_t *, uint32_t, uint32_t, const uint8_t *, uint32_t, DXGI_FORMAT, D3DPRIMITIVETYPE, uint32_t, int32_t, uint32_t, uint32_t, uint32_t, uint32_t &outTagBase) { outTagBase = UINT32_MAX; }
void D3D11Executor::TryTagW2dVertsOnly(const uint8_t *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t &outTagBase) { outTagBase = UINT32_MAX; }
void D3D11Executor::TryTagW2dNonIndexed(const uint8_t *, uint32_t, uint32_t, D3DPRIMITIVETYPE, uint32_t, uint32_t, uint32_t &outTagBase) { outTagBase = UINT32_MAX; }
void D3D11Executor::BindW2dTagVb(uint32_t) {}
void D3D11Executor::UnbindW2dTagVb() {}
} // namespace gfx
} // namespace mc

#include "../src/gfx/retained_motion_gpu.cpp"
#include "../src/gfx/d3d11_shaders.cpp"
#include "../src/gfx/d3d11_shader_transpile.cpp"
// Restrict fault injection to the frame storage, leaving the rest of the test process intact.
static bool g_failFrameStorage = false;
static unsigned g_failInitialAllocation = 0;
static void *AllocateFrameStorage(size_t bytes)
{
	if (g_failFrameStorage || (g_failInitialAllocation && --g_failInitialAllocation == 0)) return nullptr;
	return std::malloc(bytes);
}
#define malloc(bytes) AllocateFrameStorage(bytes)
#define realloc(ptr, bytes) (g_failFrameStorage ? nullptr : std::realloc(ptr, bytes))
#include "../src/gfx/d3d11_cmd_buffer.cpp"
#undef realloc
#undef malloc
#include "../src/gfx/d3d11_cmd_stream.cpp"
#include "../src/gfx/d3d11_exec_fault.cpp"
#include "../src/gfx/render_fault.cpp"
#include "../src/gfx/d3d11_exec_init.cpp"
#include "../src/gfx/d3d11_exec_bind.cpp"
#include "../src/gfx/d3d11_exec_retained.cpp"
#include "../src/gfx/d3d11_hud_cache.cpp"
#define kMaxFanTris kMaxFanTrisSnap
#include "../src/gfx/d3d11_buf_snapshot.cpp"
#undef kMaxFanTris
#include "../src/gfx/d3d11_replay_cl.cpp"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap; va_start(ap, fmt);
		fprintf(stderr, "[FAIL] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
		va_end(ap);
	}
}

struct SimRunResult {
	int    fullFrames    = 0;
	int    subTicks      = 0;
	double avgSimHz      = 0.0;
	double avgPedHz      = 0.0;
	double kernelSleepMs = 0.0;
};

SimRunResult SimulateSubtick(uint32_t simHz, uint32_t effPedHz, int64_t origIdleUs, int64_t subTickUs)
{
	constexpr int64_t kQpcFreq         = 10000000LL;
	constexpr int64_t kMinSafeUs       = 1015LL;
	constexpr int64_t kRenderHeadroomUs = 350LL;
	const int64_t minSafeTicks   = (kQpcFreq * kMinSafeUs) / 1000000LL;
	const int64_t renderHeadroom = (kQpcFreq * kRenderHeadroomUs) / 1000000LL;
	const int64_t renderInterval = kQpcFreq / static_cast<int64_t>(simHz);
	const int64_t simInterval    = (std::max)(minSafeTicks, kQpcFreq / static_cast<int64_t>(effPedHz));
	const int64_t gridInterval   = (std::min)(simInterval, renderInterval);
	const int     maxSubticks    = (std::min)(64, (std::max)(2, static_cast<int>(effPedHz / simHz) + 2));
	const int64_t endQpc         = kQpcFreq; // 1.0s

	int64_t nowQpc = 0, nextSimQpc = 0, nextRenderQpc = 0, lastTimerQpc = 0;
	int64_t lastFullDurQpc = 0, emaSubDurQpc = 0, kernelSleepQpc = 0;
	int simTicksSinceR = 0;
	uint8_t heavySubProbe = 0u;
	bool overduePlayerWindow = false;
	SimRunResult res{};

	while (nowQpc < endQpc) {
		const auto step = mc::sim::DecideSubtickStep(
			nowQpc, nextSimQpc, nextRenderQpc, lastTimerQpc, minSafeTicks,
			gridInterval, renderInterval, emaSubDurQpc, renderHeadroom, simTicksSinceR, maxSubticks, overduePlayerWindow);
		if (step.waitTargetQpc > nowQpc) {
			const int64_t rem = step.waitTargetQpc - nowQpc;
			const auto plan = mc::sim::ComputePacerWaitPlan(rem, kQpcFreq, true);
			if (plan.shouldSleep) kernelSleepQpc += (rem - plan.spinGuardQpc);
			nowQpc = step.waitTargetQpc;
		}
		if (step.dueForRender) {
			const int64_t tStart = nowQpc;
			lastTimerQpc = tStart;
			simTicksSinceR = 0;
			nowQpc += (kQpcFreq * origIdleUs) / 1000000LL;
			const int64_t tEnd = nowQpc;
			lastFullDurQpc = tEnd - tStart;
			++res.fullFrames;
			overduePlayerWindow = mc::sim::AdvanceSubtickAfterFullIdle(
				true, effPedHz, simHz, simHz, kQpcFreq,
				tStart, tEnd, lastFullDurQpc, simInterval, renderInterval, gridInterval,
				minSafeTicks, renderHeadroom, emaSubDurQpc, heavySubProbe,
				nextRenderQpc, nextSimQpc);
		} else {
			const int64_t simStart = nowQpc;
			lastTimerQpc = simStart;
			nowQpc += (kQpcFreq * subTickUs) / 1000000LL;
			emaSubDurQpc = mc::sim::UpdateSubtickEmaDur(emaSubDurQpc, nowQpc - simStart, renderInterval, kQpcFreq);
			++simTicksSinceR;
			++res.subTicks;
			nextSimQpc = (simStart - nextSimQpc > gridInterval / 2LL) ? (simStart + gridInterval) : (nextSimQpc + gridInterval);
		}
	}
	res.avgSimHz      = static_cast<double>(res.fullFrames);
	res.avgPedHz      = static_cast<double>(res.fullFrames + res.subTicks);
	res.kernelSleepMs = static_cast<double>(kernelSleepQpc) * 1000.0 / static_cast<double>(kQpcFreq);
	return res;
}

void TestCaptureHookInstallPolicy()
{
	// Root Cause A (#74711): RetainedStatic=0, RetainedDynamic=0, RetainedIm3D=0 MUST still install
	// leaf/skin/vehicle/clump/Im3D/HUD/radar hooks so MotionTracker, World2D, and HUD suppression work at SimHz > 1:1,
	// while draw-time Retained capture stays disabled until toggled on.
	const mc::DegradeLevel l4 = mc::DegradeLevel::kL4UniversalUltra;
	const mc::DegradeLevel l3 = mc::DegradeLevel::kL3CoupledRetained;
	const mc::DegradeLevel l2 = mc::DegradeLevel::kL2Passthrough;

	Check(mc::retained::ShouldInstallLeafCaptureHooks(true, l4, true),
	      "LeafCapture hooks must install at L4 regardless of RetainedStatic=0");
	Check(mc::retained::ShouldInstallDynamicEntityHooks(true, l3, true),
	      "Car/Skin hooks must install at L3 regardless of RetainedDynamic=0");
	Check(mc::retained::ShouldInstallIm3DHooks(true, l4),
	      "Im3D/HUD/Radar hooks must install at L4 regardless of RetainedIm3D=0");

	Check(!mc::retained::ShouldInstallLeafCaptureHooks(false, l4, true),
	      "LeafCapture hooks must not install if RetainedGpuRenderer is not ready");
	Check(!mc::retained::ShouldInstallLeafCaptureHooks(true, l2, true),
	      "LeafCapture hooks must not install below L3");
	Check(!mc::retained::ShouldInstallLeafCaptureHooks(true, l4, false),
	      "LeafCapture hooks must not install on non-1.0-US GTA binaries");
	Check(!mc::retained::ShouldInstallIm3DHooks(true, l2),
	      "Im3D hooks must not install below L3");

	Check(!mc::retained::ShouldCaptureBuildingStatic(false, l4),
	      "Building static capture must stay off when RetainedStatic=0");
	Check(!mc::retained::ShouldCaptureDynamicRigid(true, false, l4),
	      "Dynamic rigid capture must stay off when RetainedDynamic=0");
	Check(!mc::retained::ShouldCaptureSkinnedPed(false, l4),
	      "Skinned ped capture must stay off when RetainedDynamic=0");
	Check(!mc::retained::ShouldCaptureIm3D(false, l4),
	      "Im3D batch capture must stay off when RetainedIm3D=0");
	Check(mc::retained::ShouldCaptureBuildingStatic(true, l3) &&
	      mc::retained::ShouldCaptureDynamicRigid(true, true, l3) &&
	      mc::retained::ShouldCaptureSkinnedPed(true, l3) &&
	      mc::retained::ShouldCaptureIm3D(true, l3),
	      "All Retained capture paths must activate when config flags are enabled at >= L3");
}

void TestIssue74784DrivingCpuBoundSimHzCollapse()
{
	// #74784 exact driving case: SimHz=110, PedTick=300 (capped to 100 in vehicle), origIdle=15.0ms, subtick=2.0ms.
	// Unpatched DecideSubtickStep slept until nextSimAt (+10.1ms) past nextRenderQpc (+4.5ms) -> Sim=39.8 Hz, sleep=310ms/s!
	const SimRunResult r1 = SimulateSubtick(110u, 100u, 15000LL, 2000LL);
	Check(r1.avgSimHz >= 50.0,
	      "#74784 driving (15ms idle): SimHz collapsed to %.1f Hz (expected >= 50 Hz, sleep=%.1f ms/s)",
	      r1.avgSimHz, r1.kernelSleepMs);
	Check(r1.avgPedHz >= 95.0,
	      "#74784 driving (15ms idle): PedHz=%.1f Hz (expected >= 95 Hz)", r1.avgPedHz);
	Check(r1.kernelSleepMs <= 50.0,
	      "#74784 driving (15ms idle): dead kernel sleep=%.1f ms/s (expected <= 50 ms/s)", r1.kernelSleepMs);

	// #74784 heavy driving case: SimHz=110, effPedHz=100, origIdle=18.5ms (>= 2*renderInterval), subtick=3.5ms.
	// Unpatched AdvanceSubtickAfterFullIdle set wantWin=22ms -> Sim=24.7 Hz, sleep=340ms/s!
	const SimRunResult r2 = SimulateSubtick(110u, 100u, 18500LL, 3500LL);
	Check(r2.avgSimHz >= 40.0,
	      "#74784 heavy driving (18.5ms idle): SimHz collapsed to %.1f Hz (expected >= 40 Hz, sleep=%.1f ms/s)",
	      r2.avgSimHz, r2.kernelSleepMs);
	Check(r2.avgPedHz >= 80.0,
	      "#74784 heavy driving (18.5ms idle): PedHz=%.1f Hz (expected >= 80 Hz)", r2.avgPedHz);
	Check(r2.kernelSleepMs <= 50.0,
	      "#74784 heavy driving (18.5ms idle): dead kernel sleep=%.1f ms/s (expected <= 50 ms/s)", r2.kernelSleepMs);

	// CPU-bound SimHz=100 / PedTick=100 (origIdle=20.5ms, subtick=2.0ms): must NOT stall 22ms/frame down to 23.5 Hz.
	const SimRunResult r3 = SimulateSubtick(100u, 100u, 20500LL, 2000LL);
	Check(r3.avgSimHz >= 40.0,
	      "CPU-bound 100/100 (20.5ms idle): SimHz collapsed to %.1f Hz (expected >= 40 Hz, sleep=%.1f ms/s)",
	      r3.avgSimHz, r3.kernelSleepMs);
	Check(r3.avgPedHz >= 80.0,
	      "CPU-bound 100/100 (20.5ms idle): PedHz=%.1f Hz (expected >= 80 Hz)", r3.avgPedHz);
}

struct Bgra8 { uint8_t b, g, r, a; };
struct PosColVert { float x, y, z; uint32_t diffuse; };

D3DMATRIX MakeIdentity()
{
	D3DMATRIX m{};
	m._11 = m._22 = m._33 = m._44 = 1.0f;
	return m;
}

D3DMATRIX MakeLookAtOrigin(float camZ)
{
	D3DMATRIX v = MakeIdentity();
	v._43 = -camZ; // camera at (0, 0, camZ) looking down +Z -> world point (x,y,z) maps to (x,y,z - camZ)
	return v;
}

D3DMATRIX MakePerspective(float nearZ, float farZ)
{
	// Simple LH perspective: x_clip = x / z, y_clip = y / z, z_clip in [0..1]
	D3DMATRIX p{};
	p._11 = 1.0f;
	p._22 = 1.0f;
	p._33 = farZ / (farZ - nearZ);
	p._34 = 1.0f;
	p._43 = -(nearZ * farZ) / (farZ - nearZ);
	return p;
}

void EmitQuadVerts(std::vector<PosColVert> &out, float cx, float cy, float z, float halfW, uint32_t argb)
{
	const float x0 = cx - halfW, x1 = cx + halfW, y0 = cy - halfW, y1 = cy + halfW;
	out.push_back({ x0, y1, z, argb });
	out.push_back({ x1, y1, z, argb });
	out.push_back({ x1, y0, z, argb });
	out.push_back({ x0, y1, z, argb });
	out.push_back({ x1, y0, z, argb });
	out.push_back({ x0, y0, z, argb });
}

void TestWarpPassthroughMotionAndSlots()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	const D3D_FEATURE_LEVEL fls[2] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0u, fls, 2u, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "WARP D3D11CreateDevice failed (hr=0x%08X)", static_cast<unsigned>(hr));
	if (!dev || !ctx) return;

	mc::gfx::D3D11Executor exec;
	Check(exec.Init(dev, ctx), "D3D11Executor::Init failed on WARP");

	constexpr UINT kW = 64u, kH = 64u;
	D3D11_TEXTURE2D_DESC ctd{ kW, kH, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u },
	                          D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
	D3D11_TEXTURE2D_DESC dtd{ kW, kH, 1u, 1u, DXGI_FORMAT_R32_TYPELESS, { 1u, 0u },
	                          D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0u, 0u };
	D3D11_TEXTURE2D_DESC std{ kW, kH, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, { 1u, 0u },
	                          D3D11_USAGE_STAGING, 0u, D3D11_CPU_ACCESS_READ, 0u };
	ID3D11Texture2D *colorTex = nullptr, *depthTex = nullptr, *stageTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;
	dev->CreateTexture2D(&ctd, nullptr, &colorTex);
	dev->CreateTexture2D(&dtd, nullptr, &depthTex);
	dev->CreateTexture2D(&std, nullptr, &stageTex);
	dev->CreateRenderTargetView(colorTex, nullptr, &rtv);
	D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
	dsvd.Format = DXGI_FORMAT_D32_FLOAT;
	dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
	dev->CreateDepthStencilView(depthTex, &dsvd, &dsv);

	auto readPixel = [&](UINT x, UINT y) -> Bgra8 {
		ctx->CopyResource(stageTex, colorTex);
		D3D11_MAPPED_SUBRESOURCE ms{};
		Bgra8 px{ 0, 0, 0, 0 };
		if (SUCCEEDED(ctx->Map(stageTex, 0, D3D11_MAP_READ, 0, &ms))) {
			const auto *row = static_cast<const uint8_t *>(ms.pData) + y * ms.RowPitch;
			memcpy(&px, row + x * 4u, 4u);
			ctx->Unmap(stageTex, 0);
		}
		return px;
	};

	const D3DMATRIX ident = MakeIdentity();
	const D3DMATRIX view  = MakeLookAtOrigin(1.0f); // cam at (0,0,1), non-identity so useLiveView activates
	const D3DMATRIX proj  = MakePerspective(0.5f, 100.0f);
	const D3DVIEWPORT9 vp{ 0u, 0u, kW, kH, 0.0f, 1.0f };

	// Create a dynamic VB holding 2 quads (12 vertices):
	// Quad 0 (RED): centered at (-2.0, 0, 5.0 -> zView=4.0), motionId = 0 (static, must stay at left quarter x=16!)
	// Quad 1 (GREEN): centered at (0.0, 0, 5.0 -> zView=4.0), motionId = 1 with negDeltaPos=(+2.0, 0, 0) (shifts to right quarter x=48 on Replay alpha=0!)
	std::vector<PosColVert> verts;
	EmitQuadVerts(verts, -2.0f, 0.0f, 5.0f, 0.6f, 0xFFFF0000u); // RED
	EmitQuadVerts(verts,  0.0f, 0.0f, 5.0f, 0.6f, 0xFF00FF00u); // GREEN
	D3D11_BUFFER_DESC vbd{ static_cast<UINT>(verts.size() * sizeof(PosColVert)), D3D11_USAGE_DYNAMIC,
	                       D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0u, 0u };
	ID3D11Buffer *dynVb = nullptr;
	dev->CreateBuffer(&vbd, nullptr, &dynVb);

	auto emitCommonSetup = [&](mc::gfx::FrameCmdBuffer &cmd, uint32_t seq, uint32_t lighting) {
		cmd.Reset(seq);
		cmd.Emit(mc::gfx::CmdOp::SetTargets, mc::gfx::CmdSetTargets{ rtv, dsv, nullptr, nullptr, kW, kH });
		cmd.Emit(mc::gfx::CmdOp::SetViewport, mc::gfx::CmdSetViewport{ vp });
		cmd.Emit(mc::gfx::CmdOp::Clear, mc::gfx::CmdClear{ rtv, dsv, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000u, 1.0f, 0u, 0u, {} });
		cmd.Emit(mc::gfx::CmdOp::SetTransform, mc::gfx::CmdSetTransform{ D3DTS_WORLD, ident });
		cmd.Emit(mc::gfx::CmdOp::SetTransform, mc::gfx::CmdSetTransform{ D3DTS_VIEW, view });
		cmd.Emit(mc::gfx::CmdOp::SetTransform, mc::gfx::CmdSetTransform{ D3DTS_PROJECTION, proj });
		cmd.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ D3DRS_LIGHTING, lighting });
		cmd.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ D3DRS_CULLMODE, D3DCULL_NONE });
		cmd.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ D3DRS_ZENABLE, 1u });
		cmd.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ D3DRS_ZWRITEENABLE, 1u });
		cmd.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ D3DRS_COLORVERTEX, 1u });
		cmd.Emit(mc::gfx::CmdOp::SetFvf, mc::gfx::CmdSetU32{ 0u, D3DFVF_XYZ | D3DFVF_DIFFUSE });
		const uint32_t vbBytes = static_cast<uint32_t>(verts.size() * sizeof(PosColVert));
		const uint32_t vbOff = cmd.AllocArena(verts.data(), vbBytes);
		cmd.Emit(mc::gfx::CmdOp::UploadBuffer, mc::gfx::CmdUploadBuffer{ dynVb, 0u, vbOff, vbBytes, 1u, 1u });
		cmd.Emit(mc::gfx::CmdOp::SetStream, mc::gfx::CmdSetStream{ 0u, dynVb, 0u, sizeof(PosColVert) });
	};

	// --- Subtest A: Coalesced dynamic VB draws across SetPassthroughMotion boundary ---
	{
		mc::gfx::FrameCmdBuffer cmd;
		emitCommonSetup(cmd, 1u, 0u);
		mc::gfx::GpuMotionDelta deltas[2]{};
		deltas[0].backQuat[3] = 1.0f;
		deltas[1].pivot[0] = 0.0f; deltas[1].pivot[1] = 0.0f; deltas[1].pivot[2] = 5.0f; deltas[1].pivot[3] = 2.0f;
		deltas[1].negDeltaPos[0] = 2.0f; deltas[1].negDeltaPos[1] = 0.0f; deltas[1].negDeltaPos[2] = 0.0f;
		deltas[1].backQuat[3] = 1.0f;
		cmd.SetMotionDeltas(deltas, 2u);

		// Draw 0: RED quad at x=-2.0 with motionId=0
		cmd.Emit(mc::gfx::CmdOp::DrawPrim, mc::gfx::CmdDrawPrim{ D3DPT_TRIANGLELIST, 0u, 2u });
		// Switch passthrough motionId to 1 (MUST flush coalesced dynamic batch before changing motionId!)
		cmd.Emit(mc::gfx::CmdOp::SetPassthroughMotion, mc::gfx::CmdSetPassthroughMotion{ 1u });
		// Draw 1: GREEN quad at x=0.0 with motionId=1 (contiguous verts 6..11 in same dynamic VB!)
		cmd.Emit(mc::gfx::CmdOp::DrawPrim, mc::gfx::CmdDrawPrim{ D3DPT_TRIANGLELIST, 6u, 2u });
		cmd.Emit(mc::gfx::CmdOp::SetPassthroughMotion, mc::gfx::CmdSetPassthroughMotion{ 0u });

		// Sim execute (alpha=1.0 -> backAlpha=0.0)
		exec.Execute(cmd, false, &view, rtv, nullptr, nullptr, 1.0f);
		// Replay execute (alpha=0.0 -> backAlpha=1.0 -> green quad shifts by +2.0 to x=+2.0 => pixel x=48!)
		exec.Execute(cmd, true, &view, rtv, nullptr, nullptr, 0.0f);

		const Bgra8 pxLeft   = readPixel(16u, 32u); // (-2.0 / 4.0) = -0.5 NDC -> x=16
		const Bgra8 pxCenter = readPixel(32u, 32u); // ( 0.0 / 4.0) =  0.0 NDC -> x=32
		const Bgra8 pxRight  = readPixel(48u, 32u); // (+2.0 / 4.0) = +0.5 NDC -> x=48

		Check(pxLeft.r > 200u && pxLeft.g < 20u,
		      "Coalesce bug: static RED quad at x=16 was shifted by SetPassthroughMotion (got R=%u G=%u B=%u, center R=%u G=%u)",
		      pxLeft.r, pxLeft.g, pxLeft.b, pxCenter.r, pxCenter.g);
		Check(pxRight.g > 200u && pxRight.r < 20u,
		      "Passthrough motion failed: moving GREEN quad did not shift to x=48 on Replay (got R=%u G=%u B=%u, center G=%u)",
		      pxRight.r, pxRight.g, pxRight.b, pxCenter.g);
	}

	// --- Subtest B: Empty-motion Sim frames (including ring wrap back to Frame 1's GPU slot) must not leak stale deltas ---
	for (uint32_t fSeq = 2u; fSeq <= 3u; ++fSeq) {
		mc::gfx::FrameCmdBuffer cmd2;
		emitCommonSetup(cmd2, fSeq, 0u);
		// Intentionally NO SetMotionDeltas() call -> empty motion deltas on Frame 2 & 3 (wraps WARP 2-slot ring)!
		cmd2.Emit(mc::gfx::CmdOp::SetPassthroughMotion, mc::gfx::CmdSetPassthroughMotion{ 1u });
		cmd2.Emit(mc::gfx::CmdOp::DrawPrim, mc::gfx::CmdDrawPrim{ D3DPT_TRIANGLELIST, 6u, 2u });
		cmd2.Emit(mc::gfx::CmdOp::SetPassthroughMotion, mc::gfx::CmdSetPassthroughMotion{ 0u });

		exec.Execute(cmd2, false, &view, rtv, nullptr, nullptr, 1.0f);
		exec.Execute(cmd2, true, &view, rtv, nullptr, nullptr, 0.0f);

		const Bgra8 pxCenter = readPixel(32u, 32u);
		const Bgra8 pxRight  = readPixel(48u, 32u);
		Check(pxCenter.g > 200u && pxRight.g < 20u,
		      "Stale motion delta leaked into empty-motion Frame %u (center G=%u, stale-shifted right G=%u)",
		      fSeq, pxCenter.g, pxRight.g);
	}

	// --- Subtest C: Bind cache invalidation after external overlay clobbers context state between Sim and Replay ---
	{
		mc::gfx::FrameCmdBuffer cmdOv;
		emitCommonSetup(cmdOv, 4u, 0u);
		cmdOv.Emit(mc::gfx::CmdOp::DrawPrim, mc::gfx::CmdDrawPrim{ D3DPT_TRIANGLELIST, 0u, 2u });
		exec.Execute(cmdOv, false, &view, rtv, nullptr, nullptr, 1.0f);
		// Simulate NativeUiRenderer drawing onto the immediate context between Sim and Replay.
		ctx->VSSetShader(nullptr, nullptr, 0u);
		ctx->PSSetShader(nullptr, nullptr, 0u);
		ctx->IASetInputLayout(nullptr);
		exec.MarkBindCacheDirty();
		exec.Execute(cmdOv, true, &view, rtv, nullptr, nullptr, 0.5f);
		const Bgra8 pxLeft = readPixel(16u, 32u);
		Check(pxLeft.r > 200u && pxLeft.g < 20u,
		      "MarkBindCacheDirty failed to recover after external overlay clobbered VS/PS/IL (got R=%u G=%u B=%u)",
		      pxLeft.r, pxLeft.g, pxLeft.b);
	}

	// --- Subtest D: #74711 vsFrameSlots > 128 in pure passthrough (160 unique ambient colors) ---
	{
		mc::gfx::FrameCmdBuffer cmd3;
		emitCommonSetup(cmd3, 5u, 1u);

		for (uint32_t i = 0; i < 160u; ++i) {
			const uint32_t amb = 0xFF000000u | (i * 0x010101u);
			cmd3.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ D3DRS_AMBIENT, amb });
			cmd3.Emit(mc::gfx::CmdOp::DrawPrim, mc::gfx::CmdDrawPrim{ D3DPT_TRIANGLELIST, 0u, 2u });
		}

		// Execute Sim + Replay passes (run until the 128-frame diag sample publishes a warm Replay pass -> 0 Maps when all 160 slots fit!)
		exec.Execute(cmd3, false, nullptr, rtv, nullptr, nullptr, 1.0f);
		for (int rep = 0; rep < 130; ++rep)
			exec.Execute(cmd3, true, nullptr, rtv, nullptr, nullptr, 0.5f);
		mc::gfx::ReplayDiagStats rdiag{};
		exec.GetLastReplayExecDiag(rdiag);
		const uint32_t rep2Maps = rdiag.repMapCalls;
		Check(rep2Maps == 0u,
		      "#74711 vsFrameSlots overflow: warm Replay with 160 ambient states required %u Maps (expected 0; cap=128 causes >=32 Maps & ReplayCL aborts!)",
		      rep2Maps);
	}

	dynVb->Release();
	dsv->Release(); rtv->Release();
	stageTex->Release(); depthTex->Release(); colorTex->Release();
	exec.Shutdown();
	ctx->Release(); dev->Release();
}

template <typename Buffer>
constexpr bool CanEmitOversized = requires(Buffer &b, const uint8_t (&data)[65532]) {
	b.Emit(mc::gfx::CmdOp::SetFvf, data);
};

void TestFrameStorageBoundaries()
{
	using namespace mc::gfx;
	Check(!CanEmitOversized<FrameCmdBuffer>, "A 65536-byte command cannot fit its uint16_t header");
	FrameCmdBuffer b;
	b.Reset(40);
	const DWORD fvf = D3DFVF_XYZ;
	constexpr size_t page = 512u * 1024u;
	constexpr size_t stride = sizeof(CmdHeader) + sizeof(fvf);
	static_assert(page % stride == 0u);
	for (size_t i = 0; i < page / stride; ++i) b.Emit(CmdOp::SetFvf, fvf);
	Check(b.CmdBytes() == page, "Last command must end on the allocation boundary");
	const uint8_t *before = b.CmdData();
	int released = 0;
	b.RetainCustom(&released, [](void *p){ ++*static_cast<int *>(p); });
	g_failFrameStorage = true;
	b.Emit(CmdOp::SetFvf, fvf);
	g_failFrameStorage = false;
	Check(b.CmdData() == before && b.CmdBytes() == page && before &&
	      memcmp(before + page - sizeof(fvf), &fvf, sizeof(fvf)) == 0, "Failed growth exposed a partial command");
	Check(!b.CanReplay(), "A missing command must cancel Replay");
	b.Emit(CmdOp::SetFvf, fvf);
	Check(b.CmdBytes() == page + stride && !b.CanReplay(), "Later commands cannot restore a lost state change");
	b.Reset(41);
	Check(b.CanReplay() && b.CmdBytes() == 0 && released == 1, "Reset must release once and restore eligibility");
	Check(b.AllocArena(&fvf, sizeof(fvf)) == 0, "Initial payload");
	Check(b.AllocArena(nullptr, UINT32_MAX) == FrameCmdBuffer::kInvalidArenaOff &&
	      b.ArenaBytes() == sizeof(fvf) && !b.CanReplay(), "Overflow must preserve arena and cancel Replay");
	b.Reset(42);
	Check(b.CanReplay() && b.AllocArena(nullptr, 4u * 1024u * 1024u) == 0, "Full arena must fit");
	g_failFrameStorage = true;
	const auto failed = b.AllocArena(&fvf, sizeof(fvf));
	g_failFrameStorage = false;
	Check(failed == FrameCmdBuffer::kInvalidArenaOff && b.ArenaBytes() == 4u * 1024u * 1024u &&
	      !b.CanReplay(), "Failed growth must cancel Replay and preserve all payloads");
	b.Reset(43);
	Check(b.CanReplay() && b.AllocArena(&fvf, sizeof(fvf)) == 0 && released == 1, "Next frame recovers");
}

void TestFrameStorageAllocationFailure()
{
	using namespace mc::gfx;
	const DWORD fvf = D3DFVF_XYZ;
	g_failFrameStorage = true;
	FrameCmdBuffer buf;
	buf.Emit(CmdOp::SetFvf, fvf);
	Check(!buf.CmdData() && buf.CmdBytes() == 0, "Failed allocation must leave the stream empty");
	Check(buf.AllocArena(&fvf, sizeof(fvf)) == FrameCmdBuffer::kInvalidArenaOff && buf.ArenaBytes() == 0,
	      "Failed allocation must leave the arena empty");
	g_failFrameStorage = false;

	buf.Reset(1);
	buf.Emit(CmdOp::SetFvf, fvf);
	Check(buf.CmdData() && buf.CmdBytes() == sizeof(CmdHeader) + sizeof(fvf) &&
	      memcmp(buf.CmdData() + sizeof(CmdHeader), &fvf, sizeof(fvf)) == 0,
	      "First command after recovery must contain its payload");
	const uint32_t off = buf.AllocArena(&fvf, sizeof(fvf));
	Check(off == 0 && buf.ArenaPtr(off) && memcmp(buf.ArenaPtr(off), &fvf, sizeof(fvf)) == 0,
	      "First arena allocation after recovery must start at zero");

	// A failed allocation must not disable the other half of the same frame.
	for (unsigned fail : { 1u, 2u }) {
		g_failInitialAllocation = fail;
		FrameCmdBuffer partial;
		g_failFrameStorage = true;
		partial.Emit(CmdOp::SetFvf, fvf);
		const uint32_t first = partial.AllocArena(&fvf, sizeof(fvf));
		Check(partial.CmdBytes() == (fail == 1u ? 0u : sizeof(CmdHeader) + sizeof(fvf)),
		      "Wrong command capacity after failure %u", fail);
		Check(first == (fail == 2u ? FrameCmdBuffer::kInvalidArenaOff : 0u),
		      "Wrong arena capacity after failure %u", fail);
		g_failFrameStorage = false;
		if (fail == 1u) partial.Emit(CmdOp::SetFvf, fvf);
		else Check(partial.AllocArena(&fvf, sizeof(fvf)) == 0, "Arena retry must start at zero");
		Check(partial.CmdData() && partial.ArenaPtr(0) &&
		      memcmp(partial.CmdData() + sizeof(CmdHeader), &fvf, sizeof(fvf)) == 0 &&
		      memcmp(partial.ArenaPtr(0), &fvf, sizeof(fvf)) == 0, "Same-frame recovery lost data");
	}
}

} // namespace

int main()
{
	TestFrameStorageAllocationFailure();
	TestFrameStorageBoundaries();
	TestCaptureHookInstallPolicy();
	TestIssue74784DrivingCpuBoundSimHzCollapse();
	TestWarpPassthroughMotionAndSlots();
	if (g_fails != 0) {
		fprintf(stderr, "simhz_stutter_regression: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("simhz_stutter_regression: PASS (Issue #9 capture hook install policy, #74784 CPU-bound subtick non-collapse, WARP passthrough motion/reset/overlay-bind-reset & 512 vsFrameSlots)\n");
	return 0;
}
