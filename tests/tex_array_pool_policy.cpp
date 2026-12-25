// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: TexArrayPool bucketing policy (IsBucketableDesc). The policy decides which
// textures may share a Texture2DArray, and a wrong "yes" here spikes 32-bit VA by >100 MB while a
// wrong "no" pins a texture to the direct-SRV fallback for the whole session.
#include "gfx/device_loss_policy.h"
#include "gfx/tex_array_pool.cpp"
#pragma comment(lib, "d3d11.lib")
namespace mc {
void DebugSessionRecordTexPoolEvent(uint8_t) {}
void LogInfo(const char *, ...) {}
}

#include <cstdio>

using namespace mc::gfx;

namespace {

int g_failures = 0;

D3D11_TEXTURE2D_DESC Make(UINT w, UINT h, UINT mips, DXGI_FORMAT fmt,
                          UINT arraySize = 1u, UINT samples = 1u,
                          UINT bind = D3D11_BIND_SHADER_RESOURCE,
                          D3D11_USAGE usage = D3D11_USAGE_DEFAULT)
{
	D3D11_TEXTURE2D_DESC d{};
	d.Width = w;
	d.Height = h;
	d.MipLevels = mips;
	d.ArraySize = arraySize;
	d.Format = fmt;
	d.SampleDesc.Count = samples;
	d.SampleDesc.Quality = 0u;
	d.Usage = usage;
	d.BindFlags = bind;
	return d;
}

void Expect(const D3D11_TEXTURE2D_DESC &d, bool want, const char *what)
{
	const bool got = IsBucketableDesc(d);
	if (got != want) {
		++g_failures;
		printf("  FAIL: %s (got %d, want %d)\n", what, got ? 1 : 0, want ? 1 : 0);
	}
}

} // namespace

static bool CheckNegativeRevisions()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return false;
	TexArrayPool pool;
	pool.Init(dev, ctx, true);
	auto td = Make(32, 32, 1, DXGI_FORMAT_B8G8R8A8_UNORM);
	ID3D11Texture2D *plain = nullptr, *rt = nullptr;
	bool ok = SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &plain));
	td.BindFlags |= D3D11_BIND_RENDER_TARGET;
	ok &= SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rt));
	const auto initial = pool.Epoch();
	for (uint32_t rev = 1; rev <= 16; ++rev)
		ok &= !pool.ResolveOrUpload(rt, 7, rev).Valid() && pool.Epoch() == initial;
	ok &= pool.ResolveOrUpload(plain, 7, 17).Valid() && pool.Epoch() == initial + 1;
	// #349: Compact mode must enforce kMaxGrowsPerFrame=1 starting on frame 1 (post-boot / post-TDR recovery).
	auto td2 = Make(64, 64, 1, DXGI_FORMAT_B8G8R8A8_UNORM);
	ID3D11Texture2D *plain2 = nullptr;
	ok &= SUCCEEDED(dev->CreateTexture2D(&td2, nullptr, &plain2));
	ok &= !pool.ResolveOrUpload(plain2, 8, 1).Valid();
	pool.BeginFrame();
	ok &= pool.ResolveOrUpload(plain2, 8, 1).Valid();
	// Aggressive critical-VA trim must reclaim non-empty buckets even when an empty bucket was also reclaimed.
	pool.Evict(7);
	pool.TrimUnused(/*aggressive=*/true);
	ok &= pool.BucketCount() == 0u && pool.EstimatedBytes() == 0ull;
	pool.Shutdown();
	if (plain2) plain2->Release();
	if (plain) plain->Release();
	if (rt) rt->Release();
	ctx->Release();
	dev->Release();
	return ok;
}

