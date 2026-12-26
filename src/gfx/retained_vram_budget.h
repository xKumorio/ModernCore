// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

struct RetainedVramBudget {
	static constexpr uint32_t kDefaultMegaVbVerts      = 3u * 1024u * 1024u;  // 96 MB
	static constexpr uint32_t kDefaultMegaIbIndices    = 12u * 1024u * 1024u; // 48 MB
	static constexpr uint32_t kDefaultSkinVbVerts      = 650u * 1024u;        // 26 MB
	static constexpr uint32_t kDefaultSkinIbIndices    = 2u * 1024u * 1024u;  // 8 MB
	static constexpr uint32_t kDefaultBoneFloat4s      = 131072u;             // 12 MB (x6 ring)
	static constexpr uint32_t kDefaultFrameMaxDraws    = 65536u;              // 48 MB (x6 ring)
	static constexpr uint32_t kCompactFrameMaxDraws    = 16384u;
	static constexpr uint32_t kDefaultMaxMergedRefs    = 4u * 1024u * 1024u;  // 32 MB
	static constexpr uint32_t kDefaultIm3DVbVerts      = 131072u;             // 24 MB (x6 ring)
	static constexpr uint32_t kDefaultIm3DIbIndices    = 262144u;             // 6 MB (x6 ring)
	static constexpr uint32_t kDefaultRingCount        = 6u;
	static constexpr uint32_t kCompactRingCount        = 4u;
	static constexpr uint64_t kDefaultTexPoolBytes     = 512ull * 1024ull * 1024ull;
	static constexpr uint64_t kCompactTexPoolBytes     = 128ull * 1024ull * 1024ull;
	static constexpr uint64_t kLowVramTexPoolBytes     = 64ull * 1024ull * 1024ull;
	static constexpr uint32_t kDefaultTexPoolBuckets   = 256u;
	static constexpr uint32_t kCompactTexPoolBuckets   = 128u;
	static constexpr uint32_t kLowVramTexPoolBuckets   = 64u;

	uint32_t megaVbVerts       = kDefaultMegaVbVerts;
	uint32_t megaIbIndices     = kDefaultMegaIbIndices;
	uint32_t skinVbVerts       = kDefaultSkinVbVerts;
	uint32_t skinIbIndices     = kDefaultSkinIbIndices;
	uint32_t maxBoneFloat4s    = kDefaultBoneFloat4s;
	uint32_t frameMaxDraws     = kDefaultFrameMaxDraws;
	uint32_t maxMergedRefs     = kDefaultMaxMergedRefs;
	uint32_t im3dVbVerts       = kDefaultIm3DVbVerts;
	uint32_t im3dIbIndices     = kDefaultIm3DIbIndices;
	uint32_t ringCount         = kDefaultRingCount;
	uint64_t texPoolMaxBytes   = kDefaultTexPoolBytes;
	uint32_t texPoolMaxBuckets = kDefaultTexPoolBuckets;
	bool     compactTexPool    = false;
	bool     lowVram           = false;

	uint64_t EstimateStaticVramBytes(bool useDefaultSrvRing) const noexcept
	{
		const uint64_t mergedSlots = useDefaultSrvRing ? static_cast<uint64_t>(ringCount) : 1ull;
		return static_cast<uint64_t>(megaVbVerts) * 32ull +
		       static_cast<uint64_t>(megaIbIndices) * 4ull +
		       static_cast<uint64_t>(skinVbVerts) * 40ull +
		       static_cast<uint64_t>(skinIbIndices) * 4ull +
		       static_cast<uint64_t>(frameMaxDraws) * 128ull * static_cast<uint64_t>(ringCount) +
		       static_cast<uint64_t>(maxBoneFloat4s) * 16ull * static_cast<uint64_t>(ringCount) +
		       static_cast<uint64_t>(maxMergedRefs) * 8ull * mergedSlots +
		       (static_cast<uint64_t>(im3dVbVerts) * 32ull + static_cast<uint64_t>(im3dIbIndices) * 4ull) *
		           static_cast<uint64_t>(ringCount);
	}
};

