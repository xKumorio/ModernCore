// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for GitHub #5 (Square Radar / radar map overflowing round radardisc):
// Exercises the REAL D3D11Executor + VsFfpRHW + PsFfp* on D3D11 WARP across all 3 GTA:SA Z-buffer radar mask paths:
//   1. Live-camera Replay turn (radarDYaw = 45 deg) with SetRadarTransform(mode=1) wrapping CRadar::DrawRadarMask + DrawMap
//   2. Hardware MSAA 4x with DrawUP Z-masked radar map (z = 0.0001f, scanRadarMode = 0) + post-radar sharp 2D HUD
//   3. Tight-delta RHW Z-masked radar (dz = 1e-6f) verifying coplanarOv (+64 ULP) does not leak onto 2D RHW overlays
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdlib>
#include <d3d9.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

#include "core/config.h"
#include "core/debug_diag.h"
#include "core/debug_session.h"
#include "core/math_consts.h"
#include "core/debug_session_cam_deep.h"
#include "core/log.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/front_buffer.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/shader_cache.h"
#include "input/camera_1000hz.h"
#include "retained/local_live_pose.h"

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
bool IsRenderDumpActive() { return false; }
void DebugSessionRecordW2dEvent(uint8_t, bool, bool, float, float, float, float, uint32_t, uint32_t, uint32_t) {}
void DebugDeepRecordClSkip(uint8_t) {}

namespace input {
Camera1000Hz &Camera1000Hz::Instance() { static Camera1000Hz s; return s; }
} // namespace input

namespace retained {
bool HasLocalLivePose() { return false; }
bool HasLocalLivePoseForFrame(uint32_t) { return false; }
bool ReadLocalVehicleLiveDeltaOnly(uint32_t, LiveRigidDelta &, int64_t) { return false; }
bool ReadLocalPedLiveBoneDeltaOnly(uint32_t, uint32_t, float[3], int64_t) { return false; }
bool EvalLocalVehLiveDeltaForPoint(uint32_t, const float *, int64_t, float *) { return false; }
bool EvalLocalPedLiveDeltaForPoint(uint32_t, uint32_t, const float *, int64_t, float *) { return false; }
} // namespace retained

namespace gfx {
void RawByteBufRecycle(uint8_t *, size_t) noexcept { std::abort(); }
bool ShaderCacheLookup(const char *, size_t, const char *, const char *, std::vector<uint8_t> &) { return false; }
void ShaderCacheStore(const char *, size_t, const char *, const char *, const std::vector<uint8_t> &) {}
void ShaderCacheFlush() {}

// Minimal no-op stubs for auxiliary renderers not exercised by RHW radar tests.
void TexArrayPool::Shutdown() {}
ID3D11ShaderResourceView *TexArrayPool::BuildMippedCopy(ID3D11ShaderResourceView *, uint32_t, uint32_t) { return nullptr; }
void D11Texture9::DropWorldMips(bool) {}
void TexArrayPool::SetMipGenPipeline(ID3D11VertexShader *, ID3D11PixelShader *, ID3D11SamplerState *, ID3D11BlendState *, ID3D11DepthStencilState *, ID3D11RasterizerState *) {}
bool RetainedGpuRenderer::Init(ID3D11Device *, ID3D11DeviceContext *, bool, bool, bool, uint32_t, bool) { return false; }
void RetainedGpuRenderer::Shutdown() {}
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
void RetainedGpuRenderer::UploadMotionDeltas(const GpuMotionDelta *, uint32_t) {}
bool RetainedGpuRenderer::GetMotionDelta(uint32_t, GpuMotionDelta &) const { return false; }
void RetainedGpuRenderer::EvictTexture(uint64_t) {}
void RetainedGpuRenderer::TrimPools(bool) {}
void RetainedGpuRenderer::BeginFrame(uint32_t, bool, float, bool) {}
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

} // namespace gfx
} // namespace mc

// Pull in the REAL ModernCore D3D11Executor & FFP shaders directly.
#include "../src/gfx/d3d11_shaders.cpp"
#include "../src/gfx/d3d11_shader_transpile.cpp"
#include "../src/gfx/d3d11_cmd_buffer.cpp"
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
// Deterministic in-game cursor state on desktops and headless CI.
#define GetCursorInfo(info) ((info)->flags = 0u, TRUE)
#include "../src/gfx/world2d_reproj.cpp"
#undef GetCursorInfo

#include <wrl/client.h>

namespace mc::gfx {
D11PixelShader9::D11PixelShader9(ProxyD3D11Device9 *, const DWORD *, size_t, TranspiledShader &&compiled)
	: m_dev(nullptr), m_compiled(std::move(compiled)) {}
D11PixelShader9::~D11PixelShader9() { if (m_compiled.ps) m_compiled.ps->Release(); }
HRESULT STDMETHODCALLTYPE D11PixelShader9::QueryInterface(REFIID, void **) { return E_NOINTERFACE; }
ULONG STDMETHODCALLTYPE D11PixelShader9::AddRef() { return 1; }
ULONG STDMETHODCALLTYPE D11PixelShader9::Release() { return 1; }
HRESULT STDMETHODCALLTYPE D11PixelShader9::GetDevice(IDirect3DDevice9 **) { return E_NOTIMPL; }
HRESULT STDMETHODCALLTYPE D11PixelShader9::GetFunction(void *, UINT *) { return E_NOTIMPL; }
} // namespace mc::gfx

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

struct Bgra8 { uint8_t b, g, r, a; };

struct RhwVert {
	float    x, y, z, rhw;
	uint32_t diffuse; // D3DCOLOR (0xAARRGGBB)
};

constexpr uint32_t kW = 64u, kH = 64u;
constexpr float    kCx = 32.0f, kCy = 32.0f, kR = 24.0f;

struct TargetPair {
	ID3D11Texture2D        *colorTex = nullptr;
	ID3D11RenderTargetView *rtv      = nullptr;
	ID3D11Texture2D        *depthTex = nullptr;
	ID3D11DepthStencilView *dsv      = nullptr;
	uint32_t                samples  = 1u;

