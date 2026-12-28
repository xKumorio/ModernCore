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
#include "core/debug_cpu_profiler.h"
#include "core/config.h"
#include "core/sentinel.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"
#include "gfx/world2d_reproj.h"
#include "retained/car_envmap.h"
#include <algorithm>
#include <new>
#include <cstdio>
#include <cstring>
#include <thread>
#include "gfx/d3d11_device9.h"
using namespace mc::gfx;

// Inspect private CPU state using an explicit instantiation, without changing production headers.
template<class Tag, auto member> struct Access {
	Access() { Tag::value=member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag,member> Access<Tag,member>::inst{};
#include "core/debug_diag.h"
struct Pres { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct Gpu { inline static ID3D11Device *D3D11Presenter::*value{}; };
struct Exec { inline static D3D11Executor D3D11Presenter::*value{}; };
struct Vram { inline static uint32_t D3D11Executor::*value{}; };
struct Virtual { inline static bool D3D11Executor::*value{}; };
template struct Access<Pres, &ProxyD3D11Device9::m_presenter>;
template struct Access<Gpu, &D3D11Presenter::m_dev>;
template struct Access<Exec, &D3D11Presenter::m_exec>;
template struct Access<Vram, &D3D11Executor::m_adapterVramMb>;
template struct Access<Virtual, &D3D11Executor::m_isVirtualGpu>;

struct Reserve { inline static MapTextureReserve ProxyD3D11Device9::*value{}; };
struct Work { inline static PTP_WORK MapTextureReserve::*value{}; };
struct StartReserve { inline static bool (ProxyD3D11Device9::*value)(){}; };
template struct Access<Reserve, &ProxyD3D11Device9::m_mapReserve>;
template struct Access<Work, &MapTextureReserve::m_work>;
template struct Access<StartReserve, &ProxyD3D11Device9::StartMapTextureReserve>;

static bool TestArizonaBurstAndLargeShape(ID3D11Device *gpu)
{
	MapTextureReserve reserve;
	if (!reserve.Start(gpu, 1024u, MapTextureReserve::kMaxBins, 1024u)) return false;
	const auto take = [&](const D3D11_TEXTURE2D_DESC &desc) {
		ID3D11Texture2D *tex = nullptr;
		ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
		const auto res = reserve.Take(desc, tex, srv, mip0);
		if (mip0) mip0->Release();
		if (srv) srv->Release();
		if (tex) tex->Release();
		return res;
	};
	const auto fill = [&] {
		reserve.EndFrame(false);
		WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	};

	// 1. Verify >16 distinct shapes fit without NoSlot (Arizona mixed DXT1/DXT3/DXT5/BGRA8 bursts).
	for (UINT i = 0; i < 32u; ++i) {
		const D3D11_TEXTURE2D_DESC d{ 64u + 4u * i, 64u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
		                              D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		if (take(d) == mc::MapReserveResult::NoSlot || take(d) == mc::MapReserveResult::NoSlot) return false;
	}
	// 2. Verify a 128-texture 512x512 BC1 m1 burst (exceeding legacy kBatch=64, #258/#451064) is fully served on repeat.
	const D3D11_TEXTURE2D_DESC burstDesc{ 512u, 512u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
	                                      D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	for (UINT i = 0; i < 128u; ++i) {
		if (take(burstDesc) == mc::MapReserveResult::NoSlot) return false;
	}
	// 3. Verify 1024x1024 BC1 is supported when maxDim=1024, while non-pow2 BGRA8 UI banners (e.g. 377x85,
	//    #258/#458498) return Unsupported instead of occupying repeating map/car reserve bins.
	const D3D11_TEXTURE2D_DESC largeDesc{ 1024u, 1024u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
	                                      D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	if (take(largeDesc) == mc::MapReserveResult::Unsupported || take(largeDesc) == mc::MapReserveResult::Unsupported)
		return false;
	const D3D11_TEXTURE2D_DESC uiBanner{ 377u, 85u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
	                                     D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	if (take(uiBanner) != mc::MapReserveResult::Unsupported)
		return false;
	// 4. Verify small pow2 BGRA8 textures (e.g. 2x2_0x15_m1 bursts on Arizona, #258/#459727) are reserved,
	//    and >64 distinct shapes fit inside kMaxBins=96 without NoSlot (#258/#461245).
	const D3D11_TEXTURE2D_DESC tinyPow2{ 2u, 2u, 1u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0},
	                                     D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	if (take(tinyPow2) == mc::MapReserveResult::Unsupported || take(tinyPow2) == mc::MapReserveResult::Unsupported)
		return false;
	for (UINT i = 32u; i < 72u; ++i) {
		const D3D11_TEXTURE2D_DESC d{ 64u + 4u * i, 64u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
		                              D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		if (take(d) == mc::MapReserveResult::NoSlot || take(d) == mc::MapReserveResult::NoSlot) return false;
	}

	fill();

	unsigned burstHits = 0u;
	for (UINT i = 0; i < 128u; ++i)
		if (take(burstDesc) == mc::MapReserveResult::Ready) ++burstHits;
	const bool largeHit = take(largeDesc) == mc::MapReserveResult::Ready && take(largeDesc) == mc::MapReserveResult::Ready;
	const bool tinyHit = take(tinyPow2) == mc::MapReserveResult::Ready && take(tinyPow2) == mc::MapReserveResult::Ready;
	const D3D11_TEXTURE2D_DESC d71{ 64u + 4u * 71u, 64u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
	                                D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	const bool shape72Hit = take(d71) == mc::MapReserveResult::Ready;
	reserve.Stop();
	auto flushWarp = [&] {
		ID3D11DeviceContext *ic = nullptr;
		gpu->GetImmediateContext(&ic);
		if (ic) { ic->ClearState(); ic->Flush(); ic->Release(); }
	};
	flushWarp();
	// 5. Verify a 384-texture 512x512 BC3 m1 crowd burst (>256 legacy kBatch, #258/#462017) is fully served on repeat,
	//    and an escalating cold-bin 72 -> 213 512x512 BC1 m1 CR burst (#258/#463344) pre-warms 3x headroom on frame 1.
	bool crowdOk = false, crEscalateOk = false;
	{
		MapTextureReserve crowdReserve;
		if (crowdReserve.Start(gpu, 4096u, MapTextureReserve::kMaxBins, 1024u)) {
			const D3D11_TEXTURE2D_DESC crowdDesc{ 512u, 512u, 1u, 1u, DXGI_FORMAT_BC3_UNORM, {1, 0},
			                                      D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			const D3D11_TEXTURE2D_DESC crDesc{ 512u, 512u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
			                                   D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			const auto cTake = [&](const D3D11_TEXTURE2D_DESC &d) {
				ID3D11Texture2D *tex = nullptr;
				ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
				const auto r = crowdReserve.Take(d, tex, srv, mip0);
				if (mip0) mip0->Release();
				if (srv) srv->Release();
				if (tex) tex->Release();
				return r;
			};
			for (UINT i = 0; i < 384u; ++i) cTake(crowdDesc);
			for (UINT i = 0; i < 72u; ++i) cTake(crDesc);
			crowdReserve.EndFrame(false);
			WaitForThreadpoolWorkCallbacks(crowdReserve.*Work::value, FALSE);
			unsigned cHits = 0u, crHits = 0u;
			for (UINT i = 0; i < 384u; ++i)
				if (cTake(crowdDesc) == mc::MapReserveResult::Ready) ++cHits;
			for (UINT i = 0; i < 213u; ++i)
				if (cTake(crDesc) == mc::MapReserveResult::Ready) ++crHits;
			crowdOk = (cHits == 384u);
			crEscalateOk = (crHits == 213u);
			std::printf("Arizona 512x512 BC3 crowd=%u/384 BC1 CR-escalate(72->213)=%u/213\n", cHits, crHits);
		}
	}
	flushWarp();
	// 6. Verify Seed() pre-warms cold compressed bursts on the first EndFrame() with zero prior misses (#258/#489974),
	//    and compact <= 2-page shapes scale past legacy kBatch=512 up to kBatch=1024 (#258/#498529 CR 890-tex burst).
	bool seedOk = false, cr1024Ok = false;
	{
		MapTextureReserve seeded;
		if (seeded.Start(gpu, 2048u, MapTextureReserve::kMaxBins, 1024u)) {
			const D3D11_TEXTURE2D_DESC d512{ 512u, 512u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
			                                 D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			const D3D11_TEXTURE2D_DESC d128{ 128u, 128u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
			                                 D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			seeded.Seed(d512, 64u);
			seeded.Seed(d128, 896u);
			seeded.EndFrame(false);
			WaitForThreadpoolWorkCallbacks(seeded.*Work::value, FALSE);
			unsigned sHits = 0u, c1024Hits = 0u;
			for (UINT i = 0; i < 64u; ++i) {
				ID3D11Texture2D *tex = nullptr;
				ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
				if (seeded.Take(d512, tex, srv, mip0) == mc::MapReserveResult::Ready) ++sHits;
				if (mip0) mip0->Release();
				if (srv) srv->Release();
				if (tex) tex->Release();
			}
			for (UINT i = 0; i < 896u; ++i) {
				ID3D11Texture2D *tex = nullptr;
				ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
				if (seeded.Take(d128, tex, srv, mip0) == mc::MapReserveResult::Ready) ++c1024Hits;
				if (mip0) mip0->Release();
				if (srv) srv->Release();
				if (tex) tex->Release();
			}
			seedOk = (sHits == 64u);
			cr1024Ok = (c1024Hits == 896u);
		}
	}
	// 7. Verify boot-seeded bins are pinned against cold-bin eviction under budget saturation,
	//    small 32x32/128x128 bursts do not waste 64 KiB/tex budget, multi-victim reclamation frees
	//    multiple small cold bins for a larger unpinned burst, and VA resume re-seeds pinned bins (#258/#524243).
	bool pinnedOk = false, smallAccountingOk = false, multiVictimOk = false, vaReseedOk = false;
	{
		MapTextureReserve pinned;
		// 256 pages = 16 MiB = 4096 4KiB units.
		if (pinned.Start(gpu, 256u, MapTextureReserve::kMaxBins, 1024u)) {
			const auto pTake = [&](const D3D11_TEXTURE2D_DESC &d) {
				ID3D11Texture2D *tex = nullptr;
				ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
				const auto r = pinned.Take(d, tex, srv, mip0);
				if (mip0) mip0->Release();
				if (srv) srv->Release();
				if (tex) tex->Release();
				return r;
			};
			const auto pFill = [&] {
				pinned.EndFrame(false);
				WaitForThreadpoolWorkCallbacks(pinned.*Work::value, FALSE);
			};
			// Seed 64x 512x512 BC1 m1 (64 * 32 units = 2048 units = 8 MiB, half of budget), leaving 2048 units free.
			const D3D11_TEXTURE2D_DESC d512{ 512u, 512u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
			                                 D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			pinned.Seed(d512, 64u);
			pFill();
			// Small 32x32 BC1 m6 burst (247x -> 741x at 3x scale = 741 units = 2.9 MiB instead of 46 MiB!).
			const D3D11_TEXTURE2D_DESC d32{ 32u, 32u, 6u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
			                                D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			for (UINT i = 0; i < 64u; ++i) pTake(d32);
			pFill();
			unsigned s32Hits = 0u;
			for (UINT i = 0; i < 64u; ++i)
				if (pTake(d32) == mc::MapReserveResult::Ready) ++s32Hits;
			smallAccountingOk = (s32Hits == 64u);
			// Now saturate the remaining dynamic budget with several 512x512 BC3 shapes so cold eviction runs,
			// while d512 stays untouched (oldest lastUse = 1!).
			for (UINT m = 1u; m <= 6u; ++m) {
				const D3D11_TEXTURE2D_DESC heavy{ 512u, 512u, m, 1u, DXGI_FORMAT_BC3_UNORM, {1, 0},
				                                  D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
				for (UINT j = 0; j < 12u; ++j) pTake(heavy);
				pFill();
			}
			// Verify all 64 seeded 512x512 BC1 m1 textures are STILL ready (never evicted!).
			unsigned pHits = 0u;
			for (UINT i = 0; i < 64u; ++i)
				if (pTake(d512) == mc::MapReserveResult::Ready) ++pHits;
			pinnedOk = (pHits == 64u);
			// Verify VA pause + resume clears pinned bins cleanly and resumes demand-driven warming without re-blasting boot seeds.
			pinned.EndFrame(true);
			WaitForThreadpoolWorkCallbacks(pinned.*Work::value, FALSE);
			pinned.EndFrame(false, true);
			WaitForThreadpoolWorkCallbacks(pinned.*Work::value, FALSE);
			const bool noImmediateReblast = (pTake(d512) != mc::MapReserveResult::Ready);
			for (UINT i = 0; i < 4u; ++i) pTake(d512);
			pinned.EndFrame(false, true);
			WaitForThreadpoolWorkCallbacks(pinned.*Work::value, FALSE);
			unsigned resumeHits = 0u;
			for (UINT i = 0; i < 4u; ++i)
				if (pTake(d512) == mc::MapReserveResult::Ready) ++resumeHits;
			vaReseedOk = noImmediateReblast && (resumeHits == 4u);
			pinned.Stop();
		}
	}
	flushWarp();
	{
		// Multi-victim cold reclamation: fill a 64-page (1024-unit) reserve with 8 small unpinned bins (~128 units each),
		// then demand 16x 512x512 BC1 m1 (512 units -> requires evicting >=4 cold bins in one pass).
		MapTextureReserve mv;
		if (mv.Start(gpu, 64u, MapTextureReserve::kMaxBins, 512u)) {
			const auto mTake = [&](const D3D11_TEXTURE2D_DESC &d) {
				ID3D11Texture2D *tex = nullptr;
				ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
				const auto r = mv.Take(d, tex, srv, mip0);
				if (mip0) mip0->Release();
				if (srv) srv->Release();
				if (tex) tex->Release();
				return r;
			};
			const auto mFill = [&] {
				mv.EndFrame(false);
				WaitForThreadpoolWorkCallbacks(mv.*Work::value, FALSE);
			};
			for (UINT i = 0; i < 8u; ++i) {
				const D3D11_TEXTURE2D_DESC d{ 256u, 256u, 1u + (i % 4u), 1u,
				                              (i < 4u) ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_BC1_UNORM, {1, 0},
				                              D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
				for (UINT j = 0; j < 8u; ++j) mTake(d);
				mFill();
			}
			const D3D11_TEXTURE2D_DESC big{ 512u, 512u, 1u, 1u, DXGI_FORMAT_BC1_UNORM, {1, 0},
			                                D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
			for (UINT j = 0; j < 16u; ++j) mTake(big);
			mFill();
			unsigned bigHits = 0u;
			for (UINT j = 0; j < 16u; ++j)
				if (mTake(big) == mc::MapReserveResult::Ready) ++bigHits;
			multiVictimOk = (bigHits == 16u);
			mv.Stop();
		}
	}
	std::printf("Arizona expanded reserve: burst=%u/128 large1024=%d tiny2x2=%d shape72=%d crowd384=%d crEscalate=%d seed64=%d cr896=%d pinned=%d smallAcc=%d multiVictim=%d vaReseed=%d\n",
	            burstHits, largeHit, tinyHit, shape72Hit, crowdOk, crEscalateOk, seedOk, cr1024Ok, pinnedOk, smallAccountingOk, multiVictimOk, vaReseedOk);
	return burstHits == 128u && largeHit && tinyHit && shape72Hit && crowdOk && crEscalateOk && seedOk && cr1024Ok &&
	       pinnedOk && smallAccountingOk && multiVictimOk && vaReseedOk;
}

static bool TestReserveReassignment(ID3D11Device *gpu, bool exhaustPages)
{
	MapTextureReserve reserve;
	if (!reserve.Start(gpu)) return false;
	const auto descriptor = [&](UINT index) {
		return D3D11_TEXTURE2D_DESC{exhaustPages ? 512u : 128u + 4u * index, exhaustPages ? 512u : 64u,
		                           exhaustPages ? index + 1u : 1u, 1, DXGI_FORMAT_BC1_UNORM, {1, 0},
		                           D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
	};
	const auto take = [&](const D3D11_TEXTURE2D_DESC &desc) {
		ID3D11Texture2D *tex = nullptr;
		ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;
		const bool hit = reserve.Take(desc, tex, srv, mip0) == mc::MapReserveResult::Ready;
		if (mip0) mip0->Release();
		if (srv) srv->Release();
		if (tex) tex->Release();
		return hit;
	};
	const auto fill = [&] {
		reserve.EndFrame(false);
		WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	};
	const UINT oldCount = exhaustPages ? 6u : 16u;
	const UINT copies = exhaustPages ? 16u : 2u;
	for (UINT i = 0; i < oldCount; ++i)
		for (UINT j = 0; j < copies; ++j)
			if (take(descriptor(i))) return false;
	fill();

	const auto nextArea = descriptor(oldCount);
	if (take(nextArea) || take(nextArea) || !take(descriptor(1))) return false;
	fill();
	const bool first = take(nextArea);
	const unsigned hits = unsigned(first) + unsigned(take(nextArea));
	std::printf("Reserve after %s saturation: new-area hits=%u/2\n",
	            exhaustPages ? "budget" : "descriptor", hits);
	return hits == 2 && take(descriptor(1));
}

static int TestHybridHardware()
{
	HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 320, 240,
	                              nullptr, nullptr, nullptr, nullptr);
	if (!window) return 2;
	mc::g_cfg.borderless = false;
	mc::g_cfg.exclusiveFullscreen = false;
	D3DPRESENT_PARAMETERS pp{};
	pp.hDeviceWindow = window;
	pp.Windowed = TRUE;
	pp.BackBufferWidth = 320;
	pp.BackBufferHeight = 240;
	pp.BackBufferFormat = D3DFMT_X8R8G8B8;
	pp.EnableAutoDepthStencil = TRUE;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	auto *dev = new ProxyD3D11Device9(nullptr, window, pp, 0, D3DDEVTYPE_HAL, 0);
	const bool initialized = dev->Initialize(pp);
	auto &presenter = dev->*Pres::value;
	auto &reserve = dev->*Reserve::value;
	auto *gpu = presenter.Device();
	D3D11_FEATURE_DATA_THREADING threading{};
	const bool concurrent = gpu && SUCCEEDED(gpu->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof(threading))) &&
	                        threading.DriverConcurrentCreates;
	std::printf("Arizona hardware: initialized=%d nativeCrossAdapter=%d concurrent=%d vramMiB=%u\n",
	            initialized, presenter.IsHybridGpu(), concurrent, presenter.AdapterVramMb());
	int result = 2;
	if (initialized && !presenter.IsVirtualGpu() && concurrent && presenter.AdapterVramMb() >= 1792u) {
		result = 1;
		(presenter.*Exec::value).SetHybridGpu(true);
		const_cast<mc::EnvInfo &>(mc::SentinelEnv()).hasArizona = true;
		const bool started = (dev->*StartReserve::value)();
		std::printf("Arizona hardware, cross-adapter policy: reserve=%d\n", started);
		if (started) {
			IDirect3DTexture9 *textures[32]{};
			const auto burst = [&](unsigned start) {
				for (unsigned i = start; i < start + 16; ++i) {
					if (FAILED(dev->CreateTexture(128, 128, 8, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &textures[i], nullptr)))
						return false;
				}
				return true;
			};
			const bool first = burst(0);
			reserve.EndFrame(false);
			WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
			const auto before = mc::Diag().simTexCrCnt;
			const bool second = burst(16);
			const auto sync = mc::Diag().simTexCrCnt - before;
			std::printf("Arizona hybrid DXT1 repeated burst: prepared=%u synchronous=%u\n", reserve.Hits(), sync);
			result = !(first && second && reserve.Hits() == 16 && sync == 0 && SUCCEEDED(gpu->GetDeviceRemovedReason()));
			for (auto *texture : textures) if (texture) texture->Release();
		}
	}
	dev->Release();
	DestroyWindow(window);
	return result;
}

int main(int argc, char **argv)
{
	if (argc == 2 && std::strcmp(argv[1], "--hardware") == 0)
		return TestHybridHardware();
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                              D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 1;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto &presenter = dev->*Pres::value;
	presenter.*Gpu::value = warp;
	auto &exec = presenter.*Exec::value;
	exec.*Vram::value = 3072u;
	exec.SetHybridGpu(true);
	IDirect3DTexture9 *a[24]{}, *b[24]{};
	const auto burst = [&](auto &list) {
		for (unsigned i = 0; i < 24; ++i) {
			const UINT levels = (i & 1u) ? 10 : 1;
			if (FAILED(dev->CreateTexture(512, 512, levels, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &list[i], nullptr)) ||
			    !list[i] || list[i]->GetLevelCount() != levels) return false;
			auto *item = static_cast<D11Texture9 *>(list[i]);
			if (!item->FullSrv() || !item->D3DTex() || item->HasSrvMip0() != (levels > 1)) return false;
			D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
			item->FullSrv()->GetDesc(&sd);
			if (sd.Format != DXGI_FORMAT_BC1_UNORM || sd.Texture2D.MipLevels != levels) return false;
			for (unsigned j = 0; j < i; ++j)
				if (item->D3DTex() == static_cast<D11Texture9 *>(list[j])->D3DTex()) return false;
		}
		return true;
	};
	auto &reserve = dev->*Reserve::value;
	const auto startReserve = [&] { return (dev->*StartReserve::value)(); };
	bool ok = !startReserve();
	// #439: Verify Evolve RP car-tint material predicate, module classifier, and live IsCarMaterialRetainedSupported.
	{
		using mc::retained::IsCarMaterialRetainedSupported;
		using mc::retained::IsEvolveClientCarModule;
		using mc::retained::IsEvolveTintedMaterialPad;
		ok &= IsEvolveClientCarModule("__EvolveClient.asi");
		ok &= IsEvolveClientCarModule("__evolveclient.ASI");
		ok &= !IsEvolveClientCarModule("skygfx.asi");
		ok &= !IsEvolveClientCarModule("ImVehFt.asi");
		ok &= !IsEvolveClientCarModule("vorbisfile.dll");
		ok &= !IsEvolveClientCarModule(nullptr);
		ok &= !IsEvolveTintedMaterialPad(0);
		ok &= !IsEvolveTintedMaterialPad(static_cast<int16_t>(0x5400)); // Evolve marker without tint bit 0x80
		ok &= IsEvolveTintedMaterialPad(static_cast<int16_t>(0x0080));  // VEHICLETINT bit 0x80
		ok &= IsEvolveTintedMaterialPad(static_cast<int16_t>(0x5483));  // VEHICLETINT + mode flags
		auto &env = const_cast<mc::EnvInfo &>(mc::SentinelEnv());
		mc::rw::RpMaterial mat{};
		mat.pad = static_cast<int16_t>(0x5483);
		env.hasEvolve = false;
		ok &= IsCarMaterialRetainedSupported(&mat, 0u);  // non-Evolve ignores pad bits
		env.hasEvolve = true;
		ok &= !IsCarMaterialRetainedSupported(&mat, 0u); // Evolve tinted window routes to native shader
		mat.pad = static_cast<int16_t>(0x5400);
		ok &= IsCarMaterialRetainedSupported(&mat, 0u);  // Evolve untinted car body stays in Retained GPU
		// #439: hasEvolve alone unlocks MapTextureReserve on 3GB+ GPUs without hasArizona.
		ok &= MapTextureReserve::Supported(warp, env.hasArizona || env.hasEvolve, false, 3072u);
		// #469: UMA iGPUs (e.g. Intel Iris Xe 128 MB dedicated + 3.5 GB shared) unlock MapTextureReserve,
		// while low-RAM iGPUs (<2 GB shared) and low-VRAM discrete GPUs (1.5 GB) stay safely off.
		ok &= MapTextureReserve::Supported(warp, true, false, 128u, 3553u);
		ok &= MapTextureReserve::Supported(warp, true, false, 512u, 2048u);
		ok &= !MapTextureReserve::Supported(warp, true, false, 128u, 1024u);
		ok &= !MapTextureReserve::Supported(warp, true, false, 1536u, 4096u);
		env.hasEvolve = false;
	}
	const_cast<mc::EnvInfo &>(mc::SentinelEnv()).hasArizona = true;
	exec.*Virtual::value = true;
	ok &= !startReserve();
	exec.*Virtual::value = false;
	exec.*Vram::value = 1536u;
	ok &= !startReserve();
	exec.*Vram::value = 3072u;
	// #173: OBS d3d9_shtex_init calls CreateTexture(..., &nullHandle); non-Ex D3D9 must reject it.
	{
		HANDLE nullShared = nullptr;
		IDirect3DTexture9 *sharedOut = nullptr;
		ok &= (dev->CreateTexture(64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &sharedOut, &nullShared) == D3DERR_INVALIDCALL) &&
		      (sharedOut == nullptr);
	}
	if (!startReserve()) {
		std::puts("FAIL: hybrid Arizona device with concurrent creates did not start its DXT1 reserve");
		presenter.*Gpu::value = nullptr;
		dev->Release();
		warp->Release();
		return 1;
	}
	ok &= burst(a);
	// #258: Verify DXT5 and A8R8G8B8 streaming textures are also prepared by MapTextureReserve.
	IDirect3DTexture9 *dxt5A[8]{}, *dxt5B[8]{}, *bgraA[4]{}, *bgraB[4]{};
	for (unsigned i = 0; i < 8; ++i)
		ok &= SUCCEEDED(dev->CreateTexture(512, 512, 1, 0, D3DFMT_DXT5, D3DPOOL_MANAGED, &dxt5A[i], nullptr));
	for (unsigned i = 0; i < 4; ++i)
		ok &= SUCCEEDED(dev->CreateTexture(512, 256, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &bgraA[i], nullptr));
	reserve.EndFrame(false);
	WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	const auto before = mc::Diag().simTexCrCnt;
	ok &= burst(b);
	for (unsigned i = 0; i < 8; ++i)
		ok &= SUCCEEDED(dev->CreateTexture(512, 512, 1, 0, D3DFMT_DXT5, D3DPOOL_MANAGED, &dxt5B[i], nullptr));
	for (unsigned i = 0; i < 4; ++i)
		ok &= SUCCEEDED(dev->CreateTexture(512, 256, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &bgraB[i], nullptr));
	const auto sync = mc::Diag().simTexCrCnt - before;
	std::printf("Arizona DXT1+DXT5+BGRA8 repeated burst, game thread creations = %u / 36 (hits=%u)\n", sync, reserve.Hits());
	ok &= reserve.Hits() == 36;
	for (auto *t : dxt5A) if (t) t->Release();
	for (auto *t : dxt5B) if (t) t->Release();
	for (auto *t : bgraA) if (t) t->Release();
	for (auto *t : bgraB) if (t) t->Release();
	for (auto *left : a)
		for (auto *right : b)
			ok &= left && right && static_cast<D11Texture9 *>(left)->D3DTex() != static_cast<D11Texture9 *>(right)->D3DTex();
	reserve.EndFrame(false);
	reserve.EndFrame(true);
	WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	IDirect3DTexture9 *extra = nullptr;
	ok &= SUCCEEDED(dev->CreateTexture(512, 512, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &extra, nullptr));
	ok &= mc::Diag().simTexCrCnt == before + 1;
	if (extra) extra->Release();
	// #469/#521704: Verify VA hysteresis policy and clean resume after a temporary critical-VA drain.
	ok &= !MapTextureReserve::ShouldResumeForVa(260u, 260u);
	ok &= !MapTextureReserve::ShouldResumeForVa(323u, 260u);
	ok &=  MapTextureReserve::ShouldResumeForVa(324u, 260u);
	reserve.EndFrame(false, true);
	IDirect3DTexture9 *resumedSeed[4]{}, *resumedHit[4]{};
	for (unsigned i = 0; i < 4; ++i)
		ok &= SUCCEEDED(dev->CreateTexture(256, 256, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &resumedSeed[i], nullptr));
	reserve.EndFrame(false, true);
	WaitForThreadpoolWorkCallbacks(reserve.*Work::value, FALSE);
	const auto hitsBeforeResume = reserve.Hits();
	for (unsigned i = 0; i < 4; ++i)
		ok &= SUCCEEDED(dev->CreateTexture(256, 256, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &resumedHit[i], nullptr));
	ok &= (reserve.Hits() - hitsBeforeResume) == 4u;
	for (auto *t : resumedSeed) if (t) t->Release();
	for (auto *t : resumedHit) if (t) t->Release();
	for (auto *t : a) if (t) t->Release();
	for (auto *t : b) if (t) t->Release();
	presenter.*Gpu::value = nullptr;
	dev->Release();
	// Release the WARP device so its 32-bit software backing heap from the 1024-texture Arizona boot seed is freed
	// before running the follow-up reassignment and expanded burst suites (real GPUs keep BC1 in VRAM, not CPU VA).
	warp->Release();
	warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                              D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 1;
	ok &= TestReserveReassignment(warp, false);
	ok &= TestReserveReassignment(warp, true);
	ok &= TestArizonaBurstAndLargeShape(warp);
	warp->Release();
	return ok && before == 36 && sync == 0 ? 0 : 1;
}