// Sizes RetainedGpu VRAM pools so <=1.25 GB discrete GPUs (e.g. GT 730 984 MB, #251) keep ~230+ MB of
// dedicated VRAM free for game/server textures instead of spilling over PCIe into shared system RAM,
// while leaving >=2 GB discrete GPUs at full headroom.
inline RetainedVramBudget ComputeRetainedVramBudget(bool useDefaultSrvRing, bool isDiscreteGpu,
                                                    bool isLowEndIgpu, bool forceCompactTexPool,
                                                    uint32_t adapterVramMb) noexcept
{
	RetainedVramBudget b{};
	// WDDM reports 1 GB discrete cards (GT 730 = 984 MB, GTX 650/750 = 977..1007 MB) below 1024 MB,
	// where m_isDiscreteGpu (adVramMb >= 1024) is false (#251/#456040). Match all 513..1280 MB VRAM
	// cards regardless of isDiscreteGpu, plus <=512 MB discrete cards.
	const bool lowVramDiscrete = (adapterVramMb > 512u && adapterVramMb <= 1280u) ||
	                             (isDiscreteGpu && adapterVramMb > 0u && adapterVramMb <= 1280u);
	if (lowVramDiscrete) {
		// Keep 1536K verts / 6M indices (48+24 MB) so crowded high-poly car hubs (Radmir #251/#458155)
		// never overflow GeometryCache into FFP passthrough, while still saving ~195 MB static + ~64 MB
		// TexArrayPool (~258 MB total vs 427 MB default) so <=1.25 GB cards stay under WDDM local VRAM.
		b.megaVbVerts       = 1536u * 1024u;       // 48 MB
		b.megaIbIndices     = 6u * 1024u * 1024u;  // 24 MB
		b.skinVbVerts       = 192u * 1024u;        // 7.5 MB
		b.skinIbIndices     = 512u * 1024u;        // 2 MB
		b.maxBoneFloat4s    = 32768u;              // 2 MB (x4 ring)
		b.frameMaxDraws     = RetainedVramBudget::kCompactFrameMaxDraws; // 8 MB (x4 ring)
		b.maxMergedRefs     = useDefaultSrvRing ? (512u * 1024u) : (1024u * 1024u); // 8 MB (or 16 MB ring)
		b.im3dVbVerts       = 32768u;              // 4 MB (x4 ring)
		b.im3dIbIndices     = 65536u;              // 1 MB (x4 ring)
		b.ringCount         = RetainedVramBudget::kCompactRingCount;
		b.texPoolMaxBytes   = RetainedVramBudget::kLowVramTexPoolBytes;
		b.texPoolMaxBuckets = RetainedVramBudget::kLowVramTexPoolBuckets;
		b.compactTexPool    = true;
		b.lowVram           = true;
		return b;
	}

	const bool umaIgpu = !isDiscreteGpu && adapterVramMb > 0u && adapterVramMb <= 512u;
	if (useDefaultSrvRing || isLowEndIgpu || umaIgpu) {
		b.megaVbVerts       = 1536u * 1024u;       // 48 MB
		b.megaIbIndices     = 6u * 1024u * 1024u;  // 24 MB
		b.skinVbVerts       = 320u * 1024u;        // 12.5 MB
		b.skinIbIndices     = 1024u * 1024u;       // 4 MB
		b.maxBoneFloat4s    = 65536u;
		b.frameMaxDraws     = RetainedVramBudget::kCompactFrameMaxDraws;
		b.maxMergedRefs     = useDefaultSrvRing ? (1024u * 1024u) : (2u * 1024u * 1024u);
		b.im3dVbVerts       = useDefaultSrvRing ? 32768u : 65536u;
		b.im3dIbIndices     = useDefaultSrvRing ? 65536u : 131072u;
		b.ringCount         = useDefaultSrvRing ? RetainedVramBudget::kCompactRingCount
		                                        : RetainedVramBudget::kDefaultRingCount;
		b.texPoolMaxBytes   = RetainedVramBudget::kCompactTexPoolBytes;
		b.texPoolMaxBuckets = RetainedVramBudget::kCompactTexPoolBuckets;
		b.compactTexPool    = true;
		b.lowVram           = false;
		return b;
	}

	if (forceCompactTexPool) {
		b.texPoolMaxBytes   = RetainedVramBudget::kCompactTexPoolBytes;
		b.texPoolMaxBuckets = RetainedVramBudget::kCompactTexPoolBuckets;
		b.compactTexPool    = true;
	}
	return b;
}

} // namespace mc::gfx
