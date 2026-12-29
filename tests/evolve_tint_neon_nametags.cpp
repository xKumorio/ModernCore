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

#include "core/config.h"
#include "core/local_live_pose_iface.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_device9.h"
#include "gfx/d3d_util.h"
#include "gfx/world2d_reproj.h"
#include "input/camera_1000hz.h"
#include "retained/im3d_shadow_motion.h"
#include "retained/motion_tracker.h"
#include "retained/world2d_anchors.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;

struct Fixture {
	friend void Record(Fixture, Device *, FrameCmdBuffer *);
};
template<auto Current>
struct Access {
	friend void Record(Fixture, Device *device, FrameCmdBuffer *buffer) { device->*Current = buffer; }
};
template struct Access<&Device::m_curCmd>;

struct W2dFixture {
	friend void SeedW2d(W2dFixture, World2DReproj *, const D3DMATRIX &, const D3DMATRIX &,
	                    uint32_t, uint32_t, const World2DAnchor *, uint32_t);
};
template<auto Active, auto VpW, auto VpH, auto SimV, auto SimP, auto Cnt, auto Ancs>
struct W2dAccess {
	friend void SeedW2d(W2dFixture, World2DReproj *w, const D3DMATRIX &v, const D3DMATRIX &p,
	                    uint32_t vpW, uint32_t vpH, const World2DAnchor *ancs, uint32_t count)
	{
		w->*Active = true;
		w->*VpW    = vpW;
		w->*VpH    = vpH;
		w->*SimV   = v;
		w->*SimP   = p;
		w->*Cnt    = count;
		for (uint32_t i = 0u; i < count; ++i)
			(w->*Ancs)[i + 1u] = ancs[i];
	}
};
template struct W2dAccess<&World2DReproj::m_active, &World2DReproj::m_vpW, &World2DReproj::m_vpH,
                          &World2DReproj::m_simView, &World2DReproj::m_simProj,
                          &World2DReproj::m_anchorCount, &World2DReproj::m_anchors>;

int g_failures = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		printf("FAIL: %s\n", msg);
		++g_failures;
	}
}

D3DMATRIX IdentityMat()
{
	D3DMATRIX m{};
	m._11 = m._22 = m._33 = m._44 = 1.0f;
	return m;
}

D3DMATRIX MakePerspLH(float fovY, float aspect, float zn, float zf)
{
	D3DMATRIX p{};
	const float ys = 1.0f / tanf(fovY * 0.5f);
	p._11 = ys / aspect;
	p._22 = ys;
	p._33 = zf / (zf - zn);
	p._34 = 1.0f;
	p._43 = -zn * zf / (zf - zn);
	return p;
}

D3DMATRIX MakeLookAtLH(float ex, float ey, float ez, float tx, float ty, float tz)
{
	float fx = tx - ex, fy = ty - ey, fz = tz - ez;
	const float fl = sqrtf(fx * fx + fy * fy + fz * fz);
	fx /= fl; fy /= fl; fz /= fl;
	// Up = (0, 0, 1)
	float rx = 0.0f * fz - 1.0f * fy;
	float ry = 1.0f * fx - 0.0f * fz;
	float rz = 0.0f * fy - 0.0f * fx;
	const float rl = sqrtf(rx * rx + ry * ry + rz * rz);
	rx /= rl; ry /= rl; rz /= rl;
	const float ux = fy * rz - fz * ry;
	const float uy = fz * rx - fx * rz;
	const float uz = fx * ry - fy * rx;
	D3DMATRIX v{};
	v._11 = rx; v._12 = ux; v._13 = fx; v._14 = 0.0f;
	v._21 = ry; v._22 = uy; v._23 = fy; v._24 = 0.0f;
	v._31 = rz; v._32 = uz; v._33 = fz; v._34 = 0.0f;
	v._41 = -(ex * rx + ey * ry + ez * rz);
	v._42 = -(ex * ux + ey * uy + ez * uz);
	v._43 = -(ex * fx + ey * fy + ez * fz);
	v._44 = 1.0f;
	return v;
}

constexpr DWORD Op(DWORD code, DWORD params) { return code | (params << 24); }

