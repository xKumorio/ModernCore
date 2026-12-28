// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/dxgi_swapchain_create.h"
#include <cstdio>

namespace {

int g_failures = 0;

void Check(bool ok, const char *msg)
{
	if (!ok) {
		++g_failures;
		std::printf("FAIL: %s\n", msg);
	}
}

void TriggerDriverNullDeref()
{
	volatile ULONG_PTR zero = 0u;
	volatile unsigned long *bad = reinterpret_cast<volatile unsigned long *>(zero + 8u);
	(void)*bad;
}

class FakeSwapChain final : public IDXGISwapChain1 {
public:
	ULONG refs = 1u;

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **ppv) override { if (ppv) *ppv = nullptr; return E_NOINTERFACE; }
	ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG STDMETHODCALLTYPE Release() override { return --refs; }

	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetParent(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Present(UINT, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetBuffer(UINT, REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL, IDXGIOutput *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL *, IDXGIOutput **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE ResizeBuffers(UINT, UINT, UINT, DXGI_FORMAT, UINT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDesc1(DXGI_SWAP_CHAIN_DESC1 *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetFullscreenDesc(DXGI_SWAP_CHAIN_FULLSCREEN_DESC *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetHwnd(HWND *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetCoreWindow(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE Present1(UINT, UINT, const DXGI_PRESENT_PARAMETERS *) override { return S_OK; }
	BOOL STDMETHODCALLTYPE IsTemporaryMonoSupported() override { return FALSE; }
	HRESULT STDMETHODCALLTYPE GetRestrictToOutput(IDXGIOutput **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetBackgroundColor(const DXGI_RGBA *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetBackgroundColor(DXGI_RGBA *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetRotation(DXGI_MODE_ROTATION) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetRotation(DXGI_MODE_ROTATION *) override { return E_NOTIMPL; }
};

class FakeDevice final : public IUnknown {
public:
	ULONG refs = 1u;
	bool faultOnRelease = false;

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **ppv) override { if (ppv) *ppv = nullptr; return E_NOINTERFACE; }
	ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		if (faultOnRelease) TriggerDriverNullDeref();
		return --refs;
	}
};

enum class Mode {
	kFlipDiscardTearOk,
	kFlipSeqOk,
	kLegacyOk,
	kFaultOnFlipDiscard,
	kFaultOnNoTearRetry,
	kFaultOnLegacy,
};

class FakeFactory final : public IDXGIFactory2 {
public:
	Mode mode = Mode::kFlipDiscardTearOk;
	bool exposeFactory2 = true;
	bool faultOnRelease = false;
	ULONG refs = 1u;
	int hwndCalls = 0;
	int legacyCalls = 0;
	FakeSwapChain outSc{};

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
	{
		if (!ppv) return E_POINTER;
		if (exposeFactory2 && riid == __uuidof(IDXGIFactory2)) {
			AddRef();
			*ppv = static_cast<IDXGIFactory2 *>(this);
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		if (faultOnRelease) TriggerDriverNullDeref();
		return --refs;
	}

	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT *, void *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetParent(REFIID, void **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE EnumAdapters(UINT, IDXGIAdapter **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE MakeWindowAssociation(HWND, UINT) override { return S_OK; }
	HRESULT STDMETHODCALLTYPE GetWindowAssociation(HWND *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE CreateSoftwareAdapter(HMODULE, IDXGIAdapter **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE EnumAdapters1(UINT, IDXGIAdapter1 **) override { return E_NOTIMPL; }
	BOOL STDMETHODCALLTYPE IsCurrent() override { return TRUE; }
	BOOL STDMETHODCALLTYPE IsWindowedStereoEnabled() override { return FALSE; }
	HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindow(IUnknown *, IUnknown *, const DXGI_SWAP_CHAIN_DESC1 *, IDXGIOutput *, IDXGISwapChain1 **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetSharedResourceAdapterLuid(HANDLE, LUID *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE RegisterStereoStatusWindow(HWND, UINT, DWORD *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE RegisterStereoStatusEvent(HANDLE, DWORD *) override { return E_NOTIMPL; }
	void STDMETHODCALLTYPE UnregisterStereoStatus(DWORD) override {}
	HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusWindow(HWND, UINT, DWORD *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE RegisterOcclusionStatusEvent(HANDLE, DWORD *) override { return E_NOTIMPL; }
	void STDMETHODCALLTYPE UnregisterOcclusionStatus(DWORD) override {}
	HRESULT STDMETHODCALLTYPE CreateSwapChainForComposition(IUnknown *, const DXGI_SWAP_CHAIN_DESC1 *, IDXGIOutput *, IDXGISwapChain1 **) override { return E_NOTIMPL; }

	HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd(IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *desc,
	                                                 const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *,
	                                                 IDXGISwapChain1 **ppSc) override
	{
		++hwndCalls;
		if (mode == Mode::kFaultOnFlipDiscard)
			TriggerDriverNullDeref();
		if (mode == Mode::kFaultOnNoTearRetry) {
			if (desc->Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)
				return DXGI_ERROR_INVALID_CALL;
			TriggerDriverNullDeref();
		}
		if (mode == Mode::kFlipDiscardTearOk) {
			outSc.AddRef();
			*ppSc = &outSc;
			return S_OK;
		}
		if (mode == Mode::kFlipSeqOk && desc->SwapEffect == DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL) {
			outSc.AddRef();
			*ppSc = &outSc;
			return S_OK;
		}
		return DXGI_ERROR_UNSUPPORTED;
	}

	HRESULT STDMETHODCALLTYPE CreateSwapChain(IUnknown *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **ppSc) override
	{
		++legacyCalls;
		if (mode == Mode::kFaultOnLegacy)
			TriggerDriverNullDeref();
		if (mode == Mode::kLegacyOk) {
			outSc.AddRef();
			*ppSc = &outSc;
			return S_OK;
		}
		return DXGI_ERROR_UNSUPPORTED;
	}
};

} // namespace

int main()
{
	FakeDevice dev{};
	const HWND dummyHwnd = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(0x1234u));

	// 1. Primary path: FLIP_DISCARD + ALLOW_TEARING succeeds on first attempt.
	{
		FakeFactory fac{};
		fac.mode = Mode::kFlipDiscardTearOk;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 1280u, 768u, 3u, true);
		Check(res.swapChain == &fac.outSc && SUCCEEDED(res.hr), "primary FLIP_DISCARD+tearing succeeds");
		Check(!res.driverFaulted && !res.legacy && res.tearingAllowed, "primary flags preserved");
		Check((res.flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0u, "tearing flag set");
		Check(fac.hwndCalls == 1 && fac.legacyCalls == 0, "single CreateSwapChainForHwnd call");
		Check(fac.refs == 1u, "factory2 ref released");
		res.swapChain->Release();
	}

	// 2. Fallback cascade: FLIP_DISCARD fails -> FLIP_SEQUENTIAL succeeds.
	{
		FakeFactory fac{};
		fac.mode = Mode::kFlipSeqOk;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 1280u, 768u, 3u, true);
		Check(res.swapChain == &fac.outSc && SUCCEEDED(res.hr), "FLIP_SEQUENTIAL fallback succeeds");
		Check(!res.driverFaulted && !res.legacy && !res.tearingAllowed && res.flags == 0u, "tearing cleared on fallback");
		Check(fac.hwndCalls == 3 && fac.legacyCalls == 0, "tried flipDisc, noTear, flipSeq");
		res.swapChain->Release();
	}

	// 3. Legacy fallback when all flip modes return HRESULT failure.
	{
		FakeFactory fac{};
		fac.mode = Mode::kLegacyOk;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 1280u, 768u, 3u, true);
		Check(res.swapChain == &fac.outSc && SUCCEEDED(res.hr), "legacy CreateSwapChain succeeds");
		Check(!res.driverFaulted && res.legacy && !res.tearingAllowed, "legacy flag set");
		Check(fac.hwndCalls == 3 && fac.legacyCalls == 1, "fell through to legacy after HRESULT failures");
		res.swapChain->Release();
	}

	// 4. Driver AV inside CreateSwapChainForHwnd (aticfx32.dll+0x42050 pattern): caught, never retried.
	{
		FakeFactory fac{};
		fac.mode = Mode::kFaultOnFlipDiscard;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 1280u, 768u, 3u, true);
		Check(res.swapChain == nullptr && res.driverFaulted, "CreateSwapChainForHwnd AV contained");
		Check(res.hr == DXGI_ERROR_UNSUPPORTED && !res.tearingAllowed, "fault maps to DXGI_ERROR_UNSUPPORTED");
		Check(fac.hwndCalls == 1 && fac.legacyCalls == 0, "no retry or legacy call after driver AV");
		Check(fac.refs == 1u, "factory2 ref released cleanly after fault");
	}

	// 5. Driver AV on no-tearing retry: caught, stops immediately without flipSeq or legacy call.
	{
		FakeFactory fac{};
		fac.mode = Mode::kFaultOnNoTearRetry;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 1280u, 768u, 3u, true);
		Check(res.swapChain == nullptr && res.driverFaulted, "noTear retry AV contained");
		Check(fac.hwndCalls == 2 && fac.legacyCalls == 0, "stopped right after second call faulted");
	}

	// 6. Driver AV inside legacy CreateSwapChain when IDXGIFactory2 is unavailable.
	{
		FakeFactory fac{};
		fac.exposeFactory2 = false;
		fac.mode = Mode::kFaultOnLegacy;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 1280u, 768u, 3u, false);
		Check(res.swapChain == nullptr && res.driverFaulted && !res.legacy, "legacy CreateSwapChain AV contained");
		Check(res.hr == DXGI_ERROR_UNSUPPORTED, "legacy fault maps to DXGI_ERROR_UNSUPPORTED");
		Check(fac.hwndCalls == 0 && fac.legacyCalls == 1, "single legacy call");
	}

	// 7. Contained COM Release survives a torn driver object faulting during cleanup.
	{
		FakeDevice tornDev{};
		tornDev.faultOnRelease = true;
		Check(!mc::gfx::ReleaseComContained(&tornDev), "ReleaseComContained catches driver AV on Release");
		tornDev.faultOnRelease = false;
		Check(mc::gfx::ReleaseComContained(&tornDev) && tornDev.refs == 0u, "ReleaseComContained releases normal object");
	}

	// 8. WDDM 1.x boot-time BitBlt selection (#473): preferLegacy skips Flip-Model before ever tainting HWND.
	{
		FakeFactory fac{};
		fac.mode = Mode::kLegacyOk;
		const auto res = mc::gfx::CreateDxgiSwapChainForWindow(&fac, &dev, dummyHwnd, 800u, 600u, 3u, true, true);
		Check(res.swapChain == &fac.outSc && SUCCEEDED(res.hr), "preferLegacy CreateSwapChain succeeds");
		Check(!res.driverFaulted && res.legacy && !res.tearingAllowed && res.flags == 0u, "preferLegacy sets legacy and clears tearing");
		Check(fac.hwndCalls == 0 && fac.legacyCalls == 1, "preferLegacy bypasses CreateSwapChainForHwnd completely");
		res.swapChain->Release();
	}

	// 9. WDDM version policy & x86 D3DKMTQueryAdapterInfo ABI sanity (#473).
	{
		using namespace mc::gfx;
		Check(EffectiveDisplayWddmVersion(1300u, 0u) == 1300u, "single WDDM 1.3 adapter");
		Check(EffectiveDisplayWddmVersion(0u, 1300u) == 1300u, "fallback to display WDDM");
		Check(EffectiveDisplayWddmVersion(2000u, 1300u) == 1300u, "hybrid WDDM 2.0 render + WDDM 1.3 display selects 1.3");
		Check(EffectiveDisplayWddmVersion(3200u, 3100u) == 3100u, "hybrid modern selects minimum WDDM");
		Check(ShouldPreferLegacyBitBltSwapChain(1200u, false, true), "WDDM 1.2 prefers BitBlt");
		Check(ShouldPreferLegacyBitBltSwapChain(1300u, false, true), "WDDM 1.3 prefers BitBlt");
		Check(!ShouldPreferLegacyBitBltSwapChain(2000u, false, true), "WDDM 2.0 stays Flip-Model");
		Check(!ShouldPreferLegacyBitBltSwapChain(3200u, false, true), "WDDM 3.2 stays Flip-Model");
		Check(!ShouldPreferLegacyBitBltSwapChain(0u, false, true), "unknown WDDM stays Flip-Model");
		Check(!ShouldPreferLegacyBitBltSwapChain(1300u, true, true), "VirtualGpu stays Flip-Model");
		Check(!ShouldPreferLegacyBitBltSwapChain(1300u, false, false), "AllowTearing=0 stays Flip-Model");
		Check(QueryAdapterWddmVersion(LUID{ 0u, 0 }) == 0u, "zero LUID returns 0 cleanly");
		// Verify real x86 D3DKMT struct alignment against the host primary display adapter when available.
		if (HMODULE dxgiMod = LoadLibraryW(L"dxgi.dll")) {
			using CreateFac1Fn = HRESULT(WINAPI *)(REFIID, void **);
			const auto createFac1 = reinterpret_cast<CreateFac1Fn>(GetProcAddress(dxgiMod, "CreateDXGIFactory1"));
			IDXGIFactory1 *realFac = nullptr;
			if (createFac1 && SUCCEEDED(createFac1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&realFac))) && realFac) {
				IDXGIAdapter1 *realAdp = nullptr;
				if (SUCCEEDED(realFac->EnumAdapters1(0u, &realAdp)) && realAdp) {
					DXGI_ADAPTER_DESC1 ad{};
					if (SUCCEEDED(realAdp->GetDesc1(&ad)) && (ad.AdapterLuid.LowPart != 0u || ad.AdapterLuid.HighPart != 0)) {
						const uint32_t hostWddm = QueryAdapterWddmVersion(ad.AdapterLuid);
						Check(hostWddm == 0u || hostWddm >= 1000u, "host D3DKMT WDDM version must decode cleanly on x86");
						std::printf("  host adapter WDDM=%u\n", hostWddm);
					}
					realAdp->Release();
				}
				realFac->Release();
			}
			FreeLibrary(dxgiMod);
		}
	}

	if (g_failures == 0) {
		std::printf("PASS dxgi_swapchain_create\n");
		return 0;
	}
	std::printf("FAILED %d checks\n", g_failures);
	return 1;
}
