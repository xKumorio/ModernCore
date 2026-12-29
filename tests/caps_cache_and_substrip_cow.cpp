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

#include "gfx/d3d9_caps_cache.h"
#include "gfx/d3d11_device9.h"
#include <cstdio>

namespace {
int g_failures = 0;
void Check(bool ok, const char *msg)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", msg);
	if (!ok) ++g_failures;
}

HWND CreateHiddenWindow()
{
	WNDCLASSA wc{};
	wc.lpfnWndProc   = DefWindowProcA;
	wc.hInstance     = GetModuleHandleA(nullptr);
	wc.lpszClassName = "McCapsSubstripTestWnd";
	RegisterClassA(&wc);
	return CreateWindowA(wc.lpszClassName, "test", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
}
} // namespace

int main()
{
	using namespace mc::gfx;

	// 1. D3D9CapsCache: GetDeviceCaps and CheckDeviceFormat hit cache on repeat calls.
	{
		D3D9CapsCache cache;
		unsigned capsQueries = 0;
		auto queryCaps = [&](UINT a, D3DDEVTYPE t, D3DCAPS9 *out) -> HRESULT {
			++capsQueries;
			if (!out) return D3DERR_INVALIDCALL;
			memset(out, 0, sizeof(*out));
			out->AdapterOrdinal = a;
			out->DeviceType     = t;
			out->MaxTextureWidth = 8192u;
			return D3D_OK;
		};
		D3DCAPS9 c1{}, c2{}, cRef{};
		Check(SUCCEEDED(cache.GetDeviceCaps(0, D3DDEVTYPE_HAL, &c1, queryCaps)), "caps first HAL query succeeds");
		Check((c1.Caps2 & D3DCAPS2_FULLSCREENGAMMA) != 0u && c1.MaxTextureWidth == 8192u, "caps sets FULLSCREENGAMMA");
		Check(SUCCEEDED(cache.GetDeviceCaps(0, D3DDEVTYPE_HAL, &c2, queryCaps)), "caps second HAL query succeeds");
		Check(capsQueries == 1u && memcmp(&c1, &c2, sizeof(c1)) == 0, "caps second HAL query hits cache");
		Check(SUCCEEDED(cache.GetDeviceCaps(0, D3DDEVTYPE_REF, &cRef, queryCaps)) && capsQueries == 2u, "distinct devType misses cache");
		Check(cache.GetDeviceCaps(0, D3DDEVTYPE_HAL, nullptr, queryCaps) == D3DERR_INVALIDCALL && capsQueries == 3u, "null out delegates cleanly");

		unsigned fmtQueries = 0;
		auto queryFmt = [&](UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT cf) -> HRESULT {
			++fmtQueries;
			return cf == D3DFMT_A8R8G8B8 ? D3D_OK : D3DERR_NOTAVAILABLE;
		};
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8, queryFmt) == D3D_OK, "fmt first A8R8G8B8 ok");
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8, queryFmt) == D3D_OK && fmtQueries == 1u, "fmt second A8R8G8B8 hits cache");
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT1, queryFmt) == D3DERR_NOTAVAILABLE && fmtQueries == 2u, "fmt distinct DXT1 misses cache");
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT1, queryFmt) == D3DERR_NOTAVAILABLE && fmtQueries == 2u, "fmt second DXT1 hits cache");

		unsigned lostFmtQueries = 0;
		auto queryLostFmt = [&](UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT) -> HRESULT {
			return (++lostFmtQueries == 1u) ? D3DERR_DEVICELOST : D3D_OK;
		};
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT5, queryLostFmt) == D3DERR_DEVICELOST && lostFmtQueries == 1u, "fmt transient DEVICELOST propagates");
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_DXT5, queryLostFmt) == D3D_OK && lostFmtQueries == 2u, "fmt transient DEVICELOST not cached");

		unsigned msQueries = 0;
		auto queryMs = [&](UINT, D3DDEVTYPE, D3DFORMAT, BOOL, D3DMULTISAMPLE_TYPE, DWORD *lv) -> HRESULT {
			++msQueries;
			if (lv) *lv = 8u;
			return D3D_OK;
		};
		DWORD lv1 = 0u, lv2 = 0u;
		Check(cache.CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_4_SAMPLES, &lv1, queryMs) == D3D_OK && msQueries == 1u && lv1 == 8u, "msaa first query reports quality");
		Check(cache.CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_4_SAMPLES, &lv2, queryMs) == D3D_OK && msQueries == 1u && lv2 == 8u, "msaa second query hits cache");

		// A TDR can leave the driver with fewer formats / MSAA levels, so Reset drops adapter-level answers too.
		cache.Invalidate();
		Check(cache.CheckDeviceMultiSampleType(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, D3DMULTISAMPLE_4_SAMPLES, &lv2, queryMs) == D3D_OK && msQueries == 2u, "msaa refills after Invalidate");
		D3DCAPS9 cAfter{};
		Check(SUCCEEDED(cache.GetDeviceCaps(0, D3DDEVTYPE_HAL, &cAfter, queryCaps)) && capsQueries == 4u, "caps refill after Invalidate");
		Check(cache.CheckDeviceFormat(0, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, 0, D3DRTYPE_TEXTURE, D3DFMT_A8R8G8B8, queryFmt) == D3D_OK && fmtQueries == 3u, "fmt refill after Invalidate");
		// The device holds only IDirect3D9, so Reset reaches all live caches through the registry,
		// even after a temporary Direct3DCreate9 probe cache is created and destroyed.
		{
			D3D9CapsCache tempProbe;
			(void)tempProbe;
		}
		InvalidateActiveD3D9CapsCache();
		Check(SUCCEEDED(cache.GetDeviceCaps(0, D3DDEVTYPE_HAL, &cAfter, queryCaps)) && capsQueries == 5u, "active hook invalidates the live cache after temp probe teardown");
	}

	// 2. DeviceCapsCache: caches across calls and invalidates cleanly.
	{
		DeviceCapsCache dc;
		unsigned fills = 0;
		D3DCAPS9 a{}, b{}, c{};
		auto fill = [&](D3DCAPS9 &out) -> HRESULT {
			++fills;
			out.MaxActiveLights = 8u + fills;
			return D3D_OK;
		};
		Check(SUCCEEDED(dc.Get(&a, fill)) && fills == 1u && a.MaxActiveLights == 9u, "device caps fills once");
		Check(SUCCEEDED(dc.Get(&b, fill)) && fills == 1u && b.MaxActiveLights == 9u, "device caps hits cache");
		dc.Invalidate();
		Check(SUCCEEDED(dc.Get(&c, fill)) && fills == 2u && c.MaxActiveLights == 10u, "device caps refills after Invalidate");
		Check(dc.Get(nullptr, fill) == D3DERR_INVALIDCALL, "device caps rejects null");
	}

	// 3. Sub-strip texture upload (<50% of surface) must NOT share/pin the full multi-MB CpuBuf (#258 / #398209).
	HWND hwnd = CreateHiddenWindow();
	Check(hwnd != nullptr, "created test window");
	if (hwnd) {
		D3DPRESENT_PARAMETERS pp{};
		pp.BackBufferWidth  = 64;
		pp.BackBufferHeight = 64;
		pp.BackBufferFormat = D3DFMT_X8R8G8B8;
		pp.BackBufferCount  = 1;
		pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
		pp.hDeviceWindow    = hwnd;
		pp.Windowed         = TRUE;
		auto *dev = new ProxyD3D11Device9(nullptr, hwnd, pp, 0, D3DDEVTYPE_HAL, 0);
		if (dev->Initialize(pp)) {
			IDirect3DTexture9 *tex = nullptr;
			const HRESULT cr = dev->CreateTexture(512, 512, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr);
			Check(SUCCEEDED(cr) && tex != nullptr, "created 512x512 A8R8G8B8 managed texture");
			if (tex) {
				IDirect3DSurface9 *s0 = nullptr;
				tex->GetSurfaceLevel(0, &s0);
				auto *surf = static_cast<D11Surface9 *>(s0);

				// Initial full lock/unlock establishes uploadedOnce=true so subsequent uploads go to Cmd().
				D3DLOCKED_RECT lr{};
				Check(SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)), "initial full LockRect succeeds");
				memset(lr.pBits, 0x11, 512u * 512u * 4u);
				Check(SUCCEEDED(tex->UnlockRect(0)), "initial full UnlockRect succeeds");
				dev->DrainStaticTexUploads();

				// Lock a 512x64 (128 KB >= 64 KB, < 50% of 1 MB) partial-height strip twice in one frame:
				// CpuBuf must NOT be retained/shared, so the second LockRect reuses the exact same pointer (zero 1 MB COW memcpy).
				RECT strip{ 0, 0, 512, 64 };
				Check(SUCCEEDED(tex->LockRect(0, &lr, &strip, 0)), "strip #1 LockRect succeeds");
				const uint8_t *ptrBefore = surf->CpuBuf().data();
				memset(lr.pBits, 0x22, 512u * 64u * 4u);
				Check(SUCCEEDED(tex->UnlockRect(0)), "strip #1 UnlockRect succeeds");
				Check(!surf->CpuBuf().isShared(), "partial-height strip (<50%) does not pin full CpuBuf");

				Check(SUCCEEDED(tex->LockRect(0, &lr, &strip, 0)), "strip #2 LockRect succeeds");
				Check(surf->CpuBuf().data() == ptrBefore, "strip #2 reuses CpuBuf in-place with zero COW memcpy");
				Check(SUCCEEDED(tex->UnlockRect(0)), "strip #2 UnlockRect succeeds");

				// Full-surface upload (>=50%) still uses zero-copy COW sharing.
				Check(SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)), "full-surface LockRect succeeds");
				memset(lr.pBits, 0x33, 512u * 512u * 4u);
				Check(SUCCEEDED(tex->UnlockRect(0)), "full-surface UnlockRect succeeds");
				Check(surf->CpuBuf().isShared(), "full-surface upload still uses zero-copy sharing");

				if (s0) s0->Release();
				tex->Release();
			}

			// First-time partial-height strip upload (EnqueueStaticTexUpload path) also must not pin full CpuBuf.
			IDirect3DTexture9 *texFirst = nullptr;
			const HRESULT cr2 = dev->CreateTexture(512, 512, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texFirst, nullptr);
			Check(SUCCEEDED(cr2) && texFirst != nullptr, "created second 512x512 managed texture");
			if (texFirst) {
				IDirect3DSurface9 *sf0 = nullptr;
				texFirst->GetSurfaceLevel(0, &sf0);
				auto *surfFirst = static_cast<D11Surface9 *>(sf0);
				D3DLOCKED_RECT lr{};
				RECT strip{ 0, 0, 512, 64 };
				Check(SUCCEEDED(texFirst->LockRect(0, &lr, &strip, 0)), "first-upload partial strip LockRect succeeds");
				const uint8_t *ptrFirst = surfFirst->CpuBuf().data();
				memset(lr.pBits, 0x44, 512u * 64u * 4u);
				Check(SUCCEEDED(texFirst->UnlockRect(0)), "first-upload partial strip UnlockRect succeeds");
				Check(!surfFirst->CpuBuf().isShared(), "first-upload partial strip does not pin full CpuBuf");
				Check(SUCCEEDED(texFirst->LockRect(0, &lr, &strip, 0)), "second strip LockRect succeeds");
				Check(surfFirst->CpuBuf().data() == ptrFirst, "second strip reuses CpuBuf in-place");
				Check(SUCCEEDED(texFirst->UnlockRect(0)), "second strip UnlockRect succeeds");
				if (sf0) sf0->Release();
				texFirst->Release();
			}
		} else {
			Check(false, "ProxyD3D11Device9::Initialize succeeded");
		}
		dev->Release();
		DestroyWindow(hwnd);
	}

	std::printf("caps_cache_and_substrip_cow: %d failures\n", g_failures);
	return g_failures != 0;
}