// Minimal vs_3_0 pass-through: o0 (POSITION) = v0, o1 (COLOR0) = c0
const std::vector<DWORD> kDepthBiasVs = {
	D3DVS_VERSION(3, 0),
	Op(D3DSIO_DCL, 2), 0x80000000u, 0x900F0000u, // dcl_position v0
	Op(D3DSIO_DCL, 2), 0x80000000u, 0xE00F0000u, // dcl_position o0
	Op(D3DSIO_DCL, 2), 0x8000000Au, 0xE00F0001u, // dcl_color o1
	Op(D3DSIO_MOV, 2), 0xE00F0000u, 0x90E40000u, // mov o0, v0
	Op(D3DSIO_MOV, 2), 0xE00F0001u, 0xA0E40000u, // mov o1, c0
	D3DSIO_END
};

// Minimal ps_3_0: oC0 = v0 (COLOR0)
const std::vector<DWORD> kDepthBiasPs = {
	D3DPS_VERSION(3, 0),
	Op(D3DSIO_DCL, 2), 0x8000000Au, 0x900F0000u, // dcl_color v0
	Op(D3DSIO_MOV, 2), 0x800F0800u, 0x90E40000u, // mov oC0, v0
	D3DSIO_END
};

void TestExactClipSpaceDepthBiasOnWarp()
{
	ID3D11Device *d3dDev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	const D3D_FEATURE_LEVEL req = D3D_FEATURE_LEVEL_11_0;
	D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                                     &req, 1, D3D11_SDK_VERSION, &d3dDev, &got, &ctx);
	Check(SUCCEEDED(hr) && d3dDev && ctx, "WARP D3D11 device created");
	if (!d3dDev || !ctx) return;

	auto exec = std::make_unique<D3D11Executor>();
	Check(exec->Init(d3dDev, ctx), "D3D11Executor::Init");

	D3D11_TEXTURE2D_DESC td{};
	td.Width = 16; td.Height = 16; td.MipLevels = 1; td.ArraySize = 1;
	td.Format = DXGI_FORMAT_B8G8R8A8_UNORM; td.SampleDesc = { 1, 0 };
	td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr, *stgTex = nullptr, *dsTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11DepthStencilView *dsv = nullptr;
	d3dDev->CreateTexture2D(&td, nullptr, &rtTex);
	d3dDev->CreateRenderTargetView(rtTex, nullptr, &rtv);
	td.Usage = D3D11_USAGE_STAGING; td.BindFlags = 0; td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	d3dDev->CreateTexture2D(&td, nullptr, &stgTex);

	D3D11_TEXTURE2D_DESC dd{};
	dd.Width = 16; dd.Height = 16; dd.MipLevels = 1; dd.ArraySize = 1;
	dd.Format = DXGI_FORMAT_D32_FLOAT; dd.SampleDesc = { 1, 0 };
	dd.Usage = D3D11_USAGE_DEFAULT; dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
	d3dDev->CreateTexture2D(&dd, nullptr, &dsTex);
	d3dDev->CreateDepthStencilView(dsTex, nullptr, &dsv);

	D3DPRESENT_PARAMETERS pp{};
	pp.BackBufferWidth = 16; pp.BackBufferHeight = 16; pp.Windowed = TRUE;
	auto dev = std::make_unique<Device>(nullptr, nullptr, pp, 0, D3DDEVTYPE_HAL, 0);
	TranspiledShader tv{}, tp{};
	Check(TranspileD3D9Shader(d3dDev, kDepthBiasVs.data(), kDepthBiasVs.size(), tv) && tv.vs, "Transpile custom depth-bias VS");
	Check(TranspileD3D9Shader(d3dDev, kDepthBiasPs.data(), kDepthBiasPs.size(), tp) && tp.ps, "Transpile custom depth-bias PS");
	if (!tv.vs || !tp.ps) return;
	auto *vs = new D11VertexShader9(dev.get(), kDepthBiasVs.data(), kDepthBiasVs.size(), std::move(tv));
	auto *ps = new D11PixelShader9(dev.get(), kDepthBiasPs.data(), kDepthBiasPs.size(), std::move(tp));

	// Perspective projection with zn=1, zf=100: z_d3d9 = 100*(d - 1)/(99*d) => d = 100/(100 - 99*z_d3d9).
	const D3DMATRIX persp = MakePerspLH(1.5707963f, 1.0f, 1.0f, 100.0f);
	auto viewDepthForZ = [](float zD3d9) -> float { return 100.0f / (100.0f - 99.0f * zD3d9); };

	uint32_t seq = 1u;
	auto runDepthCase = [&](bool useCustomVs, float baseZ, float secondZ, float depthBiasF) -> uint32_t {
		FrameCmdBuffer cmd;
		cmd.Reset(seq++);
		Record(Fixture{}, dev.get(), &cmd);
		cmd.Emit(CmdOp::SetTargets, CmdSetTargets{ rtv, dsv, nullptr, nullptr, 16u, 16u });
		cmd.Emit(CmdOp::SetViewport, CmdSetViewport{ { 0, 0, 16, 16, 0.0f, 1.0f } });
		cmd.Emit(CmdOp::Clear, CmdClear{ rtv, dsv, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF000000u, 1.0f, 0u, 0u, {} });

		const D3DMATRIX id = IdentityMat();
		dev->SetTransform(D3DTS_WORLD, &id);
		dev->SetTransform(D3DTS_VIEW, &id);
		dev->SetTransform(D3DTS_PROJECTION, &persp);
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_ZENABLE, TRUE);
		dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
		dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS);
		dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
		dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		dev->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS, 0u);
		dev->SetRenderState(D3DRS_DEPTHBIAS, 0u);
		dev->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE);
		dev->SetVertexShader(nullptr);
		dev->SetPixelShader(nullptr);

		struct Vtx { float x, y, z; DWORD col; };
		const float baseD = viewDepthForZ(baseZ);
		const Vtx baseTri[3] = {
			{ -2.0f * baseD, -2.0f * baseD, baseD, 0xFF0000FFu }, // blue
			{ -2.0f * baseD,  6.0f * baseD, baseD, 0xFF0000FFu },
			{  6.0f * baseD, -2.0f * baseD, baseD, 0xFF0000FFu }
		};
		dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1u, baseTri, sizeof(Vtx));

		DWORD biasBits = 0u;
		memcpy(&biasBits, &depthBiasF, 4u);
		dev->SetRenderState(D3DRS_DEPTHBIAS, biasBits);
		if (useCustomVs) {
			dev->SetVertexShader(vs);
			dev->SetPixelShader(ps);
			const float red[4] = { 1.0f, 0.0f, 0.0f, 1.0f };
			dev->SetVertexShaderConstantF(0u, red, 1u);
			const float cTri[9] = { -1.0f, -1.0f, secondZ, -1.0f, 3.0f, secondZ, 3.0f, -1.0f, secondZ };
			dev->SetFVF(D3DFVF_XYZ);
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1u, cTri, 3u * sizeof(float));
		} else {
			const float secD = viewDepthForZ(secondZ);
			const Vtx overTri[3] = {
				{ -2.0f * secD, -2.0f * secD, secD, 0xFFFF0000u }, // red
				{ -2.0f * secD,  6.0f * secD, secD, 0xFFFF0000u },
				{  6.0f * secD, -2.0f * secD, secD, 0xFFFF0000u }
			};
			dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1u, overTri, sizeof(Vtx));
		}
		dev->SetVertexShader(nullptr);
		dev->SetPixelShader(nullptr);
		dev->SetRenderState(D3DRS_DEPTHBIAS, 0u);
		Record(Fixture{}, dev.get(), nullptr);

		exec->Execute(cmd, false, nullptr, rtv);
		ctx->CopyResource(stgTex, rtTex);
		D3D11_MAPPED_SUBRESOURCE ms{};
		uint32_t px = 0u;
		if (SUCCEEDED(ctx->Map(stgTex, 0, D3D11_MAP_READ, 0, &ms)) && ms.pData) {
			memcpy(&px, static_cast<const uint8_t *>(ms.pData) + 8u * ms.RowPitch + 8u * 4u, 4u);
			ctx->Unmap(stgTex, 0);
		}
		return px;
	};

	// Test across TWO distinct D32_FLOAT RevZ exponent regimes:
	//   baseZ = 0.92 -> z_rev = 0.08 (exp -4, typical d=10m where old D32_FLOAT hardware bias doubled by 2x!)
	//   baseZ = 0.50 -> z_rev = 0.50 (exp -1, close-up d=2m where old hardware bias clamped at 16384!)
	for (const bool cust : { false, true }) {
		for (const float baseZ : { 0.92f, 0.50f }) {
			// Pushed +0.004 behind base, bias = -0.002 -> net +0.002 behind -> MUST stay behind (blue, NOT overshoot!)
			const uint32_t stayBehind = runDepthCase(cust, baseZ, baseZ + 0.004f, -0.002f);
			Check((stayBehind & 0x00FFFFFFu) == 0x000000FFu,
			      cust ? "CustomVS: -0.002 bias must NOT overshoot +0.004 offset"
			           : "FfpVS: -0.002 bias must NOT overshoot +0.004 offset");

			// Pushed +0.004 behind base, bias = -0.006 -> net -0.002 in front -> MUST win D3DCMP_LESS (red!)
			const uint32_t winFront = runDepthCase(cust, baseZ, baseZ + 0.004f, -0.006f);
			Check((winFront & 0x00FFFFFFu) == 0x00FF0000u,
			      cust ? "CustomVS: -0.006 bias must pull +0.004 offset in front"
			           : "FfpVS: -0.006 bias must pull +0.004 offset in front");
		}
	}

	vs->Release(); ps->Release();
	dsv->Release(); dsTex->Release();
	rtv->Release(); rtTex->Release(); stgTex->Release();
	exec->Shutdown();
	dev.reset();
	exec.reset();
	ctx->Release(); d3dDev->Release();
}

