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

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <dxgi.h>

#include <atomic>
#include <cstdio>

#include "core/config.h"
#include "gfx/d3d11_device9.h"
#include "gfx/swapchain_transition.h"

namespace {

struct TestSwapChain {
	HRESULT mode;
	HRESULT resize;
	unsigned entries = 0;
	unsigned resizes = 0;

	HRESULT SetFullscreenState(BOOL enter, IDXGIOutput *)
	{
		if (!enter) return E_UNEXPECTED;
		++entries;
		return mode;
	}

	HRESULT ResizeBuffers(UINT count, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
	{
		if (count != 3 || w != 1920 || h != 1080 || fmt != DXGI_FORMAT_B8G8R8A8_UNORM || flags != 0)
			return E_INVALIDARG;
		++resizes;
		return resize;
	}
};

struct CountingSwapChain final : IDXGISwapChain {
	unsigned resizes = 0;
	UINT lastW = 0, lastH = 0;

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
	ULONG   STDMETHODCALLTYPE AddRef() override { return 2; }
	ULONG   STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetParent(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Present(UINT, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetBuffer(UINT, REFIID, void **) override { return DXGI_ERROR_INVALID_CALL; }
	HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL, IDXGIOutput *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL *fs, IDXGIOutput **out) override { if (fs) *fs = FALSE; if (out) *out = nullptr; return S_OK; }
	HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT, UINT w, UINT h, DXGI_FORMAT, UINT) override
	{
		++resizes; lastW = w; lastH = h;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC *) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT *) override { return E_NOTIMPL; }
};

using Pres = mc::gfx::D3D11Presenter;
using Dev9 = mc::gfx::ProxyD3D11Device9;

struct PresTag {
	friend bool WirePresenter(PresTag, Pres &, ID3D11Device *, ID3D11DeviceContext *, HWND, IDXGISwapChain *, UINT, UINT);
	friend void DetachStubSwapChain(PresTag, Pres &);
};

template<auto Dev, auto Ctx, auto ExecMem, auto Hwnd, auto Tid, auto Swap, auto SwapW, auto SwapH,
         auto EvWake, auto EvSync, auto EvPaused, auto EvResume, auto Stop, auto QLock,
         auto SyncFn, auto SyncUser, auto SlotEvents, auto SlotFree, auto Thread>
struct PresAccess {
	static DWORD WINAPI SyncThread(void *user)
	{
		auto &p = *static_cast<Pres *>(user);
		for (;;) {
			if (WaitForSingleObject(p.*EvWake, INFINITE) != WAIT_OBJECT_0) return 1;
			if ((p.*Stop).load(std::memory_order_acquire)) return 0;
			AcquireSRWLockExclusive(&(p.*QLock));
			const auto fn = p.*SyncFn;
			void *ctx = p.*SyncUser;
			p.*SyncFn = nullptr;
			p.*SyncUser = nullptr;
			ReleaseSRWLockExclusive(&(p.*QLock));
			if (fn) fn(ctx, p.*Dev, p.*Ctx);
			SetEvent(p.*EvSync);
		}
	}
	friend bool WirePresenter(PresTag, Pres &p, ID3D11Device *dev, ID3D11DeviceContext *ctx, HWND hwnd,
	                          IDXGISwapChain *sc, UINT w, UINT h)
	{
		dev->AddRef(); ctx->AddRef();
		p.*Dev = dev; p.*Ctx = ctx;
		p.*Hwnd = hwnd; p.*Tid = GetCurrentThreadId();
		p.*Swap = sc; p.*SwapW = w; p.*SwapH = h;
		if (!(p.*ExecMem).Init(dev, ctx) || !(p.*SlotEvents).Init()) return false;
		for (auto &s : p.*SlotFree) s.store(true);
		p.*EvWake   = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		p.*EvSync   = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		p.*EvPaused = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		p.*EvResume = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (!(p.*EvWake) || !(p.*EvSync) || !(p.*EvPaused) || !(p.*EvResume)) return false;
		p.*Thread = CreateThread(nullptr, 0, SyncThread, &p, 0, nullptr);
		return (p.*Thread) != nullptr;
	}
	friend void DetachStubSwapChain(PresTag, Pres &p) { p.*Swap = nullptr; }
};

template struct PresAccess<
	&Pres::m_dev, &Pres::m_ctx, &Pres::m_exec, &Pres::m_hwnd, &Pres::m_hwndThreadId,
	&Pres::m_swapChain, &Pres::m_swapW, &Pres::m_swapH,
	&Pres::m_evWake, &Pres::m_evSyncDone, &Pres::m_evMainPaused, &Pres::m_evMainResume,
	&Pres::m_stop, &Pres::m_queueLock, &Pres::m_syncFn, &Pres::m_syncUser,
	&Pres::m_slotEvents, &Pres::m_slotFree, &Pres::m_thread>;

struct DevTag {
	friend Pres &GetPres(DevTag, Dev9 &);
	friend void SetFrameId(DevTag, Dev9 &, uint64_t);
};
template<auto PresMem, auto FrameIdMem>
struct DevAccess {
	friend Pres &GetPres(DevTag, Dev9 &d) { return d.*PresMem; }
	friend void SetFrameId(DevTag, Dev9 &d, uint64_t fid) { (d.*FrameIdMem).store(fid, std::memory_order_relaxed); }
};
template struct DevAccess<&Dev9::m_presenter, &Dev9::m_frameId>;

// Behavioral test covering the REAL m_hwnd path in ProxyD3D11Device9::ResetLocked:
// when the window client rect already matches the swapchain before frame 1 completes,
// ResetInternal must NOT force a redundant DXGI ResizeBuffers; after frame 1 it must resize.
int TestResetInternalMatchingClientRect()
{
	int fails = 0;
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &dev, &fl, &ctx)) || !dev || !ctx) {
		puts("[FAIL] WARP D3D11CreateDevice failed in swapchain_transition");
		return 1;
	}

	mc::g_cfg.borderless = false;
	mc::g_cfg.exclusiveFullscreen = false;
	HWND hwnd = CreateWindowExA(0, "STATIC", "mc_swap_reset_test", WS_POPUP, 0, 0, 320, 240,
	                            nullptr, nullptr, nullptr, nullptr);
	if (!hwnd) {
		puts("[FAIL] Hidden HWND creation failed in swapchain_transition");
		ctx->Release(); dev->Release();
		return 1;
	}
	RECT cr{};
	GetClientRect(hwnd, &cr);
	const UINT cw = static_cast<UINT>(cr.right - cr.left);
	const UINT ch = static_cast<UINT>(cr.bottom - cr.top);

	D3DPRESENT_PARAMETERS pp{};
	pp.BackBufferWidth = cw;
	pp.BackBufferHeight = ch;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.BackBufferCount = 1u;
	pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
	pp.hDeviceWindow = hwnd;
	pp.Windowed = TRUE;
	pp.EnableAutoDepthStencil = TRUE;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;

	CountingSwapChain chain{};
	auto *proxy = new Dev9(nullptr, hwnd, pp, 0u, D3DDEVTYPE_HAL, 0u);
	auto &pres = GetPres(DevTag{}, *proxy);
	if (!WirePresenter(PresTag{}, pres, dev, ctx, hwnd, &chain, cw, ch)) {
		puts("[FAIL] WirePresenter failed in swapchain_transition");
		++fails;
	} else {
		// Frame 1 (startup Reset before first presented frame) with matching client rect -> 0 ResizeBuffers!
		SetFrameId(DevTag{}, *proxy, 1u);
		const HRESULT hr1 = proxy->ResetInternal(&pp);
		if (FAILED(hr1) || chain.resizes != 0u) {
			fprintf(stderr, "[FAIL] Startup ResetInternal with matching HWND client rect (%ux%u) forced ResizeBuffers (hr=0x%08X resizes=%u)\n",
			        cw, ch, static_cast<unsigned>(hr1), chain.resizes);
			++fails;
		}
		// After frame 1 has been submitted (frameId == 2) -> ResetInternal MUST invoke ResizeBuffers once.
		SetFrameId(DevTag{}, *proxy, 2u);
		const HRESULT hr2 = proxy->ResetInternal(&pp);
		if (FAILED(hr2) || chain.resizes != 1u || chain.lastW != cw || chain.lastH != ch) {
			fprintf(stderr, "[FAIL] Post-frame-1 ResetInternal must invoke ResizeBuffers once (hr=0x%08X resizes=%u %ux%u)\n",
			        static_cast<unsigned>(hr2), chain.resizes, chain.lastW, chain.lastH);
			++fails;
		}
		// No device can create a back buffer this wide, so Reset fails while the GPU stays healthy. The game must be told to retry.
		D3DPRESENT_PARAMETERS bad = pp;
		bad.BackBufferWidth = 1u << 30;
		const HRESULT before = proxy->TestCooperativeLevel();
		const HRESULT hrBad = proxy->ResetInternal(&bad);
		const HRESULT failed = proxy->TestCooperativeLevel();
		const HRESULT hrRetry = proxy->ResetInternal(&pp);
		const HRESULT after = proxy->TestCooperativeLevel();
		if (before != D3D_OK || hrBad != D3DERR_DEVICELOST || pres.IsDeviceRemoved() ||
		    failed != D3DERR_DEVICENOTRESET || hrRetry != D3D_OK || after != D3D_OK) {
			fprintf(stderr, "[FAIL] Cooperative level around a failed Reset: before=0x%08X reset=0x%08X failed=0x%08X retry=0x%08X after=0x%08X\n",
			        static_cast<unsigned>(before), static_cast<unsigned>(hrBad), static_cast<unsigned>(failed),
			        static_cast<unsigned>(hrRetry), static_cast<unsigned>(after));
			++fails;
		}
	}
	DetachStubSwapChain(PresTag{}, pres);
	proxy->Release();
	DestroyWindow(hwnd);
	ctx->Release();
	dev->Release();
	return fails;
}

} // namespace

