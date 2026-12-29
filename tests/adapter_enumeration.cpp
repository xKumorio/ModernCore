// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include <d3d11.h>
#include <dxgi1_6.h>
#include "core/job_system.h"
#pragma comment(lib, "user32.lib")

namespace mc {
JobSystem &JobSystem::Instance() { static JobSystem pool; return pool; }
void JobSystem::Shutdown() {}
void JobSystem::ParallelFor(uint32_t count, uint32_t, RangeFn fn, void *ctx) { fn(0, count, ctx); }
void LogWarn(const char *, ...) {}
}

namespace mc::gfx {
struct IDXGIAdapter1 {
	UINT releases = 0;
	void Release() { ++releases; }
	HRESULT GetDesc1(DXGI_ADAPTER_DESC1 *desc) { *desc = {}; return S_OK; }
};

struct Enumeration {
	HRESULT failure = E_FAIL;
	UINT calls = 0;
	IDXGIAdapter1 *first = nullptr;

	HRESULT Get(UINT idx, void **out)
	{
		++calls;
		*out = nullptr;
		if (idx == 0 && first) {
			*out = first;
			return S_OK;
		}
		// Bound a broken loop in the old code without depending on a timeout.
		return idx < 32 ? failure : DXGI_ERROR_NOT_FOUND;
	}
};

struct IDXGIFactory6 {
	Enumeration preferred;
	UINT releases = 0;
	void Release() { ++releases; }
	HRESULT EnumAdapterByGpuPreference(UINT idx, DXGI_GPU_PREFERENCE pref, REFIID, void **out)
	{
		if (pref != DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE) return DXGI_ERROR_NOT_FOUND;
		return preferred.Get(idx, out);
	}
};

struct IDXGIFactory1 {
	IDXGIFactory6 *modern = nullptr;
	Enumeration legacy;
	HRESULT QueryInterface(REFIID, void **out)
	{
		*out = modern;
		return modern ? S_OK : E_NOINTERFACE;
	}
	HRESULT EnumAdapters1(UINT idx, IDXGIAdapter1 **out)
	{
		void *p = nullptr;
		const HRESULT hr = legacy.Get(idx, &p);
		*out = static_cast<IDXGIAdapter1 *>(p);
		return hr;
	}
};

static UINT defaults, selected;
static bool driverFault;
HRESULT D3D11CreateDevice(IDXGIAdapter1 *ad, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *,
                         UINT, UINT, ID3D11Device **dev, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **ctx)
{
	if (ad) ++selected;
	else ++defaults;
	if (driverFault) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
	*dev = reinterpret_cast<ID3D11Device *>(&selected);
	*ctx = reinterpret_cast<ID3D11DeviceContext *>(&defaults);
	return S_OK;
}
}

// These stand-ins exercise the actual device selection loops without creating a hardware device.
#undef IID_PPV_ARGS
#define IID_PPV_ARGS(out) GUID{}, reinterpret_cast<void **>(out)
#include "gfx/d3d11_formats.cpp"
#undef IID_PPV_ARGS

int main()
{
	namespace g = mc::gfx;
	int failures = 0;
	auto run = [&](HRESULT hr, bool modern, bool preferred, bool legacy) {
		g::IDXGIAdapter1 adapter{};
		g::IDXGIFactory6 fac6{};
		g::IDXGIFactory1 fac{};
		fac.modern = modern ? &fac6 : nullptr;
		fac6.preferred = { hr, 0, preferred ? &adapter : nullptr };
		fac.legacy = { hr, 0, legacy ? &adapter : nullptr };
		g::defaults = g::selected = 0;
		ID3D11Device *dev = nullptr;
		ID3D11DeviceContext *ctx = nullptr;
		D3D_FEATURE_LEVEL fl{};
		const HRESULT result = g::CreateHighPerfD3D11Device(&fac, 0, &dev, &ctx, &fl);
		const bool found = preferred || legacy;
		if (result != S_OK || !dev || !ctx || fac6.preferred.calls != (modern ? 1u : 0u) ||
		    fac6.releases != (modern ? 1u : 0u) || fac.legacy.calls != (preferred ? 0u : (legacy ? 2u : 1u)) ||
		    g::defaults != (found ? 0u : 1u) || g::selected != (found ? 1u : 0u) || adapter.releases != g::selected) {
			std::printf("FAIL hr=%08lX preferred=%u legacy=%u hardware=%u default=%u\n",
			            static_cast<unsigned long>(hr), fac6.preferred.calls, fac.legacy.calls, g::selected, g::defaults);
			++failures;
		}
	};
	run(DXGI_ERROR_NOT_FOUND, true, false, false);
	run(E_FAIL, true, false, false);
	run(E_OUTOFMEMORY, false, false, false);
	run(S_OK, true, false, false);
	run(DXGI_ERROR_DEVICE_REMOVED, true, false, true);
	run(DXGI_ERROR_NOT_FOUND, true, true, false);
	run(DXGI_ERROR_NOT_FOUND, false, false, true);

	// The driver of a GeForce 315M called a null pointer here and took the game down (#316).
	auto fault = [&](bool modern, bool legacy) {
		g::IDXGIAdapter1 adapter{};
		g::IDXGIFactory6 fac6{};
		g::IDXGIFactory1 fac{};
		fac.modern = modern ? &fac6 : nullptr;
		fac6.preferred = { DXGI_ERROR_NOT_FOUND, 0, modern ? &adapter : nullptr };
		fac.legacy = { DXGI_ERROR_NOT_FOUND, 0, legacy ? &adapter : nullptr };
		g::defaults = g::selected = 0;
		ID3D11Device *dev = nullptr;
		ID3D11DeviceContext *ctx = nullptr;
		D3D_FEATURE_LEVEL fl{};
		HRESULT result = S_OK;
		bool escaped = false;
		g::driverFault = true;
		__try {
			result = g::CreateHighPerfD3D11Device(&fac, 0, &dev, &ctx, &fl);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			escaped = true;
		}
		g::driverFault = false;
		const bool found = modern || legacy;
		if (escaped || result != DXGI_ERROR_UNSUPPORTED || dev || ctx || g::selected + g::defaults != 1u ||
		    adapter.releases != (found ? 1u : 0u) || fac6.releases != (modern ? 1u : 0u)) {
			std::printf("FAIL driver fault modern=%d legacy=%d escaped=%d hr=%08lX calls=%u\n", modern, legacy, escaped,
			            static_cast<unsigned long>(result), g::selected + g::defaults);
			++failures;
		}
	};
	fault(true, false);
	fault(false, true);
	fault(false, false);
	std::printf("Adapter enumeration: %d failures\n", failures);
	return failures != 0;
}