	bool Create(ID3D11Device *dev, uint32_t sampleCount, bool sampleDepth = false)
	{
		samples = sampleCount;
		D3D11_TEXTURE2D_DESC cd{};
		cd.Width = kW; cd.Height = kH; cd.MipLevels = 1; cd.ArraySize = 1;
		cd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		cd.SampleDesc.Count = sampleCount;
		cd.Usage = D3D11_USAGE_DEFAULT;
		cd.BindFlags = D3D11_BIND_RENDER_TARGET | ((sampleCount == 1u) ? D3D11_BIND_SHADER_RESOURCE : 0u);
		if (FAILED(dev->CreateTexture2D(&cd, nullptr, &colorTex)) || !colorTex) return false;
		if (FAILED(dev->CreateRenderTargetView(colorTex, nullptr, &rtv)) || !rtv) return false;

		D3D11_TEXTURE2D_DESC dd{};
		dd.Width = kW; dd.Height = kH; dd.MipLevels = 1; dd.ArraySize = 1;
		dd.Format = DXGI_FORMAT_R32G8X24_TYPELESS;
		dd.SampleDesc.Count = sampleCount;
		dd.Usage = D3D11_USAGE_DEFAULT;
		dd.BindFlags = D3D11_BIND_DEPTH_STENCIL | (sampleDepth ? D3D11_BIND_SHADER_RESOURCE : 0u);
		if (FAILED(dev->CreateTexture2D(&dd, nullptr, &depthTex)) || !depthTex) return false;
		D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
		dsvd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
		dsvd.ViewDimension = (sampleCount > 1u) ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
		if (FAILED(dev->CreateDepthStencilView(depthTex, &dsvd, &dsv)) || !dsv) return false;
		return true;
	}
	void Release()
	{
		if (dsv) dsv->Release();
		if (depthTex) depthTex->Release();
		if (rtv) rtv->Release();
		if (colorTex) colorTex->Release();
		dsv = nullptr; depthTex = nullptr; rtv = nullptr; colorTex = nullptr;
	}
};