void TestCustomVsVehicleNeonMotionAttribution()
{
	mc::g_cfg.cameraInterp = true;
	const D3DMATRIX view = MakeLookAtLH(1220.0f, -905.0f, 19.0f, 1234.5f, -890.25f, 15.75f);
	const D3DMATRIX proj = MakePerspLH(1.1f, 16.0f / 9.0f, 0.9f, 500.0f);
	const D3DMATRIX vp   = MulMat4(view, proj);

	// Vehicle matrix rotated + translated to (1234.5, -890.25, 15.75)
	const float yaw = 0.73f;
	D3DMATRIX vehW = IdentityMat();
	vehW._11 =  cosf(yaw); vehW._12 = sinf(yaw);
	vehW._21 = -sinf(yaw); vehW._22 = cosf(yaw);
	vehW._41 = 1234.5f; vehW._42 = -890.25f; vehW._43 = 15.75f;
	const D3DMATRIX wvp = MulMat4(vehW, vp);

	// Evolve NEON_VS uploads transpose(vehW * view * proj) into c0..c3 (column-major dp4).
	float cCol[16]{};
	const float *fw = &wvp._11;
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			cCol[c * 4 + r] = fw[r * 4 + c];

	float wp[3]{};
	Check(mc::retained::ExtractCustomVsClipOriginWorld(cCol, view, proj, true, wp), "Extract col-major WVP origin");
	Check(fabsf(wp[0] - 1234.5f) < 0.01f && fabsf(wp[1] + 890.25f) < 0.01f && fabsf(wp[2] - 15.75f) < 0.01f,
	      "Col-major WVP origin matches exact vehicle world pos");

	float wpRow[3]{};
	Check(mc::retained::ExtractCustomVsClipOriginWorld(&wvp._11, view, proj, false, wpRow), "Extract row-major WVP origin");
	Check(fabsf(wpRow[0] - 1234.5f) < 0.01f && fabsf(wpRow[1] + 890.25f) < 0.01f && fabsf(wpRow[2] - 15.75f) < 0.01f,
	      "Row-major WVP origin matches exact vehicle world pos");

	mc::retained::RecordRenderedVehiclePos(1234.5f, -890.25f, 15.75f, 77u, 1001ull);
	mc::retained::RecordRenderedVehiclePos(1250.0f, -870.0f, 15.75f, 88u, 1001ull);
	// Post-CShadows::RenderStoredShadows hooks (Evolve VEHICLENEON) run AFTER ClearStoredShadowMotionBoxes()!
	mc::retained::ClearStoredShadowMotionBoxes();
	Check(mc::retained::ResolveCustomVsVehicleMotionId(cCol, view, proj, 1001ull) == 77u,
	      "Custom-VS neon draw after ClearStoredShadowMotionBoxes resolves exact vehicle motionId");
	Check(mc::retained::ResolveCustomVsVehicleMotionId(cCol, view, proj, 1002ull) == 0u,
	      "Custom-VS neon draw rejects stale previous-frame vehicle positions");

	// Slightly camera-shifted VEHICLETINT origin (0.6m) still resolves to vehicle 77.
	D3DMATRIX tintW = vehW;
	tintW._41 += 0.6f;
	const D3DMATRIX tintWvp = MulMat4(tintW, vp);
	float tintCol[16]{};
	const float *ftw = &tintWvp._11;
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			tintCol[c * 4 + r] = ftw[r * 4 + c];
	Check(mc::retained::ResolveCustomVsVehicleMotionId(tintCol, view, proj, 1001ull) == 77u,
	      "Camera-shifted VEHICLETINT draw within 1.0m resolves vehicle motionId");

	// Unrelated static world matrix far away must NOT falsely steal a vehicle's motionId.
	D3DMATRIX farW = IdentityMat();
	farW._41 = 1234.5f + 5.0f; farW._42 = -890.25f; farW._43 = 15.75f;
	const D3DMATRIX farWvp = MulMat4(farW, vp);
	float farCol[16]{};
	const float *ffw = &farWvp._11;
	for (int r = 0; r < 4; ++r)
		for (int c = 0; c < 4; ++c)
			farCol[c * 4 + r] = ffw[r * 4 + c];
	Check(mc::retained::ResolveCustomVsVehicleMotionId(farCol, view, proj, 1001ull) == 0u,
	      "Static draw 5m away from vehicle stays static (motionId=0)");

	// Drive-by modes (55, 65) use the same 80m vehicle camera arm limit & detailed cars get >=512 local motion slots.
	Check(mc::input::MaxSubtickCameraArmSq(55) == 6400.0f && mc::input::MaxSubtickCameraArmSq(65) == 6400.0f,
	      "Drive-by camera modes 55/65 use 80m vehicle arm limit");
	Check(mc::retained::kMaxLocalMotionSlots >= 512u,
	      "LocalLivePose supports >=512 vehicle sub-atomic motion slots");
}