int main()
{
	int failures = 0;
	auto check = [&](HRESULT mode, HRESULT resize, unsigned calls, bool active, bool recreate) {
		TestSwapChain sc{ mode, resize };
		const auto result = mc::gfx::EnterExclusive(sc, nullptr, 3, 1920, 1080, 0);
		if (sc.entries != 1 || sc.resizes != calls || result.Active() != active || result.NeedsRecreate() != recreate) {
			fprintf(stderr, "[FAIL] #33 mode=%08lX resize=%08lX calls=%u active=%d recreate=%d\n",
			        mode, resize, sc.resizes, result.Active(), result.NeedsRecreate());
			++failures;
		}
	};
	check(S_OK, S_OK, 1, true, false);
	check(DXGI_STATUS_MODE_CHANGE_IN_PROGRESS, S_OK, 0, false, false);
	check(DXGI_ERROR_NOT_CURRENTLY_AVAILABLE, S_OK, 0, false, false);
	check(DXGI_ERROR_DEVICE_REMOVED, S_OK, 0, false, true);
	check(DXGI_ERROR_DEVICE_RESET, S_OK, 0, false, true);
	check(S_OK, DXGI_ERROR_INVALID_CALL, 1, false, true);
	check(S_OK, DXGI_ERROR_DEVICE_REMOVED, 1, false, true);
	check(S_OK, DXGI_ERROR_DEVICE_RESET, 1, false, true);
	// All 4 DXGI device-loss HRESULTs must be classified as DeviceLost on FseEntryResult & IsSwapChainDeviceLoss.
	for (HRESULT lossHr : { DXGI_ERROR_DEVICE_REMOVED, DXGI_ERROR_DEVICE_RESET,
	                        DXGI_ERROR_DEVICE_HUNG, DXGI_ERROR_DRIVER_INTERNAL_ERROR }) {
		if (!mc::gfx::IsSwapChainDeviceLoss(lossHr)) {
			fprintf(stderr, "[FAIL] IsSwapChainDeviceLoss missed 0x%08lX\n", lossHr);
			++failures;
		}
		TestSwapChain sc1{ lossHr, S_OK };
		const auto r1 = mc::gfx::EnterExclusive(sc1, nullptr, 3, 1920, 1080, 0);
		if (!r1.DeviceLost() || r1.LossHr() != lossHr || sc1.resizes != 0) {
			fprintf(stderr, "[FAIL] EnterExclusive mode loss 0x%08lX\n", lossHr);
			++failures;
		}
		TestSwapChain sc2{ S_OK, lossHr };
		const auto r2 = mc::gfx::EnterExclusive(sc2, nullptr, 3, 1920, 1080, 0);
		if (!r2.DeviceLost() || r2.LossHr() != lossHr || sc2.resizes != 1) {
			fprintf(stderr, "[FAIL] EnterExclusive resize loss 0x%08lX\n", lossHr);
			++failures;
		}
	}
	auto resetCase = [&](unsigned frame, bool display, bool fse, bool exclusive, bool windowChange,
	                     bool newMode, UINT width, UINT height, unsigned expected) {
		TestSwapChain sc{ S_OK, S_OK };
		const mc::gfx::ResetDisplayState prior{ display, fse, exclusive, windowChange };
		if (mc::gfx::NeedsSwapResize(prior.ForceResize(frame, newMode), width, height, 1920, 1080))
			sc.ResizeBuffers(3, 1920, 1080, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
		if (sc.resizes != expected) {
			fprintf(stderr, "[FAIL] #54 frame=%u expected=%u resizes=%u\n", frame, expected, sc.resizes);
			++failures;
		}
	};
	resetCase(1, false, false, false, false, false, 1920, 1080, 0);
	resetCase(1, false, false, false, false, false, 1280, 1080, 1);
	resetCase(1, false, false, false, false, false, 1920, 720, 1);
	resetCase(2, false, false, false, false, false, 1920, 1080, 1);
	resetCase(1, true,  false, false, false, false, 1920, 1080, 1);
	resetCase(1, false, true,  false, false, false, 1920, 1080, 1);
	resetCase(1, false, false, true,  false, false, 1920, 1080, 1);
	resetCase(1, false, false, false, true,  false, 1920, 1080, 1);
	resetCase(1, false, false, false, false, true,  1920, 1080, 1);

	failures += TestResetInternalMatchingClientRect();

	// ExitExclusive contract: never call ResizeBuffers on DEVICE_REMOVED/RESET or MODE_CHANGE_IN_PROGRESS,
	// refresh post-exit client dimensions, and avoid redundant second ResizeBuffers on device loss.
	struct ExitSwapChain {
		HRESULT  mode;
		HRESULT  resize1;
		HRESULT  resize2;
		unsigned exits = 0;
		unsigned resizes = 0;
		UINT     lastW = 0, lastH = 0, lastFlags = 0;

		HRESULT SetFullscreenState(BOOL enter, IDXGIOutput *)
		{
			if (enter) return E_UNEXPECTED;
			++exits;
			return mode;
		}

		HRESULT ResizeBuffers(UINT, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags)
		{
			if (fmt != DXGI_FORMAT_B8G8R8A8_UNORM) return E_INVALIDARG;
			++resizes;
			lastW = w; lastH = h; lastFlags = flags;
			return (resizes == 1) ? resize1 : resize2;
		}
	};

	{
		ExitSwapChain sc{ S_OK, S_OK, S_OK };
		UINT w = 1280, h = 720;
		const UINT curF = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
		const UINT desF = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
		const auto r = mc::gfx::ExitExclusive(sc, true, 4, w, h, curF, desF, [](UINT &rw, UINT &rh) { rw = 1920; rh = 1080; });
		if (!r.Succeeded() || r.DeviceLost() || r.NeedsRecreate() || sc.exits != 1 || sc.resizes != 1 ||
		    w != 1920 || h != 1080 || sc.lastW != 1920 || sc.lastH != 1080 || r.flags != desF) {
			puts("[FAIL] ExitExclusive S_OK + client rect refresh");
			++failures;
		}
	}
	{
		ExitSwapChain sc{ S_OK, DXGI_ERROR_INVALID_CALL, S_OK };
		UINT w = 1920, h = 1080;
		const UINT curF = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
		const auto r = mc::gfx::ExitExclusive(sc, true, 4, w, h, curF, 0u, [](UINT &, UINT &) {});
		if (!r.Succeeded() || sc.resizes != 2 || r.flags != curF) {
			puts("[FAIL] ExitExclusive flag fallback");
			++failures;
		}
	}
	for (HRESULT lossHr : { DXGI_ERROR_DEVICE_REMOVED, DXGI_ERROR_DEVICE_RESET }) {
		ExitSwapChain sc{ lossHr, S_OK, S_OK };
		UINT w = 1920, h = 1080;
		const auto r = mc::gfx::ExitExclusive(sc, true, 4, w, h, 2u, 0u, [](UINT &, UINT &) {});
		if (!r.DeviceLost() || r.LossHr() != lossHr || sc.resizes != 0 || r.NeedsRecreate()) {
			puts("[FAIL] ExitExclusive must stop immediately on SetFullscreenState device loss");
			++failures;
		}
	}
	{
		ExitSwapChain sc{ DXGI_STATUS_MODE_CHANGE_IN_PROGRESS, S_OK, S_OK };
		UINT w = 1920, h = 1080;
		const auto r = mc::gfx::ExitExclusive(sc, true, 4, w, h, 2u, 0u, [](UINT &, UINT &) {});
		if (!r.ModeInProgress() || r.DeviceLost() || r.NeedsRecreate() || sc.resizes != 0) {
			puts("[FAIL] ExitExclusive must defer on MODE_CHANGE_IN_PROGRESS");
			++failures;
		}
	}
	{
		ExitSwapChain sc{ S_OK, DXGI_ERROR_DEVICE_REMOVED, S_OK };
		UINT w = 1920, h = 1080;
		const auto r = mc::gfx::ExitExclusive(sc, true, 4, w, h, 2u, 0u, [](UINT &, UINT &) {});
		if (!r.DeviceLost() || r.LossHr() != DXGI_ERROR_DEVICE_REMOVED || sc.resizes != 1) {
			puts("[FAIL] ExitExclusive must not retry ResizeBuffers after DEVICE_REMOVED");
			++failures;
		}
	}
	{
		ExitSwapChain sc{ S_OK, DXGI_ERROR_INVALID_CALL, DXGI_ERROR_INVALID_CALL };
		UINT w = 1920, h = 1080;
		const auto r = mc::gfx::ExitExclusive(sc, true, 4, w, h, 2u, 0u, [](UINT &, UINT &) {});
		if (!r.NeedsRecreate() || r.DeviceLost() || r.Succeeded() || sc.resizes != 2) {
			puts("[FAIL] ExitExclusive double resize failure must request swapchain recreate");
			++failures;
		}
	}
	if (failures) return 1;
	puts("swapchain_transition: PASS");
	return 0;
}