bool ReadbackBgra(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *src, std::vector<Bgra8> &out)
{
	D3D11_TEXTURE2D_DESC sd{};
	src->GetDesc(&sd);
	ID3D11Texture2D *resolved = src;
	ID3D11Texture2D *tmpRes = nullptr;
	if (sd.SampleDesc.Count > 1u) {
		D3D11_TEXTURE2D_DESC rd = sd;
		rd.SampleDesc.Count = 1u; rd.SampleDesc.Quality = 0u;
		rd.BindFlags = 0u; rd.Usage = D3D11_USAGE_DEFAULT;
		if (FAILED(dev->CreateTexture2D(&rd, nullptr, &tmpRes)) || !tmpRes) return false;
		ctx->ResolveSubresource(tmpRes, 0, src, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
		resolved = tmpRes;
	}
	D3D11_TEXTURE2D_DESC stgd{};
	stgd.Width = kW; stgd.Height = kH; stgd.MipLevels = 1; stgd.ArraySize = 1;
	stgd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	stgd.SampleDesc.Count = 1;
	stgd.Usage = D3D11_USAGE_STAGING;
	stgd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *stg = nullptr;
	if (FAILED(dev->CreateTexture2D(&stgd, nullptr, &stg)) || !stg) {
		if (tmpRes) tmpRes->Release();
		return false;
	}
	ctx->CopyResource(stg, resolved);
	D3D11_MAPPED_SUBRESOURCE map{};
	const HRESULT hr = ctx->Map(stg, 0, D3D11_MAP_READ, 0, &map);
	if (SUCCEEDED(hr) && map.pData) {
		out.resize(static_cast<size_t>(kW) * kH);
		for (uint32_t y = 0; y < kH; ++y) {
			memcpy(out.data() + static_cast<size_t>(y) * kW,
			       static_cast<const uint8_t *>(map.pData) + static_cast<size_t>(y) * map.RowPitch,
			       static_cast<size_t>(kW) * 4u);
		}
		ctx->Unmap(stg, 0);
	}
	stg->Release();
	if (tmpRes) tmpRes->Release();
	return SUCCEEDED(hr);
}

void EmitRS(mc::gfx::FrameCmdBuffer &buf, uint32_t rs, uint32_t val)
{
	buf.Emit(mc::gfx::CmdOp::SetRS, mc::gfx::CmdSetU32{ rs, val });
}

void EmitDrawQuadUP(mc::gfx::FrameCmdBuffer &buf, float x0, float y0, float x1, float y1,
                    float z, float rhw, uint32_t color)
{
	const RhwVert v[4] = {
		{ x0, y0, z, rhw, color },
		{ x1, y0, z, rhw, color },
		{ x1, y1, z, rhw, color },
		{ x0, y1, z, rhw, color },
	};
	const uint32_t off = buf.AllocArena(v, sizeof(v));
	buf.Emit(mc::gfx::CmdOp::DrawUP, mc::gfx::CmdDrawUP{ D3DPT_TRIANGLEFAN, 2u, off, sizeof(v), sizeof(RhwVert) });
}

// Emits exact GTA:SA 1.0 US CRadar::DrawRadarMask (0x00585700):
// 1) Full radar square at z = 1.0f (FarScreenZ) with Z=(1,1,ALWAYS), alpha=0
// 2) 4 outer corner fans (corner + 7 quarter-circle arc points) at z = 0.0f (NearScreenZ) with Z=(1,1,ALWAYS), alpha=0
void EmitGtaRadarMask(mc::gfx::FrameCmdBuffer &buf)
{
	EmitRS(buf, D3DRS_ALPHABLENDENABLE, TRUE);
	EmitRS(buf, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	EmitRS(buf, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
	EmitRS(buf, D3DRS_ALPHATESTENABLE, FALSE);
	EmitRS(buf, D3DRS_ZENABLE, D3DZB_TRUE);
	EmitRS(buf, D3DRS_ZWRITEENABLE, TRUE);
	EmitRS(buf, D3DRS_ZFUNC, D3DCMP_ALWAYS);
	EmitRS(buf, D3DRS_CULLMODE, D3DCULL_NONE);

	// Step 1: full radar square -> FarScreenZ (1.0f -> RevZ 0.0f)
	EmitDrawQuadUP(buf, kCx - kR, kCy - kR, kCx + kR, kCy + kR, 1.0f, 1.111f, 0x00000000u);

	// Step 2: 4 outer corners -> NearScreenZ (0.0f -> RevZ 1.0f)
	static constexpr float kCorners[4][2] = { { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f }, { -1.0f, -1.0f } };
	static constexpr float kHalfPi = mc::math::kHalfPi;
	for (int c = 0; c < 4; ++c) {
		RhwVert fan[8]{};
		fan[0] = { kCx + kCorners[c][0] * kR, kCy + kCorners[c][1] * kR, 0.0f, 1.111f, 0x00000000u };
		for (int j = 0; j < 7; ++j) {
			const float ang = static_cast<float>(j) * (kHalfPi / 6.0f);
			fan[j + 1] = {
				kCx + kCorners[c][0] * cosf(ang) * kR,
				kCy + kCorners[c][1] * sinf(ang) * kR,
				0.0f, 1.111f, 0x00000000u
			};
		}
		const uint32_t off = buf.AllocArena(fan, sizeof(fan));
		buf.Emit(mc::gfx::CmdOp::DrawUP, mc::gfx::CmdDrawUP{ D3DPT_TRIANGLEFAN, 6u, off, sizeof(fan), sizeof(RhwVert) });
	}
}

void EmitFramePrologue(mc::gfx::FrameCmdBuffer &buf, const TargetPair &tp, bool reset = true)
{
	if (reset) buf.Emit(mc::gfx::CmdOp::ResetState, uint32_t{ 0u });
	mc::gfx::CmdSetTargets st{};
	st.rtv = tp.rtv; st.dsv = tp.dsv; st.rtW = kW; st.rtH = kH;
	buf.Emit(mc::gfx::CmdOp::SetTargets, st);
	D3DVIEWPORT9 vp{ 0u, 0u, kW, kH, 0.0f, 1.0f };
	buf.Emit(mc::gfx::CmdOp::SetViewport, mc::gfx::CmdSetViewport{ vp });
	mc::gfx::CmdClear clr{};
	clr.rtv = tp.rtv; clr.dsv = tp.dsv;
	clr.flags = D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL;
	clr.color = 0xFF000000u; clr.z = 1.0f; clr.stencil = 0u;
	buf.Emit(mc::gfx::CmdOp::Clear, clr);

	// Set TSS0 = SELECTARG2 (DIFFUSE) + untextured FVF XYZRHW|DIFFUSE
	buf.Emit(mc::gfx::CmdOp::SetFvf, mc::gfx::CmdSetU32{ 0u, D3DFVF_XYZRHW | D3DFVF_DIFFUSE });
	buf.Emit(mc::gfx::CmdOp::SetTSS, mc::gfx::CmdSetStageU32{ 0u, D3DTSS_COLOROP, D3DTOP_SELECTARG2 });
	buf.Emit(mc::gfx::CmdOp::SetTSS, mc::gfx::CmdSetStageU32{ 0u, D3DTSS_COLORARG2, D3DTA_DIFFUSE });
	buf.Emit(mc::gfx::CmdOp::SetTSS, mc::gfx::CmdSetStageU32{ 0u, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2 });
	buf.Emit(mc::gfx::CmdOp::SetTSS, mc::gfx::CmdSetStageU32{ 0u, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE });

	// Simulate 3D scene depth (z = 0.5 -> RevZ = 0.5) across the full screen (black background).
	EmitRS(buf, D3DRS_ZENABLE, D3DZB_TRUE);
	EmitRS(buf, D3DRS_ZWRITEENABLE, TRUE);
	EmitRS(buf, D3DRS_ZFUNC, D3DCMP_ALWAYS);
	EmitRS(buf, D3DRS_ALPHABLENDENABLE, FALSE);
	EmitRS(buf, D3DRS_CULLMODE, D3DCULL_NONE);
	EmitDrawQuadUP(buf, 0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH), 0.5f, 1.0f, 0xFF000000u);
}

void EmitRadarMapQuad(mc::gfx::FrameCmdBuffer &buf, float mapZ)
{
	EmitRS(buf, D3DRS_ALPHABLENDENABLE, FALSE);
	EmitRS(buf, D3DRS_ALPHATESTENABLE, FALSE);
	EmitRS(buf, D3DRS_ZENABLE, D3DZB_TRUE);
	EmitRS(buf, D3DRS_ZWRITEENABLE, FALSE);
	EmitRS(buf, D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
	EmitRS(buf, D3DRS_CULLMODE, D3DCULL_NONE);
	// Bright red radar map covering multi-tile map grid (like GTA:SA 3x3 radar sections).
	EmitDrawQuadUP(buf, kCx - kR * 2.0f, kCy - kR * 2.0f, kCx + kR * 2.0f, kCy + kR * 2.0f, mapZ, 1.111f, 0xFFFF0000u);
}

void VerifyCirclePixels(const char *tag, const std::vector<Bgra8> &px)
{
	const Bgra8 center = px[32u * kW + 32u];
	Check(center.r >= 220u && center.g <= 10u && center.b <= 10u,
	      "[%s] Radar center (32,32) must be red, got (%u,%u,%u)", tag, center.r, center.g, center.b);

	// 4 outer corners inside square [8..56]x[8..56] but outside circle (dist ~31.1 > r=24):
	static constexpr uint32_t kPts[4][2] = { { 10u, 10u }, { 54u, 10u }, { 10u, 54u }, { 54u, 54u } };
	for (int i = 0; i < 4; ++i) {
		const Bgra8 c = px[kPts[i][1] * kW + kPts[i][0]];
		Check(c.r <= 10u && c.g <= 10u && c.b <= 10u,
		      "[%s] Radar outer corner (%u,%u) leaked map pixels (%u,%u,%u) -> SQUARE RADAR!",
		      tag, kPts[i][0], kPts[i][1], c.r, c.g, c.b);
	}
}

void TestMoonReplay(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec, bool reset)
{
	using namespace mc::gfx;
	TargetPair tp{}, tex{};
	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
	if (!tp.Create(dev, 1u) || !tex.Create(dev, 1u) ||
	    FAILED(dev->CreateShaderResourceView(tex.colorTex, nullptr, &srv))) {
		Check(false, "moon render targets");
		tp.Release(); tex.Release();
		return;
	}
	FrameCmdBuffer buf;
	buf.Reset(reset ? 90u : 92u);
	EmitFramePrologue(buf, tp, reset);
	EmitRS(buf, D3DRS_CULLMODE, D3DCULL_NONE);
	EmitRS(buf, D3DRS_ZENABLE, FALSE);
	EmitRS(buf, D3DRS_ZWRITEENABLE, FALSE);
	EmitRS(buf, D3DRS_ALPHABLENDENABLE, TRUE);
	EmitRS(buf, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
	EmitRS(buf, D3DRS_DESTBLEND, D3DBLEND_ONE);
	buf.moon = {static_cast<uint32_t>(buf.CmdBytes()), kCx, kCy};
	// Separate channel probes make slip between phase mask, disc and texture visible.
	EmitDrawQuadUP(buf, 29, 21, 35, 27, 1, 0.001f, 0xFFFF0000u);
	buf.Emit(CmdOp::SetTexture, CmdSetTexture{ 0u, srv.Get(), tex.colorTex, 0u });
	EmitDrawQuadUP(buf, 32, 29, 38, 35, 1, 0.001f, 0xFF00FF00u);
	EmitRS(buf, D3DRS_SRCBLEND, D3DBLEND_DESTALPHA);
	EmitDrawQuadUP(buf, 29, 37, 35, 43, 1, 0.001f, 0xFF0000FFu);
	buf.Emit(CmdOp::SetTexture, CmdSetTexture{});
	EmitDrawQuadUP(buf, 29, 45, 35, 51, 1, 0.001f, 0xFFFFFFFFu);
	CmdWorld2DAnchors cmd{};
	cmd.vpW = kW; cmd.vpH = kH;
	cmd.simView._11 = cmd.simView._22 = cmd.simView._33 = cmd.simView._44 = 1;
	cmd.simProj._11 = cmd.simProj._22 = cmd.simProj._33 = cmd.simProj._34 = 1;
	World2DAnchor a{};
	a.worldPos[2] = 1;
	a.flags = kW2DKindMoon;
	cmd.anchorCount = 1;
	cmd.anchorArenaOff = buf.AllocArena(&a, sizeof(a));
	buf.Emit(CmdOp::World2DAnchors, cmd);
	exec.Execute(buf, false, nullptr, tp.rtv);
	for (int shift : {8, -8, 12, 0}) {
		auto view = cmd.simView;
		const float yaw = atanf(shift / kCx);
		view._11 = view._33 = cosf(yaw);
		view._31 = sinf(yaw); view._13 = -view._31;
		view._41 = 17;
		exec.Execute(buf, true, &view, tp.rtv);
		std::vector<Bgra8> px;
		Check(ReadbackBgra(dev, ctx, tp.colorTex, px), "moon readback");
		if (px.empty()) break;
		const int x = 32 + shift;
		Check(px[24 * kW + x].r > 220 && px[32 * kW + x + 3].g > 220 &&
		      px[40 * kW + x].b > 220, "three moon layers at shift %d", shift);
		Check(px[48 * kW + 32].r > 220 && (!shift || (px[48 * kW + x].r < 10 &&
		      px[24 * kW + 32].r < 10)), "moon moves without static HUD at shift %d", shift);
	}
	buf.Reset(reset ? 91u : 93u);
	Check(buf.moon.start == UINT32_MAX, "no moon marker after buffer reuse");
	tp.Release(); tex.Release();
}

void Test1_ReplayTurningRadarMask(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	TargetPair tp{};
	Check(tp.Create(dev, 1u), "Test1: TargetPair(1x) create failed");
	if (!tp.rtv) return;

	mc::gfx::FrameCmdBuffer buf;
	buf.Reset(10u);
	EmitFramePrologue(buf, tp);
	// Exact hkRadarDrawMap() wrapping: SetRadarTransform(mode=1) -> DrawRadarMask -> DrawMap -> SetRadarTransform(mode=0)
	buf.Emit(mc::gfx::CmdOp::SetRadarTransform, mc::gfx::CmdSetRadarTransform{ kCx, kCy, kR, kR, 1u });
	EmitGtaRadarMask(buf);
	EmitRadarMapQuad(buf, 0.0001f);
	buf.Emit(mc::gfx::CmdOp::SetRadarTransform, mc::gfx::CmdSetRadarTransform{ 0.0f, 0.0f, 1.0f, 1.0f, 0u });

	// Sim frame (radarDYaw = 0), then Replay #1 (immediate), Replay #2 (records ReplayCL), Replay #3 (executes ReplayCL @ 45 deg)!
	D3DMATRIX liveView{};
	liveView._11 = liveView._22 = liveView._33 = liveView._44 = 1.0f;
	exec.Execute(buf, false, nullptr, tp.rtv);
	exec.Execute(buf, true, &liveView, tp.rtv, nullptr, nullptr, 1.0f, false, 1.0f, 0.78539816f);

	std::vector<Bgra8> px;
	Check(ReadbackBgra(dev, ctx, tp.colorTex, px), "Test1: Readback failed");
	if (!px.empty()) VerifyCirclePixels("Test1_ReplayTurn45deg", px);

	exec.Execute(buf, true, &liveView, tp.rtv, nullptr, nullptr, 1.0f, false, 1.0f, 0.0f);
	exec.Execute(buf, true, &liveView, tp.rtv, nullptr, nullptr, 1.0f, false, 1.0f, 0.78539816f);
	px.clear();
	Check(ReadbackBgra(dev, ctx, tp.colorTex, px), "Test1_CL: Readback failed");
	if (!px.empty()) VerifyCirclePixels("Test1_ReplayCLTurn45deg", px);
	tp.Release();
}

void Test2_Msaa4xDrawUpRadarMask(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	TargetPair tp{};
	Check(tp.Create(dev, 4u), "Test2: TargetPair(4x MSAA) create failed");
	if (!tp.rtv) return;

	mc::gfx::FrameCmdBuffer buf;
	buf.Reset(20u);
	EmitFramePrologue(buf, tp);
	// CameraInterp=0 / modded DrawMap (scanRadarMode == 0), DrawUP with GTA:SA z = 0.0001f (<= 1e-4f -> flatUp2d!)
	EmitGtaRadarMask(buf);
	EmitRadarMapQuad(buf, 0.0001f);
	// Post-radar 2D HUD (radardisc / SA-MP chat) with Z=(0,0,8): must still render cleanly in msaa2d!
	EmitRS(buf, D3DRS_ZENABLE, D3DZB_FALSE);
	EmitRS(buf, D3DRS_ZWRITEENABLE, FALSE);
	EmitRS(buf, D3DRS_ZFUNC, D3DCMP_ALWAYS);
	EmitDrawQuadUP(buf, 0.0f, 0.0f, 6.0f, 6.0f, 0.0f, 1.0f, 0xFF00FF00u);

	exec.Execute(buf, false, nullptr, tp.rtv);

	// Read from resolved MSAA 2D SRV when active (same path as Present!), otherwise resolve mainColor.
	ID3D11Texture2D *outTex = tp.colorTex;
	ID3D11Resource *resFromSrv = nullptr;
	if (ID3D11ShaderResourceView *msaaSrv = exec.LastResolvedMainSrv()) {
		msaaSrv->GetResource(&resFromSrv);
		if (resFromSrv) outTex = static_cast<ID3D11Texture2D *>(resFromSrv);
	}
	Check(resFromSrv != nullptr, "Test2: post-radar 2D HUD must still trigger msaa2d for sharp text");

	std::vector<Bgra8> px;
	Check(ReadbackBgra(dev, ctx, outTex, px), "Test2: Readback failed");
	if (!px.empty()) {
		VerifyCirclePixels("Test2_Msaa4xDrawUP", px);
		const Bgra8 hud = px[2u * kW + 2u];
		Check(hud.g >= 220u && hud.r <= 10u,
		      "[Test2_Msaa4xDrawUP] Post-radar HUD (2,2) must be green, got (%u,%u,%u)", hud.r, hud.g, hud.b);
	}
	// #44. Between Present and the next game draw, F8 copies the backbuffer into a single-sample RT.
	// GetRenderTargetData flushes only those commands and preserves the pinned frame.
	using namespace mc::gfx;
	TargetPair shot{};
	Check(shot.Create(dev, 1u), "#44 screenshot target");
	if (shot.rtv && !px.empty()) {
		CmdStretchRect blit{};
		blit.srcTex = tp.colorTex; blit.srcW = kW; blit.srcH = kH;
		blit.dstTex = shot.colorTex; blit.dstRtv = shot.rtv; blit.dstW = kW; blit.dstH = kH;
		for (uint32_t i = 0; i < 2u; ++i) {
			FrameCmdBuffer capture;
			capture.Reset(21u + i);
			blit.forceBlit = static_cast<uint8_t>(i);
			capture.Emit(CmdOp::StretchRect, blit);
			exec.Execute(capture, false, nullptr, tp.rtv, nullptr, nullptr, 1.0f, true);
			std::vector<Bgra8> result;
			Check(ReadbackBgra(dev, ctx, shot.colorTex, result) && result.size() == px.size() &&
			      memcmp(px.data(), result.data(), px.size() * sizeof(Bgra8)) == 0,
			      "#44 screenshot path %u lost HUD or scene pixels", i);
			Check(exec.LastResolvedMainTex() == outTex, "#44 capture discarded previous composition");
		}
		// PresentInternal immediately queues SetTargets for the next tick. No color has been written yet.
		FrameCmdBuffer state;
		state.Reset(23u);
		CmdSetTargets targets{};
		targets.rtv = tp.rtv; targets.dsv = tp.dsv; targets.rtW = kW; targets.rtH = kH;
		state.Emit(CmdOp::SetTargets, targets);
		if (!UsePresentedColor(false, true, false, false))
			exec.Execute(state, false, nullptr, tp.rtv);
		auto *presented = exec.LastResolvedMainTex();
		std::vector<Bgra8> direct;
		Check(ReadbackBgra(dev, ctx, presented ? presented : tp.colorTex, direct) && direct.size() == px.size() &&
		      memcmp(px.data(), direct.data(), px.size() * sizeof(Bgra8)) == 0, "#44 state-only flush lost HUD");
		Check(UsePresentedColor(true, true, true, true), "#44 explicit front-buffer request");
		Check(!UsePresentedColor(false, true, true, false), "#44 current-frame writes must flush");
		Check(!UsePresentedColor(false, true, false, true), "#44 reset must not expose the previous frame");
		Check(!UsePresentedColor(false, false, false, false), "#44 offscreen read must stay offscreen");
		FrameCmdBuffer next;
		next.Reset(24u);
		CmdClear clear{};
		clear.rtv = tp.rtv; clear.flags = D3DCLEAR_TARGET; clear.color = 0xFFFF0000u;
		next.Emit(CmdOp::Clear, clear);
		blit.forceBlit = 0;
		next.Emit(CmdOp::StretchRect, blit);
		exec.Execute(next, false, nullptr, tp.rtv);
		std::vector<Bgra8> fresh;
		Check(ReadbackBgra(dev, ctx, shot.colorTex, fresh) && !fresh.empty() &&
		      fresh[2u * kW + 2u].r > 240u && fresh[2u * kW + 2u].g == 0u,
		      "#44 fresh main draw must supersede the previous HUD");
	}
	shot.Release();
	if (resFromSrv) resFromSrv->Release();
	tp.Release();
}

void Test3_TightDeltaRhwCoplanarBias(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	TargetPair tp{};
	Check(tp.Create(dev, 1u), "Test3: TargetPair(1x) create failed");
	if (!tp.rtv) return;

	mc::gfx::FrameCmdBuffer buf;
	buf.Reset(30u);
	EmitFramePrologue(buf, tp);
	EmitGtaRadarMask(buf);
	// Tight depth delta (1e-6f < 64 ULPs = 3.81e-6f): if coplanarOv leaks onto RHW, map passes Z-test in corners!
	EmitRadarMapQuad(buf, 1.0e-6f);

	exec.Execute(buf, false, nullptr, tp.rtv);

	std::vector<Bgra8> px;
	Check(ReadbackBgra(dev, ctx, tp.colorTex, px), "Test3: Readback failed");
	if (!px.empty()) VerifyCirclePixels("Test3_TightDeltaRhwBias", px);
	tp.Release();
}

// #21. A depth-texture read followed by a scaled copy must not leave the road's DSV read-only.
void TestDepthAfterStretch(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	using namespace mc::gfx;
	TargetPair scene{}, copy{};
	ID3D11ShaderResourceView *depth = nullptr, *color = nullptr;
	ID3D11DepthStencilView *readOnly = nullptr;
	D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
	srv.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
	srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MipLevels = 1u;
	D3D11_DEPTH_STENCIL_VIEW_DESC ds{};
	ds.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
	ds.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
	ds.Flags = D3D11_DSV_READ_ONLY_DEPTH | D3D11_DSV_READ_ONLY_STENCIL;
	if (scene.Create(dev, 1u, true) && copy.Create(dev, 1u) &&
	    SUCCEEDED(dev->CreateShaderResourceView(scene.depthTex, &srv, &depth)) &&
	    SUCCEEDED(dev->CreateDepthStencilView(scene.depthTex, &ds, &readOnly)) &&
	    SUCCEEDED(dev->CreateShaderResourceView(scene.colorTex, nullptr, &color))) {
		FrameCmdBuffer buf;
		buf.Reset(40u);
		EmitFramePrologue(buf, scene);
		CmdSetTargets targets{};
		targets.rtv = scene.rtv; targets.dsv = scene.dsv; targets.roDsv = readOnly;
		targets.dsSrv = depth; targets.rtW = kW; targets.rtH = kH;
		buf.Emit(CmdOp::SetTargets, targets);
		EmitRS(buf, D3DRS_ZWRITEENABLE, FALSE);
		buf.Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLOROP, D3DTOP_SELECTARG1 });
		buf.Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLORARG1, D3DTA_TEXTURE });
		buf.Emit(CmdOp::SetTexture, CmdSetTexture{ 0u, depth, scene.depthTex, 1u });
		EmitDrawQuadUP(buf, 0, 0, kW, kH, 0.5f, 1, 0xFFFFFFFFu);

		CmdStretchRect blit{};
		blit.srcTex = scene.colorTex; blit.srcSrv = color; blit.srcW = kW; blit.srcH = kH;
		blit.dstTex = copy.colorTex; blit.dstRtv = copy.rtv; blit.dstW = kW; blit.dstH = kH;
		blit.hasDstRect = 1u; blit.dstRect = { 0, 0, kW / 2, kH / 2 };
		buf.Emit(CmdOp::StretchRect, blit);
		buf.Emit(CmdOp::SetTexture, CmdSetTexture{});
		buf.Emit(CmdOp::SetTSS, CmdSetStageU32{ 0u, D3DTSS_COLOROP, D3DTOP_SELECTARG2 });
		EmitRS(buf, D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
		EmitRS(buf, D3DRS_ZWRITEENABLE, TRUE);
		EmitDrawQuadUP(buf, 0, 0, kW / 2, kH, 0.2f, 1, 0xFFFF0000u);
		EmitRS(buf, D3DRS_ZWRITEENABLE, FALSE);
		EmitDrawQuadUP(buf, 0, 0, kW, kH, 0.4f, 1, 0xFF0000FFu);

		const auto before = mc::Diag().scaledStretch.load();
		exec.Execute(buf, false, nullptr, scene.rtv);
		Check(mc::Diag().scaledStretch.load() == before + 1u, "#21 scaled copy did not run");
		std::vector<Bgra8> px;
		Check(ReadbackBgra(dev, ctx, copy.colorTex, px), "#21 copy readback failed");
		if (!px.empty()) {
			const Bgra8 sample = px[16 * kW + 16];
			Check(sample.r >= 127 && sample.r <= 128, "#21 blit did not copy sampled depth 0.5 (R=%u)", sample.r);
		}
		px.clear();
		Check(ReadbackBgra(dev, ctx, scene.colorTex, px), "#21 scene readback failed");
		if (!px.empty()) {
			const Bgra8 road = px[32 * kW + 16], water = px[32 * kW + 48];
			Check(road.r == 255 && road.b == 0, "#21 water covered road after depth read + stretch (R=%u B=%u)", road.r, road.b);
			Check(water.b == 255 && water.r == 0, "#21 unobstructed water missing");
		}
	} else {
		Check(false, "#21 failed to create depth views");
	}
	if (color) color->Release();
	if (readOnly) readOnly->Release();
	if (depth) depth->Release();
	copy.Release();
	scene.Release();
}

void TestReplayHudBackdrop(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	using namespace mc::gfx;
	using Microsoft::WRL::ComPtr;
	// #99601: two downscales, a copy, then alternating offscreen filters before the HUD reads the result.
	static const char source[] = R"(
		Texture2D src : register(t0);
		float4 main(float4 pos : SV_Position) : SV_Target {
			float4 left = src.Load(int3(4, 8, 0));
			float4 right = src.Load(int3(12, 8, 0));
			return pos.y < 16 ? (left + right) * 0.5 : left;
		}
	)";
	ComPtr<ID3DBlob> dxbc;
	TranspiledShader compiled{};
	compiled.isPixelShader = true;
	compiled.majorVer = 3;
	compiled.samplerMask = 1u;
	if (FAILED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &dxbc, nullptr)) ||
	    FAILED(dev->CreatePixelShader(dxbc->GetBufferPointer(), dxbc->GetBufferSize(), nullptr, &compiled.ps))) {
		Check(false, "HUD backdrop shader");
		return;
	}
	D11PixelShader9 shader(nullptr, nullptr, 0, std::move(compiled));
	TargetPair targets[4]{};
	ComPtr<ID3D11ShaderResourceView> srvs[4];
	for (unsigned i = 0; i < 4; ++i) {
		if (!targets[i].Create(dev, 1u) || FAILED(dev->CreateShaderResourceView(targets[i].colorTex, nullptr, &srvs[i]))) {
			Check(false, "HUD backdrop surface %u", i);
			for (auto &t : targets) t.Release();
			return;
		}
	}
	FrameCmdBuffer buf;
	buf.Reset(80u);
	EmitFramePrologue(buf, targets[0]);
	EmitRS(buf, D3DRS_ZENABLE, FALSE);
	EmitRS(buf, D3DRS_ZWRITEENABLE, FALSE);
	EmitDrawQuadUP(buf, kW / 2, 0, kW, kH, 0.5f, 1, 0xffffffffu);
	for (unsigned i = 0; i < 3; ++i) {
		CmdStretchRect blit{};
		blit.srcTex = targets[i].colorTex; blit.srcSrv = srvs[i].Get();
		blit.dstTex = targets[i + 1].colorTex;
		blit.srcW = blit.dstW = kW; blit.srcH = blit.dstH = kH;
		if (i < 2) {
			blit.dstRtv = targets[i + 1].rtv;
			blit.hasSrcRect = blit.hasDstRect = blit.linearFilter = 1u;
			const LONG size = static_cast<LONG>(kW >> i);
			blit.srcRect = { 0, 0, size, size };
			blit.dstRect = { 0, 0, size / 2, size / 2 };
		}
		buf.Emit(CmdOp::StretchRect, blit);
	}
	buf.Emit(CmdOp::SetPS, CmdSetPS{ &shader });
	auto draw = [&](unsigned from, unsigned to) {
		buf.Emit(CmdOp::SetTargets, CmdSetTargets{ targets[to].rtv, nullptr, nullptr, nullptr, kW, kH });
		buf.Emit(CmdOp::SetTexture, CmdSetTexture{ 0u, srvs[from].Get(), targets[from].colorTex, 0u });
		EmitDrawQuadUP(buf, 0, 0, kW, kH, 0.5f, 1, 0xffffffffu);
		buf.Emit(CmdOp::SetTexture, CmdSetTexture{});
	};
	for (unsigned i = 0; i < 5; ++i) {
		draw(3, 2);
		draw(2, 3);
	}
	draw(3, 0);
	buf.Emit(CmdOp::SetPS, CmdSetPS{ nullptr });
	for (unsigned pass = 0; pass < 4; ++pass) {
		exec.Execute(buf, pass != 0, nullptr, targets[0].rtv);
		std::vector<Bgra8> px;
		Check(ReadbackBgra(dev, ctx, targets[0].colorTex, px), "HUD backdrop readback");
		if (!px.empty()) {
			const auto p = px[(kH / 2) * kW + kW / 2];
			Check(p.r >= 127u && p.r <= 128u && p.g == p.r && p.b == p.r,
			      "HUD backdrop pass %u: expected filtered gray, got %u,%u,%u", pass, p.r, p.g, p.b);
		}
	}
	// A bound but unmodified copy and an unrelated offscreen draw must still use the fast path.
	buf.Reset(81u);
	EmitFramePrologue(buf, targets[0]);
	CmdStretchRect copy{};
	copy.srcTex = targets[0].colorTex; copy.srcW = kW; copy.srcH = kH;
	copy.dstTex = targets[3].colorTex; copy.dstW = kW; copy.dstH = kH;
	buf.Emit(CmdOp::StretchRect, copy);
	buf.Emit(CmdOp::SetTargets, CmdSetTargets{ targets[3].rtv, nullptr, nullptr, nullptr, kW, kH });
	EmitRS(buf, D3DRS_ZENABLE, FALSE);
	buf.Emit(CmdOp::SetPS, CmdSetPS{ &shader });
	draw(3, 2);
	draw(3, 0);
	buf.Emit(CmdOp::SetPS, CmdSetPS{ nullptr });
	exec.Execute(buf, false, nullptr, targets[0].rtv);
	const float blue[4] = { 0, 0, 1, 1 };
	ctx->ClearRenderTargetView(targets[2].rtv, blue);
	exec.Execute(buf, true, nullptr, targets[0].rtv);
	std::vector<Bgra8> control;
	Check(ReadbackBgra(dev, ctx, targets[2].colorTex, control) && !control.empty() && control[0].b == 255,
	      "Unrelated offscreen surface must not be redrawn on Replay");
	for (auto &t : targets) t.Release();
}

