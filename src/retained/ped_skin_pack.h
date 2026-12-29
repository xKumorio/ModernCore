// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <math.h>
#include <stdint.h>

namespace mc::retained {

inline uint32_t PackSkinUnorm8x4(float w0, float w1, float w2, float w3) noexcept
{
	auto q = [](float w) -> uint32_t {
		if (!(w > 0.0f)) return 0u;
		if (w >= 1.0f) return 255u;
		return static_cast<uint32_t>(w * 255.0f + 0.5f) & 0xFFu;
	};
	return q(w0) | (q(w1) << 8u) | (q(w2) << 16u) | (q(w3) << 24u);
}

// Mirrors GTA:SA RpSkinD3D9AtomicAllInOneNode (0x007C7E5A..0x007C7FB0):
// - maxWeights==1 && numUsedBones==1 uses usedBoneList[0] directly without reading matrixIndices.
// - slots >= maxWeights (when 1 <= maxWeights < 4) are ignored so uninitialized tail weights never pull vertices.
// - non-finite or out-of-range weights are zeroed before normalization.
inline void PackSkinVertexWeights(const float rawW[4], uint32_t rawIdx, uint32_t maxW,
                                  uint32_t nSkinBones, uint32_t numUsedBones, const uint8_t *usedBoneList,
                                  uint32_t &outPackedWeights, uint32_t &outPackedBones) noexcept
{
	if (maxW <= 1u && numUsedBones == 1u && usedBoneList) {
		const uint32_t b0 = (usedBoneList[0] < nSkinBones) ? static_cast<uint32_t>(usedBoneList[0]) : 0u;
		outPackedWeights = 255u;
		outPackedBones   = b0;
		return;
	}

	float w[4] = { rawW[0], rawW[1], rawW[2], rawW[3] };
	uint32_t bi[4] = {
		(rawIdx >>  0u) & 0xFFu,
		(rawIdx >>  8u) & 0xFFu,
		(rawIdx >> 16u) & 0xFFu,
		(rawIdx >> 24u) & 0xFFu,
	};
	if (maxW == 1u || (isfinite(w[0]) && w[0] >= 1.0f && !(w[1] > 0.0f))) {
		w[0] = 1.0f; w[1] = w[2] = w[3] = 0.0f;
		bi[1] = bi[2] = bi[3] = 0u;
	} else if (maxW >= 2u && maxW < 4u) {
		for (uint32_t k = maxW; k < 4u; ++k) {
			w[k]  = 0.0f;
			bi[k] = 0u;
		}
	}

	float sum = 0.0f;
	for (int k = 0; k < 4; ++k) {
		if (!isfinite(w[k]) || !(w[k] > 0.0f) || bi[k] >= nSkinBones) {
			w[k]  = 0.0f;
			bi[k] = 0u;
		} else {
			sum += w[k];
		}
	}
	if (sum > 1e-6f) {
		const float inv = 1.0f / sum;
		w[0] *= inv; w[1] *= inv; w[2] *= inv; w[3] *= inv;
	} else {
		w[0] = 1.0f; w[1] = w[2] = w[3] = 0.0f;
		bi[0] = (bi[0] < nSkinBones) ? bi[0] : 0u;
		bi[1] = bi[2] = bi[3] = 0u;
	}
	outPackedWeights = PackSkinUnorm8x4(w[0], w[1], w[2], w[3]);
	outPackedBones   = bi[0] | (bi[1] << 8u) | (bi[2] << 16u) | (bi[3] << 24u);
}

// One entry of RpSkinD3D9AtomicAllInOneNode privateData[0..6] (render, lighting, VS begin/light/mat/
// mesh/end) is the game's own callback as long as it is null or inside the 1.0 US image. Kept separate
// because the log line that names the culprit has to agree with the check that tripped it.
inline bool IsStockSkinCallback(uintptr_t p) noexcept
{
	return p == 0u || (p >= 0x00401000u && p < 0x00857000u);
}

// Verifies RpSkinD3D9AtomicAllInOneNode privateData[0..6] (render, lighting, VS begin/light/mat/mesh/end)
// belong to stock GTA:SA 1.0 US so custom skin shader pipelines fall back cleanly to native rendering.
inline constexpr int       kSkinBeginCallback = 2;            // of the seven in the node's private data, set at 0x007CB25E
inline constexpr uintptr_t kStockSkinBegin    = 0x007CB190u;

// Arizona puts its own function in front of the stock begin callback of every character: it hands RenderWare's fog to Direct3D and
// jumps on to the stock one (call fog; mov eax, 0x7CB190; jmp eax). Returns that fog function, or 0 for any other code.
inline uintptr_t SkinBeginWrapperCall(uintptr_t wrapper, const uint8_t (&code)[12]) noexcept
{
	const auto u32 = [&code](int i) { return static_cast<uint32_t>(code[i]) | (static_cast<uint32_t>(code[i + 1]) << 8u) |
	                                         (static_cast<uint32_t>(code[i + 2]) << 16u) | (static_cast<uint32_t>(code[i + 3]) << 24u); };
	if (code[0] != 0xE8u || code[5] != 0xB8u || u32(6) != kStockSkinBegin || code[10] != 0xFFu || code[11] != 0xE0u) return 0u;
	return static_cast<uint32_t>(static_cast<uint32_t>(wrapper) + 5u + u32(1));
}

// knownBegin: a wrapper whose work the caller has done already.
inline bool AreSkinPipelineCallbacksStock(const uintptr_t *privData, uintptr_t knownBegin = 0u) noexcept
{
	if (!privData) return true;
	for (int i = 0; i < 7; ++i) {
		const uintptr_t p = privData[i];
		if (!IsStockSkinCallback(p) && !(i == kSkinBeginCallback && p == knownBegin))
			return false;
	}
	return true;
}

// The stock skin node binds its own VS and clears PS through RenderWare's shader cache. Shaders the cache
// knows about are leftovers of the previous RW draw (skygfx buildings) and never reach the ped. A shader
// bound past the cache does reach it, so such a ped must stay native.
inline bool AreBoundShadersRwLeftovers(const void *boundVs, const void *boundPs,
                                       uintptr_t rwLastVs, uintptr_t rwLastPs) noexcept
{
	return (!boundVs || reinterpret_cast<uintptr_t>(boundVs) == rwLastVs) &&
	       (!boundPs || reinterpret_cast<uintptr_t>(boundPs) == rwLastPs);
}

// SkyGFX dualPassPed renders a ped twice: alpha >= ref with ZWrite, then alpha < ref without it.
// Both passes must take the same path, otherwise the second one is a rigid copy beside the first.
struct SkinHardPass {
	const void *atomic = nullptr;
	uint64_t frame = 0u;
	uint32_t alphaRef = 0u;
};

inline bool IsSkinSoftPass(const SkinHardPass &first, const void *atomic, uint64_t frame, uint32_t alphaRef,
                           bool alphaFuncLess, bool zWrite, bool compatibleBlend) noexcept
{
	return alphaFuncLess && !zWrite && compatibleBlend && first.atomic && first.atomic == atomic &&
	       first.frame == frame && first.alphaRef == alphaRef;
}

// RenderWare tests alpha only on translucent meshes: opaque ones are redrawn whole in the soft pass.
// Bit 3 keeps alpha > ref, bit 19 keeps alpha < ref (retained pixel shaders).
inline uint32_t SkinAlphaTestFlags(bool isTranslucent, bool alphaFuncActive, bool softPass) noexcept
{
	if (!isTranslucent || !alphaFuncActive) return 0u;
	return softPass ? 524288u : 8u;
}

} // namespace mc::retained