void TestEvolveNametagCoalescingAndVehicleAnchor()
{
	ID3D11Device *d3dDev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	const D3D_FEATURE_LEVEL req = D3D_FEATURE_LEVEL_11_0;
	D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                                     &req, 1, D3D11_SDK_VERSION, &d3dDev, &got, &ctx);
	Check(SUCCEEDED(hr) && d3dDev && ctx, "WARP D3D11 device for World2D test");
	if (!d3dDev || !ctx) return;

	World2DReproj w2d;
	Check(w2d.Init(d3dDev), "World2DReproj::Init");

	// Anchor 1: target player (ped at screen 1200, 310)
	// Anchor 2: distractor background ped right behind the top icon (1170, 235)
	// Anchor 3: distractor background ped right behind the right-edge sub-badge (1330, 270)
	// Anchor 4: vehicle anchor at (600, 460) with nametag floating 110px above (y=320..350)
	World2DAnchor ancs[4]{};
	ancs[0].worldPos[0] = 10; ancs[0].worldPos[1] = 20; ancs[0].worldPos[2] = 5;
	ancs[0].screenPos[0] = 1235.0f; ancs[0].screenPos[1] = 310.0f; ancs[0].simDepthZ = 15.0f; ancs[0].flags = kW2DKindPed;

	ancs[1].worldPos[0] = 50; ancs[1].worldPos[1] = 80; ancs[1].worldPos[2] = 5;
	ancs[1].screenPos[0] = 1170.0f; ancs[1].screenPos[1] = 238.0f; ancs[1].simDepthZ = 45.0f; ancs[1].flags = kW2DKindPed;

	ancs[2].worldPos[0] = 60; ancs[2].worldPos[1] = 90; ancs[2].worldPos[2] = 5;
	ancs[2].screenPos[0] = 1326.0f; ancs[2].screenPos[1] = 272.0f; ancs[2].simDepthZ = 55.0f; ancs[2].flags = kW2DKindPed;

	ancs[3].worldPos[0] = -15; ancs[3].worldPos[1] = 25; ancs[3].worldPos[2] = 5;
	ancs[3].screenPos[0] = 600.0f; ancs[3].screenPos[1] = 460.0f; ancs[3].simDepthZ = 12.0f; ancs[3].flags = kW2DKindVehicle;

	const D3DMATRIX simV = IdentityMat();
	const D3DMATRIX simP = MakePerspLH(1.1f, 16.0f / 9.0f, 0.9f, 500.0f);
	// Seed directly without calling BeginSimFrame() so desktop cursor visibility doesn't suppress World2D.
	SeedW2d(W2dFixture{}, &w2d, simV, simP, 1920u, 1080u, ancs, 4u);

	D3DMATRIX ortho{};
	ortho._11 = 2.0f / 1920.0f; ortho._22 = -2.0f / 1080.0f; ortho._33 = 1.0f; ortho._44 = 1.0f;
	ortho._41 = -1.0f; ortho._42 = 1.0f;

	auto tagRect = [&](float x0, float y0, float x1, float y1, uint32_t primCount) -> uint16_t {
		struct V { float x, y, z; };
		std::vector<V> verts;
		std::vector<uint16_t> idxs;
		const uint32_t quads = (primCount + 1u) / 2u;
		for (uint32_t q = 0u; q < quads; ++q) {
			const float t0 = static_cast<float>(q) / static_cast<float>(quads);
			const float t1 = static_cast<float>(q + 1u) / static_cast<float>(quads);
			const float qx0 = x0 + (x1 - x0) * t0, qx1 = x0 + (x1 - x0) * t1;
			const uint16_t b = static_cast<uint16_t>(verts.size());
			verts.push_back({ qx0, y0, 0.0f });
			verts.push_back({ qx1, y0, 0.0f });
			verts.push_back({ qx1, y1, 0.0f });
			verts.push_back({ qx0, y1, 0.0f });
			idxs.push_back(b); idxs.push_back(b + 1u); idxs.push_back(b + 2u);
			idxs.push_back(b); idxs.push_back(b + 2u); idxs.push_back(b + 3u);
		}
		RECT sc{ 0, 0, 1920, 1080 };
		uint32_t tagBase = UINT32_MAX;
		const bool ok = w2d.TagIndexedDraw(ctx,
		                                   reinterpret_cast<const uint8_t *>(verts.data()),
		                                   static_cast<uint32_t>(verts.size() * sizeof(V)), sizeof(V),
		                                   reinterpret_cast<const uint8_t *>(idxs.data()),
		                                   static_cast<uint32_t>(idxs.size() * sizeof(uint16_t)), DXGI_FORMAT_R16_UINT,
		                                   D3DPT_TRIANGLELIST, quads * 2u, 0, 0u, static_cast<uint32_t>(verts.size()), 0u,
		                                   false, ortho, 0u, 0u, 1920u, 1080u, false, sc, tagBase);
		if (!ok || tagBase == UINT32_MAX) return 0u;
		// Read back tag from TagVb via staging buffer? Easier: test via broadcast tag check + tag buffer readback.
		D3D11_BUFFER_DESC sd{};
		sd.ByteWidth = 4u; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ID3D11Buffer *stg = nullptr;
		if (FAILED(d3dDev->CreateBuffer(&sd, nullptr, &stg)) || !stg) return 0u;
		const uint32_t byteOff = World2DReproj::TagBufferIndex(tagBase) * 2u;
		const D3D11_BOX bx{ byteOff, 0u, 0u, byteOff + 2u, 1u, 1u };
		ctx->CopySubresourceRegion(stg, 0, 0, 0, 0, w2d.TagVb(), 0, &bx);
		D3D11_MAPPED_SUBRESOURCE ms{};
		uint16_t aid = 0u;
		if (SUCCEEDED(ctx->Map(stg, 0, D3D11_MAP_READ, 0, &ms)) && ms.pData) {
			memcpy(&aid, ms.pData, 2u);
			ctx->Unmap(stg, 0);
		}
		stg->Release();
		return aid;
	};

	// 1. Main Evolve custom nametag pill (matches anchor 1)
	const uint16_t pillAid = tagRect(1157.0f, 254.0f, 1320.0f, 285.0f, 300u);
	Check(pillAid == 1u, "Evolve main nametag pill matches ped anchor 1");

	// 2. Top status icon sitting directly above pill (despite distractor anchor 2 directly on top of it!)
	const uint16_t topIconAid = tagRect(1158.0f, 224.0f, 1187.0f, 253.0f, 2u);
	Check(topIconAid == 1u, "Evolve top status icon coalesces to parent pill anchor 1");

	// 3. Right-edge sub-badge overlapping right edge of pill (despite distractor anchor 3 directly on top of it!)
	const uint16_t subBadgeAid = tagRect(1318.0f, 263.0f, 1334.0f, 279.0f, 58u);
	Check(subBadgeAid == 1u, "Evolve right-edge sub-badge coalesces to parent pill anchor 1");

	// 4. Stacked typing indicator directly above pill
	const uint16_t typingAid = tagRect(1190.0f, 232.0f, 1286.0f, 250.0f, 24u);
	Check(typingAid == 1u, "Evolve stacked line above pill coalesces to parent pill anchor 1");

	// 5. Driver nametag floating 110px above vehicle anchor 4 (ped occluded behind tinted glass)
	const uint16_t vehTagAid = tagRect(520.0f, 320.0f, 680.0f, 350.0f, 260u);
	Check(vehTagAid == 4u, "In-vehicle Evolve nametag 110px above car matches vehicle anchor 4");

	w2d.Shutdown();
	ctx->Release(); d3dDev->Release();
}

