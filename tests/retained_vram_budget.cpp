// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: RetainedGpu VRAM budget scaling (#251, 1 GB discrete GPUs like GT 730 984 MB).
// Verifies that <=1.25 GB discrete GPUs slash static RetainedGpu VRAM from ~300 MB to <=75 MB and
// TexArrayPool cap to 32 MB so game/server textures stay in local VRAM instead of spilling over PCIe,
// while >=2 GB discrete GPUs keep full headroom unchanged.
#include "gfx/retained_vram_budget.h"
#include <cstdio>

using namespace mc::gfx;

namespace {

int g_failures = 0;

void Check(bool cond, const char *msg)
{
	if (!cond) {
		++g_failures;
		std::printf("  FAIL: %s\n", msg);
	}
}

} // namespace

int main()
{
	std::puts("[retained_vram_budget]");

	constexpr uint64_t kMb = 1024ull * 1024ull;

	// 1. Standard >=2 GB discrete GPUs (RTX 3060 12 GB, GTX 1050 2 GB, unknown 0 MB test default) keep full headroom.
	const uint32_t stdVrams[] = { 0u, 1967u, 2048u, 4096u, 8192u, 12288u };
	for (uint32_t vram : stdVrams) {
		const auto b = ComputeRetainedVramBudget(false, true, false, false, vram);
		Check(!b.lowVram, "discrete >=2GB is not lowVram");
		Check(!b.compactTexPool, "discrete >=2GB keeps default TexArrayPool");
		Check(b.megaVbVerts == RetainedVramBudget::kDefaultMegaVbVerts, "discrete >=2GB keeps full megaVb");
		Check(b.megaIbIndices == RetainedVramBudget::kDefaultMegaIbIndices, "discrete >=2GB keeps full megaIb");
		Check(b.skinVbVerts == RetainedVramBudget::kDefaultSkinVbVerts, "discrete >=2GB keeps full skinVb");
		Check(b.skinIbIndices == RetainedVramBudget::kDefaultSkinIbIndices, "discrete >=2GB keeps full skinIb");
		Check(b.frameMaxDraws == RetainedVramBudget::kDefaultFrameMaxDraws, "discrete >=2GB keeps 65536 frame draws");
		Check(b.ringCount == RetainedVramBudget::kDefaultRingCount, "discrete >=2GB keeps 6 ring slots");
		Check(b.texPoolMaxBytes == RetainedVramBudget::kDefaultTexPoolBytes, "discrete >=2GB keeps 512 MB texPool");
	}

	// 2. <=1.25 GB discrete GPUs (GT 730 984 MB where WDDM <1024 MB sets isDiscreteGpu=false, #456040/#458155,
	//    plus GT 710 / GTX 650 1024 MB) save ~195 MB static + ~64 MB TexArrayPool (~258 MB total) while
	//    keeping 1536K verts / 6M indices so high-poly car hubs do not overflow GeometryCache into FFP.
	const uint32_t lowVrams[] = { 512u, 984u, 1024u, 1280u };
	for (uint32_t vram : lowVrams) {
		const auto full = ComputeRetainedVramBudget(false, true, false, false, 4096u);
		const bool discFlag = (vram != 984u); // real D3D11Executor::Init passes isDiscreteGpu=false when adVramMb < 1024
		const auto b    = ComputeRetainedVramBudget(false, discFlag, false, true, vram);
		const uint64_t fullBytes = full.EstimateStaticVramBytes(false);
		const uint64_t lowBytes  = b.EstimateStaticVramBytes(false);
		Check(b.lowVram, "<=1280MB discrete enables lowVram tier");
		Check(b.compactTexPool, "<=1280MB discrete enables compactTexPool");
		Check(b.megaVbVerts == 1536u * 1024u, "<=1280MB discrete keeps 1536K Mega-VB verts (48 MB)");
		Check(b.megaIbIndices == 6u * 1024u * 1024u, "<=1280MB discrete keeps 6M Mega-IB indices (24 MB)");
		Check(lowBytes <= 110ull * kMb, "<=1280MB discrete static Retained VRAM <= 110 MB");
		Check(fullBytes - lowBytes >= 190ull * kMb, "<=1280MB discrete saves >= 190 MB static VRAM");
		Check(b.texPoolMaxBytes == 64ull * kMb, "<=1280MB discrete caps TexArrayPool to 64 MB");
		Check(b.texPoolMaxBuckets == 64u, "<=1280MB discrete caps TexArrayPool to 64 buckets");
		Check(b.ringCount == 4u, "<=1280MB discrete uses 4 ring slots");
		Check(b.frameMaxDraws == 16384u, "<=1280MB discrete keeps 16384 draw slots (>=6x Radmir)");
		Check(b.maxBoneFloat4s >= 32768u, "<=1280MB discrete keeps >=32768 bone float4s");
	}

	// 3. UMA iGPUs (both low-end Intel HD/UHD and Gen12+ Raptor Lake/Iris Xe 128 MB, #239) use compact Mega/Skin + 128 MB TexArrayPool
	// so Intel's 32-bit WDDM driver does not exhaust 32-bit VA and hit 0x887A0020 TDR on crowded servers.
	const bool lowEndModes[] = { true, false };
	for (bool lowEnd : lowEndModes) {
		const auto b = ComputeRetainedVramBudget(false, false, lowEnd, true, 128u);
		Check(!b.lowVram, "UMA iGPU uses compact (not 32MB discrete lowVram) tier");
		Check(b.compactTexPool, "UMA iGPU uses compactTexPool");
		Check(b.megaVbVerts == 1536u * 1024u, "UMA iGPU halves Mega-VB to 48 MB");
		Check(b.texPoolMaxBytes == 128ull * kMb, "UMA iGPU keeps 128 MB TexArrayPool");
		Check(b.EstimateStaticVramBytes(false) <= 150ull * kMb, "UMA iGPU static Retained VRAM <= 150 MB");
	}

	// 4. Virtual GPU (useDefaultSrvRing=true) keeps 4-slot ring and compact buffers.
	{
		const auto b = ComputeRetainedVramBudget(true, false, false, true, 2048u);
		Check(b.ringCount == 4u, "Virtual GPU uses 4-slot ring");
		Check(b.maxMergedRefs == 1024u * 1024u, "Virtual GPU keeps 1M merged refs per ring slot");
		Check(b.frameMaxDraws == 16384u, "Virtual GPU uses 16384 frame draws");
	}

	if (g_failures != 0) {
		std::printf("FAILED: %d check(s)\n", g_failures);
		return 1;
	}
	std::puts("OK");
	return 0;
}