void TestReplayStretchLimit(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	using namespace mc::gfx;
	TargetPair scene{}, scratch{}, overlay{};
	if (!scene.Create(dev, 1u) || !scratch.Create(dev, 1u) || !overlay.Create(dev, 1u)) {
		Check(false, "Replay copy targets");
		scene.Release(); scratch.Release(); overlay.Release();
		return;
	}
	const float green[4] = { 0, 1, 0, 1 };
	ctx->ClearRenderTargetView(overlay.rtv, green);
	for (unsigned count : { 16u, 17u, 32u }) {
		FrameCmdBuffer buf;
		buf.Reset(90u + count);
		EmitFramePrologue(buf, scene);
		CmdStretchRect copy{};
		copy.srcW = copy.dstW = kW;
		copy.srcH = copy.dstH = kH;
		copy.srcTex = scene.colorTex;
		copy.dstTex = scratch.colorTex;
		for (unsigned i = 1; i < count; ++i)
			buf.Emit(CmdOp::StretchRect, copy);
		// The final offscreen -> MAIN copy is the sole source of the on-screen overlay.
		copy.srcTex = overlay.colorTex;
		copy.dstTex = scene.colorTex;
		buf.Emit(CmdOp::StretchRect, copy);
		for (unsigned pass = 0; pass < 3; ++pass) {
			exec.Execute(buf, pass != 0, nullptr, scene.rtv);
			std::vector<Bgra8> px;
			Check(ReadbackBgra(dev, ctx, scene.colorTex, px) && !px.empty() &&
			      px[0].g == 255 && px[0].b == 0 && px[0].r == 0,
			      "Lost final offscreen -> MAIN copy at count %u pass %u", count, pass);
		}
	}
	scene.Release(); scratch.Release(); overlay.Release();
}