void TestMotionVelocityMatchRejectsStationaryAndOrthogonalNametags()
{
	auto &mt = mc::retained::MotionTracker::Instance();
	mt.ResetAll();
	const uint64_t fid = 42u;
	// Running local ped moving +7 cm/tick in X with -3 mm Z bob.
	const float runnerPos[3] = { 10.0f, 20.0f, 1.0f };
	const float runnerNeg[3] = { -0.070f, 0.0f, 0.003f };
	const uint32_t runnerMid = mt.AddTranslationMotion(fid, runnerPos, runnerNeg);
	Check(runnerMid != 0u, "Runner motion slot allocated");

	// Stationary remote player's nametag 2 m away shifts -3 mm or -6 mm in Z from dist * 0.0475 as local ped runs (#457).
	const float staticTagPos[3] = { 12.0f, 20.0f, 2.2f };
	Check(!mt.MotionIdMatchesVelocityAtPoint(runnerMid, staticTagPos, 0.0f, 0.0f, -0.003f),
	      "Stationary nametag 3mm Z-drift must not hijack running ped motion");
	Check(!mt.MotionIdMatchesVelocityAtPoint(runnerMid, staticTagPos, 0.0f, 0.0f, -0.006f),
	      "Stationary nametag 6mm Z-drift must not hijack orthogonal running ped motion");

	// Walking remote ped (+1.5 cm/tick) must not hijack a sprinting ped (+7 cm/tick) in the same direction.
	Check(!mt.MotionIdMatchesVelocityAtPoint(runnerMid, staticTagPos, 0.015f, 0.0f, 0.0f),
	      "Slow walking nametag must not hijack sprinting ped motion");

	// Diagonal runner (+4 cm X, +5 cm Y) must not hijack a ped running purely in X (+7 cm X).
	Check(!mt.MotionIdMatchesVelocityAtPoint(runnerMid, staticTagPos, 0.040f, 0.050f, 0.0f),
	      "Diagonal nametag (>45 deg off) must not hijack X-axis runner");

	// True co-moving nametag above the running ped matches cleanly.
	Check(mt.MotionIdMatchesVelocityAtPoint(runnerMid, runnerPos, 0.070f, 0.005f, -0.002f),
	      "Co-moving nametag matches its own running ped");

	// High-speed car nametag (+1.50 m X, +0.20 m Y) matches its own car (+1.45 m X, +0.15 m Y).
	const float carPos[3] = { 50.0f, 20.0f, 1.5f };
	const float carNeg[3] = { -1.45f, -0.15f, 0.0f };
	const uint32_t carMid = mt.AddTranslationMotion(fid, carPos, carNeg);
	Check(carMid != 0u && mt.MotionIdMatchesVelocityAtPoint(carMid, carPos, 1.50f, 0.20f, 0.01f),
	      "High-speed vehicle nametag matches its own vehicle");

	mt.ResetAll();
}

} // namespace

int main()
{
	TestExactClipSpaceDepthBiasOnWarp();
	TestCustomVsVehicleNeonMotionAttribution();
	TestEvolveNametagCoalescingAndVehicleAnchor();
	TestMotionVelocityMatchRejectsStationaryAndOrthogonalNametags();
	if (g_failures == 0) printf("PASS: evolve_tint_neon_nametags\n");
	return g_failures;
}
