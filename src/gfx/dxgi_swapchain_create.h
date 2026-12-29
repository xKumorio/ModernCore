// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <dxgi1_5.h>
#include <stdint.h>
#include <windows.h>

namespace mc::gfx {

// Queries the adapter's WDDM driver model (e.g. 1200=1.2, 1300=1.3, 2000=2.0, 3200=3.2) via
// gdi32!D3DKMTQueryAdapterInfo(KMTQAITYPE_DRIVERVERSION=13). Returns 0 if unavailable.
inline uint32_t QueryAdapterWddmVersion(LUID adapterLuid) noexcept
{
	if (adapterLuid.LowPart == 0u && adapterLuid.HighPart == 0)
		return 0u;
	HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
	if (!gdi) return 0u;

	struct OpenAdapterFromLuid {
		LUID     adapterLuid;
		uint32_t hAdapter;
	};
	struct QueryAdapterInfo {
		uint32_t hAdapter;
		uint32_t type;
		void    *privateDriverData;
		uint32_t privateDriverDataSize;
	};
	struct CloseAdapter {
		uint32_t hAdapter;
	};

	using OpenFn  = LONG(WINAPI *)(OpenAdapterFromLuid *);
	using QueryFn = LONG(WINAPI *)(const QueryAdapterInfo *);
	using CloseFn = LONG(WINAPI *)(const CloseAdapter *);

	const auto openFn  = reinterpret_cast<OpenFn>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"));
	const auto queryFn = reinterpret_cast<QueryFn>(GetProcAddress(gdi, "D3DKMTQueryAdapterInfo"));
	const auto closeFn = reinterpret_cast<CloseFn>(GetProcAddress(gdi, "D3DKMTCloseAdapter"));
	if (!openFn || !queryFn || !closeFn) return 0u;

	OpenAdapterFromLuid oa{ adapterLuid, 0u };
	if (openFn(&oa) != 0 || oa.hAdapter == 0u) return 0u;

	uint32_t drvVer = 0u;
	constexpr uint32_t kKmtQaiDriverVersion = 13u;
	const QueryAdapterInfo q{ oa.hAdapter, kKmtQaiDriverVersion, &drvVer, static_cast<uint32_t>(sizeof(drvVer)) };
	const LONG st = queryFn(&q);
	const CloseAdapter ca{ oa.hAdapter };
	closeFn(&ca);
	return (st == 0) ? drvVer : 0u;
}

inline uint32_t EffectiveDisplayWddmVersion(uint32_t renderWddm, uint32_t displayWddm) noexcept
{
	if (renderWddm == 0u) return displayWddm;
	if (displayWddm == 0u) return renderWddm;
	return (renderWddm < displayWddm) ? renderWddm : displayWddm;
}

// DXGI Flip-Model tearing (DXGI_PRESENT_ALLOW_TEARING) requires WDDM 2.0+ hardware Independent Flip.
// On WDDM 1.x drivers (e.g. AMD Terascale 2 HD 5xxx/6xxx/76xxM, Intel Ivy Bridge HD 4000, Fermi),
// Windows 10 reports ALLOW_TEARING=1 yet DWM silently throttles Flip-Model to 60 Hz VSync (#473).
// Because DWM forbids switching a Flip-tainted HWND back to BitBlt mid-session (it freezes display
// output on the last Flip frame), we must select BitBlt (DXGI_SWAP_EFFECT_DISCARD) at Init time.
inline bool ShouldPreferLegacyBitBltSwapChain(uint32_t wddmVersion, bool isVirtualGpu, bool allowTearing) noexcept
{
	return !isVirtualGpu && allowTearing && (wddmVersion >= 1000u && wddmVersion < 2000u);
}

struct SwapChainCreateResult {
	IDXGISwapChain *swapChain      = nullptr;
	UINT            flags          = 0u;
	bool            legacy         = false;
	bool            tearingAllowed = false;
	bool            driverFaulted  = false;
	HRESULT         hr             = E_FAIL;
	HRESULT         hrFlipDisc     = E_NOTIMPL;
	HRESULT         hrNoTear       = E_NOTIMPL;
	HRESULT         hrFlipSeq      = E_NOTIMPL;
	HRESULT         hrLegacy       = E_NOTIMPL;
};

// Old Catalyst/Terascale UMDs (aticfx32.dll+0x42050, HD 7640G/7xxxM on Win10) can dereference null
// inside CreateSwapChainForHwnd instead of returning an error HRESULT. Contain the AV so we can
// abort cleanly to native D3D9 without re-entering a driver that may still hold runtime locks.
inline HRESULT CreateSwapChainForHwndContained(IDXGIFactory2 *fac2, IUnknown *dev, HWND hwnd,
                                               const DXGI_SWAP_CHAIN_DESC1 *desc,
                                               IDXGISwapChain1 **outSc, bool &faulted) noexcept
{
	if (!outSc) return E_POINTER;
	*outSc = nullptr;
	__try {
		return fac2->CreateSwapChainForHwnd(dev, hwnd, desc, nullptr, nullptr, outSc);
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		faulted = true;
	}
	*outSc = nullptr;
	return DXGI_ERROR_UNSUPPORTED;
}

inline HRESULT CreateSwapChainLegacyContained(IDXGIFactory1 *fac, IUnknown *dev,
                                              DXGI_SWAP_CHAIN_DESC *desc,
                                              IDXGISwapChain **outSc, bool &faulted) noexcept
{
	if (!outSc) return E_POINTER;
	*outSc = nullptr;
	__try {
		return fac->CreateSwapChain(dev, desc, outSc);
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		faulted = true;
	}
	*outSc = nullptr;
	return DXGI_ERROR_UNSUPPORTED;
}

inline bool ReleaseComContained(IUnknown *obj) noexcept
{
	if (!obj) return true;
	__try {
		obj->Release();
		return true;
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		return false;
	}
}

inline SwapChainCreateResult CreateDxgiSwapChainForWindow(IDXGIFactory1 *fac, IUnknown *dev, HWND hwnd,
                                                          UINT w, UINT h, UINT flipBufferCount,
                                                          bool allowTearing, bool preferLegacy = false) noexcept
{
	SwapChainCreateResult res{};
	if (!fac || !dev) {
		res.hr = E_INVALIDARG;
		return res;
	}
	res.tearingAllowed = allowTearing && !preferLegacy;

	IDXGIFactory2 *fac2 = nullptr;
	if (!preferLegacy && SUCCEEDED(fac->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(&fac2))) && fac2) {
		DXGI_SWAP_CHAIN_DESC1 scd{};
		scd.Width       = w;
		scd.Height      = h;
		scd.Format      = DXGI_FORMAT_B8G8R8A8_UNORM;
		scd.SampleDesc  = { 1u, 0u };
		scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		scd.BufferCount = flipBufferCount;
		scd.Scaling     = DXGI_SCALING_STRETCH;
		scd.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		scd.AlphaMode   = DXGI_ALPHA_MODE_IGNORE;
		// Zero-modeset FSE on native res; ALLOW_MODE_SWITCH is added only for non-native FSE.
		scd.Flags       = allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

		IDXGISwapChain1 *sc1 = nullptr;
		res.hr = res.hrFlipDisc = CreateSwapChainForHwndContained(fac2, dev, hwnd, &scd, &sc1, res.driverFaulted);
		if (!res.driverFaulted && FAILED(res.hr) && (scd.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) {
			scd.Flags = 0u;
			res.tearingAllowed = false;
			res.hr = res.hrNoTear = CreateSwapChainForHwndContained(fac2, dev, hwnd, &scd, &sc1, res.driverFaulted);
		}
		if (!res.driverFaulted && FAILED(res.hr)) {
			scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
			scd.Flags = 0u;
			res.tearingAllowed = false;
			res.hr = res.hrFlipSeq = CreateSwapChainForHwndContained(fac2, dev, hwnd, &scd, &sc1, res.driverFaulted);
		}
		if (!res.driverFaulted && SUCCEEDED(res.hr) && sc1) {
			res.swapChain = sc1;
			res.flags = scd.Flags;
		}
		if (res.driverFaulted) {
			res.tearingAllowed = false;
			ReleaseComContained(fac2);
			return res;
		}
		fac2->Release();
	}

	if (!res.swapChain) {
		DXGI_SWAP_CHAIN_DESC sd0{};
		sd0.BufferCount       = 2u;
		sd0.BufferDesc.Width  = w;
		sd0.BufferDesc.Height = h;
		sd0.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
		sd0.BufferUsage       = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		sd0.OutputWindow      = hwnd;
		sd0.SampleDesc        = { 1u, 0u };
		sd0.Windowed          = TRUE;
		sd0.SwapEffect        = DXGI_SWAP_EFFECT_DISCARD;
		res.tearingAllowed = false;
		res.hr = res.hrLegacy = CreateSwapChainLegacyContained(fac, dev, &sd0, &res.swapChain, res.driverFaulted);
		if (!res.driverFaulted && SUCCEEDED(res.hr) && res.swapChain)
			res.legacy = true;
	}
	return res;
}

} // namespace mc::gfx