void TestPixelSamplerSlots(ID3D11Device *dev, ID3D11DeviceContext *ctx, mc::gfx::D3D11Executor &exec)
{
	using namespace mc::gfx;
	using Microsoft::WRL::ComPtr;
	static const char source[] = R"(
		Texture2D base : register(t0); SamplerState baseS : register(s0);
		Texture2D detail : register(t7); SamplerState detailS : register(s7);
		Texture2D flakes : register(t8); SamplerState flakesS : register(s8);
		Texture2D mask : register(t15); SamplerState maskS : register(s15);
		float4 main() : SV_Target {
			float2 uv = float2(1.25, 0.25);
			return base.Sample(baseS, uv) + detail.Sample(detailS, uv) + flakes.Sample(flakesS, uv) + mask.Sample(maskS, uv);
		}
	)";
	ComPtr<ID3DBlob> dxbc;
	TranspiledShader compiled{};
	compiled.isPixelShader = true;
	compiled.majorVer = 3;
	compiled.samplerMask = 0x8181u;
	if (FAILED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &dxbc, nullptr)) ||
	    FAILED(dev->CreatePixelShader(dxbc->GetBufferPointer(), dxbc->GetBufferSize(), nullptr, &compiled.ps))) {
		Check(false, "Create independent high-slot pixel shader");
		return;
	}
	D11PixelShader9 shader(nullptr, nullptr, 0, std::move(compiled));
	const uint32_t colors[5][2] = {{0x00000030u, 0u}, {0u, 0x00008000u}, {0xffc00000u, 0u}, {0x00000010u, 0u}, {0u, 0x00002000u}};
	const uint32_t slots[5] = {0u, 8u, 15u, 7u, 8u};
	ComPtr<ID3D11Texture2D> tex[5];
	ComPtr<ID3D11ShaderResourceView> srv[5];
	const D3D11_TEXTURE2D_DESC td{ 2, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE,
	                               D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	for (unsigned i = 0; i < 5; ++i) {
		const D3D11_SUBRESOURCE_DATA data{ colors[i], 8, 0 };
		if (FAILED(dev->CreateTexture2D(&td, &data, &tex[i])) || FAILED(dev->CreateShaderResourceView(tex[i].Get(), nullptr, &srv[i]))) {
			Check(false, "Create t%u", slots[i]);
			return;
		}
	}
	TargetPair target{};
	if (!target.Create(dev, 1u)) { Check(false, "High-slot target"); return; }
	FrameCmdBuffer buf;
	buf.Reset(71u);
	EmitFramePrologue(buf, target);
	buf.Emit(CmdOp::SetSampler, CmdSetStageU32{ 8u, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP });
	EmitDrawQuadUP(buf, 0, 0, 1, 1, 0.5f, 1, 0xffffffffu);
	buf.Emit(CmdOp::SetPS, CmdSetPS{ &shader });
	for (unsigned i = 0; i < 4; ++i)
		buf.Emit(CmdOp::SetTexture, CmdSetTexture{ slots[i], srv[i].Get(), tex[i].Get(), 0u });
	buf.Emit(CmdOp::SetTexture, CmdSetTexture{ 16u, srv[4].Get(), tex[4].Get(), 0u });
	buf.Emit(CmdOp::SetSampler, CmdSetStageU32{ 16u, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP });
	EmitDrawQuadUP(buf, 0, 0, kW / 2, kH, 0.5f, 1, 0xffffffffu);
	buf.Emit(CmdOp::SetTexture, CmdSetTexture{ 8u, srv[4].Get(), tex[4].Get(), 0u });
	EmitDrawQuadUP(buf, kW / 2, 0, kW, kH, 0.5f, 1, 0xffffffffu);
	buf.Emit(CmdOp::SetPS, CmdSetPS{ nullptr });
	EmitDrawQuadUP(buf, 0, 0, 1, 1, 0.5f, 1, 0xffffffffu);
	for (unsigned i = 0; i < 4; ++i) buf.Emit(CmdOp::SetTexture, CmdSetTexture{ slots[i], nullptr, nullptr, 0u });
	for (bool replay : {false, true}) {
		exec.Execute(buf, replay, nullptr, target.rtv);
		ComPtr<ID3D11ShaderResourceView> bound8, bound15;
		ctx->PSGetShaderResources(8, 1, &bound8);
		ctx->PSGetShaderResources(15, 1, &bound15);
		Check(!bound8 && !bound15, "FFP kept upper shader resources replay=%d", replay);
		std::vector<Bgra8> px;
		Check(ReadbackBgra(dev, ctx, target.colorTex, px), "High-slot readback");
		if (!px.empty()) {
			const Bgra8 p = px[kW * kH / 2 + kW / 4];
			const Bgra8 q = px[kW * kH / 2 + 3 * kW / 4];
			Check(q.r == 64 && q.g == 32 && q.b == 192, "only s8 changed replay=%d pixel=%u,%u,%u", replay, q.r, q.g, q.b);
			Check(p.r == 64 && p.g == 128 && p.b == 192, "s0/s8/s15 replay=%d pixel=%u,%u,%u", replay, p.r, p.g, p.b);
		}
	}
	target.Release();
}

} // namespace