int main()
{
	if (!CheckNegativeRevisions()) { puts("FAIL fallback cache revision or promotion"); return 1; }
	puts("[tex_array_pool_policy]");

	// BC formats: any 4px-aligned size up to 1024x1024.
	Expect(Make(256u, 256u, 9u, DXGI_FORMAT_BC1_UNORM), true, "BC1 256x256 buckets");
	Expect(Make(768u, 768u, 10u, DXGI_FORMAT_BC3_UNORM), true, "BC3 768x768 custom server size buckets");
	Expect(Make(8u, 32u, 4u, DXGI_FORMAT_BC2_UNORM), true, "BC2 8x32 buckets");
	Expect(Make(1024u, 1024u, 11u, DXGI_FORMAT_BC1_UNORM), true, "BC1 1024x1024 buckets");
	Expect(Make(6u, 6u, 3u, DXGI_FORMAT_BC1_UNORM), false, "BC1 6x6 is not 4px aligned");
	Expect(Make(2048u, 2048u, 12u, DXGI_FORMAT_BC1_UNORM), false, "BC1 2048x2048 exceeds the 1024 cap");
	Expect(Make(2u, 2u, 2u, DXGI_FORMAT_BC1_UNORM), false, "BC1 below the 4x4 floor");

	// Uncompressed: every side a power of two, 16..512 only (32-bit VA budget). Non-square is fine.
	Expect(Make(256u, 256u, 9u, DXGI_FORMAT_B8G8R8A8_UNORM), true, "BGRA8 256x256 pow2 buckets");
	Expect(Make(512u, 512u, 10u, DXGI_FORMAT_R8G8B8A8_UNORM), true, "RGBA8 512x512 pow2 buckets");
	Expect(Make(512u, 256u, 10u, DXGI_FORMAT_B8G8R8A8_UNORM), true, "BGRA8 512x256 buckets (each side pow2)");
	Expect(Make(512u, 384u, 9u, DXGI_FORMAT_B8G8R8A8_UNORM), false, "BGRA8 512x384 is not pow2 on both sides");
	Expect(Make(300u, 300u, 9u, DXGI_FORMAT_B8G8R8A8_UNORM), false, "BGRA8 300x300 is not pow2");
	Expect(Make(8u, 8u, 4u, DXGI_FORMAT_B8G8R8A8_UNORM), false, "BGRA8 8x8 is below the 16px floor");
	Expect(Make(1024u, 1024u, 11u, DXGI_FORMAT_B8G8R8A8_UNORM), false, "BGRA8 1024x1024 exceeds the 512 cap");

	// Single-level textures that get mips: road sign lines are 128x16, smaller ones are icons and gradients.
	const auto mipGen = [](UINT w, UINT h, bool want) {
		if (IsMipGenSize(w, h) != want) { ++g_failures; printf("  FAIL: mips for %ux%u (want %d)\n", w, h, want ? 1 : 0); }
	};
	mipGen(128u, 16u, true); mipGen(256u, 256u, true); mipGen(512u, 512u, true);
	mipGen(128u, 8u, false); mipGen(1024u, 256u, false); mipGen(300u, 256u, false);

	// Anything the pool cannot copy safely.
	Expect(Make(256u, 256u, 9u, DXGI_FORMAT_BC1_UNORM, 1u, 1u, D3D11_BIND_RENDER_TARGET), false,
	       "render targets stay on the direct SRV fallback");
	Expect(Make(256u, 256u, 1u, DXGI_FORMAT_B8G8R8A8_UNORM, 1u, 1u, D3D11_BIND_SHADER_RESOURCE,
	            D3D11_USAGE_DYNAMIC), false, "dynamic textures stay on the direct SRV fallback");
	Expect(Make(256u, 256u, 9u, DXGI_FORMAT_BC1_UNORM, 2u), false, "arrays are not re-bucketed");
	Expect(Make(256u, 256u, 9u, DXGI_FORMAT_BC1_UNORM, 1u, 4u), false, "MSAA textures are not bucketed");
	Expect(Make(256u, 256u, 1u, DXGI_FORMAT_R16G16B16A16_FLOAT), false, "unsupported formats are rejected");
	Expect(Make(256u, 256u, 1u, DXGI_FORMAT_D24_UNORM_S8_UINT), false, "depth formats are rejected");
	Expect(Make(0u, 0u, 1u, DXGI_FORMAT_BC1_UNORM), false, "degenerate sizes are rejected");

	// #251: <= 1024 MB discrete GPUs (e.g. GT 730 984 MB) must cap Tex2DPool at 16 MB.
	if (ComputeTex2DPoolMaxBytes(984u, 2000u) != 16ull * 1024ull * 1024ull ||
	    ComputeTex2DPoolMaxBytes(1024u, 2000u) != 16ull * 1024ull * 1024ull ||
	    ComputeTex2DPoolMaxBytes(2048u, 2000u) != 128ull * 1024ull * 1024ull) {
		++g_failures;
		printf("  FAIL: ComputeTex2DPoolMaxBytes <=1024 MB policy\n");
	}
	// #256: EstimateBucketBytes accurately accounts for BC1/BC3/BGRA8 mip chains.
	if (TexArrayPool::EstimateBucketBytes(DXGI_FORMAT_BC1_UNORM, 512u, 512u, 1u, 128u) != 16ull * 1024ull * 1024ull ||
	    TexArrayPool::EstimateBucketBytes(DXGI_FORMAT_B8G8R8A8_UNORM, 512u, 512u, 1u, 16u) != 16ull * 1024ull * 1024ull) {
		++g_failures;
		printf("  FAIL: TexArrayPool::EstimateBucketBytes mismatch\n");
	}

	if (g_failures) {
		printf("[tex_array_pool_policy] %d failure(s)\n", g_failures);
		return 1;
	}
	puts("[tex_array_pool_policy] OK");
	return 0;
}
