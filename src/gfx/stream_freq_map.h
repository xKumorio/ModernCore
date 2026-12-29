// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3D9 hardware instancing is driven by SetStreamSourceFreq. The bridge does not apply the dividers yet
// (see ModernCore_INSTANCING.md), but it must at least remember and report what the mod asked for: the
// old code returned 1 from GetStreamSourceFreq no matter what had been set.
inline constexpr uint32_t kStreamFreqStreams        = 16u;          // D3D9 MaxStreams
inline constexpr uint32_t kStreamFreqIndexedData   = 0x80000000u;   // D3DSTREAMSOURCE_INDEXEDDATA
inline constexpr uint32_t kStreamFreqInstancedData = 0x40000000u;   // D3DSTREAMSOURCE_INSTANCEDATA
inline constexpr uint32_t kStreamFreqDividerMask   = 0x7FFFFFu;
inline constexpr uint32_t kStreamFreqDefault       = 1u;

enum class StreamFreqKind : uint8_t {
	Plain     = 0u, // per-vertex stream, optionally with a divider
	Indexed   = 1u, // this stream carries the instance count
	Instanced = 2u, // this stream carries one record per N instances
};

struct StreamFreqDecoded {
	StreamFreqKind kind    = StreamFreqKind::Plain;
	uint32_t       divider = kStreamFreqDefault;
	bool           valid   = true; // false: a divider of 0, which D3D9 rejects with D3DERR_INVALIDCALL
};

inline bool IsValidStreamIndex(uint32_t stream) noexcept
{
	return stream < kStreamFreqStreams;
}

inline StreamFreqDecoded DecodeStreamFreq(uint32_t value) noexcept
{
	StreamFreqDecoded out{};
	out.divider = value & kStreamFreqDividerMask;
	if ((value & kStreamFreqIndexedData) != 0u && (value & kStreamFreqInstancedData) != 0u) {
		out.valid = false; // both markers at once is not a legal D3D9 argument
		return out;
	}
	out.kind = ((value & kStreamFreqIndexedData) != 0u)   ? StreamFreqKind::Indexed
	         : ((value & kStreamFreqInstancedData) != 0u) ? StreamFreqKind::Instanced
	                                                      : StreamFreqKind::Plain;
	if (out.divider == 0u) out.valid = false;
	return out;
}

// D3D9 draws N instances when a stream carries D3DSTREAMSOURCE_INDEXEDDATA | N. Two such streams is not a
// legal D3D9 state; the first one wins here.
inline uint32_t InstanceCountFromStreamFreqs(const uint32_t *freqs, uint32_t count) noexcept
{
	for (uint32_t i = 0u; i < count; ++i) {
		const StreamFreqDecoded d = DecodeStreamFreq(freqs[i]);
		if (d.valid && d.kind == StreamFreqKind::Indexed) return d.divider;
	}
	return kStreamFreqDefault;
}

struct SlotInstancing {
	bool     perInstance = false;
	uint32_t stepRate    = 0u;
};

// Classification of one stream for the D3D11 input layout. Only D3DSTREAMSOURCE_INSTANCEDATA makes a
// stream per-instance; a bare divider is D3D9's per-vertex divide, which D3D11 cannot express, so such a
// stream stays per-vertex (the divider is reported as an ignored call).
inline SlotInstancing SlotInstancingOf(uint32_t freq) noexcept
{
	const StreamFreqDecoded d = DecodeStreamFreq(freq);
	if (!d.valid || d.kind != StreamFreqKind::Instanced) return SlotInstancing{};
	return SlotInstancing{ true, d.divider };
}

// Value reported back by GetStreamSourceFreq: a stream nobody configured reads as 1, like a fresh D3D9 device.
inline uint32_t StoredStreamFreqOrDefault(uint32_t stored) noexcept
{
	return stored == 0u ? kStreamFreqDefault : stored;
}

// Fold of every stream divider. Two draws of the same declaration with different dividers must not share
// an input layout: the slot classification and the step rate are baked into the layout.
// Unset (0) and explicit default (1) normalize to the same value so SetStreamSourceFreq(s, 1) does not
// create duplicate input layout entries.
inline uint64_t StreamFreqHash(const uint32_t *freqs, uint32_t count) noexcept
{
	uint64_t h = 1469598103934665603ull;
	for (uint32_t i = 0u; i < count; ++i) {
		h ^= static_cast<uint64_t>(StoredStreamFreqOrDefault(freqs[i]));
		h *= 1099511628211ull;
	}
	return h;
}

// True when at least one stream asks for something other than the default per-vertex divider.
inline bool AnyStreamFreqNotDefault(const uint32_t *freqs, uint32_t count) noexcept
{
	for (uint32_t i = 0u; i < count; ++i)
		if (freqs[i] != 0u && freqs[i] != kStreamFreqDefault) return true;
	return false;
}

} // namespace mc::gfx