int main()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl{};
	const D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	if (FAILED(hr) || !dev || !ctx) {
		fprintf(stderr, "[FAIL] D3D11CreateDevice(WARP) failed hr=0x%08lX\n", static_cast<unsigned long>(hr));
		return 1;
	}

	mc::gfx::D3D11Executor exec;
	if (!exec.Init(dev, ctx)) {
		fprintf(stderr, "[FAIL] D3D11Executor::Init failed\n");
		ctx->Release(); dev->Release();
		return 1;
	}

	TestMoonReplay(dev, ctx, exec, true);
	TestMoonReplay(dev, ctx, exec, false);
	Test1_ReplayTurningRadarMask(dev, ctx, exec);
	TestPixelSamplerSlots(dev, ctx, exec);
	Test2_Msaa4xDrawUpRadarMask(dev, ctx, exec);
	Test3_TightDeltaRhwCoplanarBias(dev, ctx, exec);
	TestDepthAfterStretch(dev, ctx, exec);
	TestReplayHudBackdrop(dev, ctx, exec);
	TestReplayStretchLimit(dev, ctx, exec);

	exec.Shutdown();
	ctx->Release();
	dev->Release();

	if (g_fails != 0) {
		fprintf(stderr, "radar_zmask: %d failure(s)\n", g_fails);
		return 1;
	}
	printf("radar_zmask: PASS (MoonReplay + ReplayTurn45deg + Msaa4xDrawUP + TightDeltaRhwBias + DepthAfterStretch + ReplayHudBackdrop + ReplayStretchLimit)\n");
	return 0;
}
