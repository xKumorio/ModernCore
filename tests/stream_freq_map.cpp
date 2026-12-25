// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/stream_freq_map.h"
#include <cstdio>

using namespace mc::gfx;

int main()
{
	bool ok = true;

	// A stream nobody configured reads as 1, exactly like a fresh D3D9 device.
	if (StoredStreamFreqOrDefault(0u) != 1u) ok = false;
	if (StoredStreamFreqOrDefault(7u) != 7u) ok = false;

	// Plain divider.
	const StreamFreqDecoded plain = DecodeStreamFreq(4u);
	if (!plain.valid || plain.kind != StreamFreqKind::Plain || plain.divider != 4u) ok = false;

	// INDEXEDDATA carries the instance count, INSTANCEDATA the per-instance record step.
	const StreamFreqDecoded indexed = DecodeStreamFreq(kStreamFreqIndexedData | 3u);
	if (!indexed.valid || indexed.kind != StreamFreqKind::Indexed || indexed.divider != 3u) ok = false;
	const StreamFreqDecoded inst = DecodeStreamFreq(kStreamFreqInstancedData | 5u);
	if (!inst.valid || inst.kind != StreamFreqKind::Instanced || inst.divider != 5u) ok = false;

	// The default value stays a plain per-vertex stream.
	const StreamFreqDecoded def = DecodeStreamFreq(kStreamFreqDefault);
	if (!def.valid || def.kind != StreamFreqKind::Plain || def.divider != 1u) ok = false;

	// A divider of 0 and both markers at once are rejected.
	if (DecodeStreamFreq(0u).valid) ok = false;
	if (DecodeStreamFreq(kStreamFreqIndexedData).valid) ok = false;
	if (DecodeStreamFreq(kStreamFreqIndexedData | kStreamFreqInstancedData | 2u).valid) ok = false;

	// Only the divider bits are read, the rest of the word is ignored.
	if (DecodeStreamFreq(0x0000FFFFu | kStreamFreqDividerMask).divider != kStreamFreqDividerMask) ok = false;

	// Stream indices follow D3D9 MaxStreams.
	if (!IsValidStreamIndex(0u) || !IsValidStreamIndex(kStreamFreqStreams - 1u)) ok = false;
	if (IsValidStreamIndex(kStreamFreqStreams)) ok = false;

	// The divider set takes part in the layout cache key, so instanced and plain draws never share a layout.
	uint32_t plainFreqs[kStreamFreqStreams]{};
	uint32_t instFreqs[kStreamFreqStreams]{};
	instFreqs[1] = kStreamFreqInstancedData | 4u;
	if (StreamFreqHash(plainFreqs, kStreamFreqStreams) == StreamFreqHash(instFreqs, kStreamFreqStreams)) ok = false;
	if (AnyStreamFreqNotDefault(plainFreqs, kStreamFreqStreams)) ok = false;
	if (!AnyStreamFreqNotDefault(instFreqs, kStreamFreqStreams)) ok = false;
	const uint64_t unsetPlainHash = StreamFreqHash(plainFreqs, kStreamFreqStreams);
	plainFreqs[3] = kStreamFreqDefault; // an explicit 1 is still the default
	if (AnyStreamFreqNotDefault(plainFreqs, kStreamFreqStreams)) ok = false;
	if (StreamFreqHash(plainFreqs, kStreamFreqStreams) != unsetPlainHash) ok = false;
	// Position in the array matters: the same divider on a different stream is a different state.
	uint32_t movedFreqs[kStreamFreqStreams]{};
	movedFreqs[2] = kStreamFreqInstancedData | 4u;
	if (StreamFreqHash(instFreqs, kStreamFreqStreams) == StreamFreqHash(movedFreqs, kStreamFreqStreams)) ok = false;
	if (!ok) { std::printf("stream_freq_map: FAIL\n"); return 1; }
	std::printf("stream_freq_map: OK\n");
	return 0;
}
