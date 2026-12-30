// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for #258 / #400093:
// 1. Frame-start offscreen RT passes (m_mainColorDirtyThisFrame == false, m_curCmd->CmdBytes() > 0)
//    isolate into m_offscreenCmd so Arizona/SA-MP 512x512 SetObjectMaterialText readbacks do NOT flush m_curCmd.
// 2. Offscreen isolation tracks m_offscreenNeedsStaticDrain accurately: false when no inflight static texture is sampled,
//    true when a texture with pending async static uploads is bound during offscreen draw.
// 3. Cached FontAtlas textures on a ProxyD3D11Device9 never leak or pin the device refcount on final Release().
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

#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_device9.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"

#include <cstdio>
#include <wrl/client.h>

using namespace mc::gfx;
using Microsoft::WRL::ComPtr;

namespace {
template<class Tag, auto member> struct Access {
	Access() { Tag::value = member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag, member> Access<Tag, member>::inst{};

struct Cur       { inline static FrameCmdBuffer *ProxyD3D11Device9::*value{}; };
struct MainColor { inline static D11Surface9 *ProxyD3D11Device9::*value{}; };
struct CurRT     { inline static D11Surface9 *ProxyD3D11Device9::*value{}; };
struct Presenter { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct Dev11     { inline static ID3D11Device *D3D11Presenter::*value{}; };
struct Dirty     { inline static bool ProxyD3D11Device9::*value{}; };
struct Off       { inline static FrameCmdBuffer ProxyD3D11Device9::*value{}; };
struct OffDirty  { inline static bool ProxyD3D11Device9::*value{}; };
struct NeedDrain { inline static bool ProxyD3D11Device9::*value{}; };
struct CurSlot   { inline static int ProxyD3D11Device9::*value{}; };
struct ReplayBlk { inline static ReplayBlockTrace ProxyD3D11Device9::*value{}; };
struct CheckDraw { inline static void (ProxyD3D11Device9::*value)(bool, bool){}; };
struct SyncHeld  { inline static void (ProxyD3D11Device9::*value)(){}; };
template struct Access<Cur,       &ProxyD3D11Device9::m_curCmd>;
template struct Access<MainColor, &ProxyD3D11Device9::m_mainColor>;
template struct Access<CurRT,     &ProxyD3D11Device9::m_curRT>;
template struct Access<Presenter, &ProxyD3D11Device9::m_presenter>;
template struct Access<Dev11,     &D3D11Presenter::m_dev>;
template struct Access<Dirty,     &ProxyD3D11Device9::m_mainColorDirtyThisFrame>;
template struct Access<Off,       &ProxyD3D11Device9::m_offscreenCmd>;
template struct Access<OffDirty,  &ProxyD3D11Device9::m_offscreenDirty>;
template struct Access<NeedDrain, &ProxyD3D11Device9::m_offscreenNeedsStaticDrain>;
template struct Access<CurSlot,   &ProxyD3D11Device9::m_curSlot>;
template struct Access<ReplayBlk, &ProxyD3D11Device9::m_replayBlocks>;
template struct Access<CheckDraw, &ProxyD3D11Device9::CheckOffscreenDrawHazard>;
template struct Access<SyncHeld,  &ProxyD3D11Device9::SyncHeldDeviceRefs>;

int g_failures = 0;
void Check(bool ok, const char *what)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok) ++g_failures;
}
} // namespace

int main()
{
	ComPtr<ID3D11Device> warp;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &warp, nullptr, nullptr))) {
		std::puts("offscreen_frame_start_iso: SKIPPED (no WARP device)");
		return 0;
	}

	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, D3DCREATE_MULTITHREADED);
	auto *main = new FrameCmdBuffer;
	main->Reset(1u);
	// Simulate frame start right after PresentLocked: ReplayAllStateToCmd already populated m_curCmd,
	// while m_mainColorDirtyThisFrame is still false (exact Arizona SetObjectMaterialText state).
	main->Emit(CmdOp::SetRS, CmdSetU32{ D3DRS_ZENABLE, TRUE });
	dev->*Cur::value = main;
	dev->*Dirty::value = false;
	(dev->*Presenter::value).*Dev11::value = warp.Get();

	IDirect3DSurface9 *mainRt = nullptr, *rt = nullptr, *cpu = nullptr;
	IDirect3DTexture9 *tex = nullptr;
	Check(SUCCEEDED(dev->CreateRenderTarget(1920, 1080, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &mainRt, nullptr)) &&
	      SUCCEEDED(dev->CreateRenderTarget(512, 512, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr)) &&
	      SUCCEEDED(dev->CreateOffscreenPlainSurface(512, 512, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, nullptr)) &&
	      SUCCEEDED(dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)),
	      "create main RT, 512x512 offscreen RT, sysmem surface, and managed texture");
	dev->*MainColor::value = static_cast<D11Surface9 *>(mainRt);

	const uint64_t fid = dev->CurrentFrameId();
	dev->SetRenderTarget(0, rt);
	Check(dev->*Cur::value != main, "frame-start SetRenderTarget(512x512) isolates even when m_mainColorDirtyThisFrame==false");
	Check(!(dev->*NeedDrain::value), "fresh offscreen isolation starts with m_offscreenNeedsStaticDrain==false");

	// Drawing with a texture that has NO inflight static uploads keeps m_offscreenNeedsStaticDrain==false.
	dev->SetTexture(0, tex);
	(dev->*CheckDraw::value)(false, false);
	Check(dev->*Cur::value != main && !(dev->*NeedDrain::value),
	      "binding settled texture in offscreen iso does not require static upload drain");

	Check(SUCCEEDED(dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF112233u, 1.0f, 0u)), "Clear inside offscreen iso succeeds");
	Check(dev->SetRenderTarget(0, nullptr) == D3DERR_INVALIDCALL, "SetRenderTarget(0, nullptr) is rejected");
	Check(SUCCEEDED(dev->SetRenderTarget(0, mainRt)), "SetRenderTarget(0, mainRt) succeeds");
	Check(dev->*Cur::value == main && (dev->*OffDirty::value), "SetRenderTarget(mainRt) exits iso and marks m_offscreenDirty");
	Check(SUCCEEDED(dev->GetRenderTargetData(rt, cpu)), "GetRenderTargetData succeeds on frame-start isolated RT");
	auto *cpuSurf = static_cast<D11Surface9 *>(cpu);
	Check(cpuSurf->m_offCmdWriteFrame == fid && cpuSurf->m_mainCmdWriteFrame != fid,
	      "GetRenderTargetData tracks write in offscreen stream without tainting main stream");

	// Simulate an inflight static upload on tex level 0: CheckOffscreenDrawHazard MUST set m_offscreenNeedsStaticDrain==true.
	auto *tex9 = static_cast<D11Texture9 *>(tex);
	IDirect3DSurface9 *lvl0 = nullptr;
	if (SUCCEEDED(tex->GetSurfaceLevel(0, &lvl0)) && lvl0) {
		auto *s0 = static_cast<D11Surface9 *>(lvl0);
		s0->AddInflightUpload();
		Check(tex9->HasInflightUploads(), "D11Texture9::HasInflightUploads reflects level 0 inflight upload");
		dev->SetRenderTarget(0, rt);
		dev->SetTexture(0, tex);
		(dev->*CheckDraw::value)(false, false);
		Check(dev->*NeedDrain::value, "binding inflight static texture in offscreen iso sets m_offscreenNeedsStaticDrain=true");
		dev->SetRenderTarget(0, mainRt);
		s0->ReleaseInflightUpload();
		lvl0->Release();
	}

	// Regression #512 (report #604157): switching inside offscreen isolation from a clean RT (rt)
	// directly to another offscreen RT already marked m_noOffscreenIso (e.g. shadow/blur RT pool)
	// must exit isolation cleanly without flushing main or setting ReplayBlockTrace::OffscreenConflict.
	IDirect3DSurface9 *rtNoIso = nullptr;
	IDirect3DSurface9 *dirtyDs = nullptr;
	Check(SUCCEEDED(dev->CreateRenderTarget(256, 256, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rtNoIso, nullptr)) &&
	      SUCCEEDED(dev->CreateDepthStencilSurface(512, 512, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &dirtyDs, nullptr)),
	      "create 256x256 secondary offscreen RT and matching 512x512 depth surface");
	auto *rtSurf = static_cast<D11Surface9 *>(rt);
	auto *rtNoIsoSurf = static_cast<D11Surface9 *>(rtNoIso);
	auto *dirtyDsSurf = static_cast<D11Surface9 *>(dirtyDs);
	rtNoIsoSurf->m_noOffscreenIso = true;
	dev->*CurSlot::value = 0;
	(dev->*ReplayBlk::value).current = 0u;

	dev->SetRenderTarget(0, rt);
	Check(dev->*Cur::value != main, "rt enters offscreen isolation cleanly");
	Check(SUCCEEDED(dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF223344u, 1.0f, 0u)), "Clear on rt succeeds");
	dev->SetRenderTarget(0, rtNoIso);
	Check(dev->*Cur::value == main && (dev->*OffDirty::value),
	      "switching from isolated rt to noOffscreenIso rtNoIso exits isolation cleanly");
	Check((dev->*ReplayBlk::value).current == 0u && !rtSurf->m_noOffscreenIso,
	      "switching to noOffscreenIso RT does not set OffscreenConflict or taint clean rt");
	dev->SetRenderTarget(0, mainRt);

	// Binding a main-dirty depth surface while isolated must also exit cleanly without blocking Replay.
	dirtyDsSurf->m_mainCmdWriteFrame = fid;
	dev->SetRenderTarget(0, rt);
	Check(dev->*Cur::value != main, "rt re-enters offscreen isolation cleanly");
	dev->SetDepthStencilSurface(dirtyDs);
	Check(dev->*Cur::value == main && (dev->*ReplayBlk::value).current == 0u,
	      "binding dirty depth surface exits isolation cleanly without setting OffscreenConflict");
	dev->SetDepthStencilSurface(nullptr);
	dev->SetRenderTarget(0, mainRt);

	// Even when a real draw-time hazard calls AbortOffscreenIsoToMain() before mainColor/Retained is dirty,
	// Replay must still be preserved; only mid-scene aborts (m_mainColorDirtyThisFrame==true) set OffscreenConflict.
	tex9->m_mainCmdWriteFrame = fid;
	dev->*Dirty::value = false;
	dev->SetRenderTarget(0, rt);
	dev->SetTexture(0, tex);
	(dev->*CheckDraw::value)(false, false);
	Check(dev->*Cur::value == main && (dev->*ReplayBlk::value).current == 0u,
	      "frame-start AbortOffscreenIsoToMain preserves Replay when mainColor is clean");
	rtSurf->m_noOffscreenIso = false;
	dev->SetRenderTarget(0, mainRt);

	dev->*Dirty::value = true;
	dev->SetRenderTarget(0, rt);
	dev->SetTexture(0, tex);
	(dev->*CheckDraw::value)(false, false);
	Check(dev->*Cur::value == main &&
	      ((dev->*ReplayBlk::value).current & ReplayBlockTrace::OffscreenConflict) != 0u,
	      "mid-scene AbortOffscreenIsoToMain sets OffscreenConflict when mainColor is dirty");
	tex9->m_mainCmdWriteFrame = 0u;
	dev->*CurSlot::value = -1;
	dev->SetRenderTarget(0, mainRt);

	dev->SetTexture(0, nullptr);
	(dev->*SyncHeld::value)();
	if (dev->*CurRT::value) {
		(dev->*CurRT::value)->ReleasePrivate();
		dev->*CurRT::value = nullptr;
	}
	dev->*MainColor::value = nullptr;
	(dev->*Off::value).ReleaseRetained();
	dev->*OffDirty::value = false;
	main->ReleaseRetained();
	dev->*Cur::value = nullptr;
	delete main;
	dirtyDs->Release();
	rtNoIso->Release();
	tex->Release();
	cpu->Release();
	rt->Release();
	mainRt->Release();
	(dev->*Presenter::value).*Dev11::value = nullptr;
	const ULONG finalRef = dev->Release();
	Check(finalRef == 0u, "ProxyD3D11Device9 releases cleanly to 0");

	std::printf("offscreen_frame_start_iso: %s (%d failures)\n", g_failures ? "FAILED" : "PASSED", g_failures);
	return g_failures != 0;
}
