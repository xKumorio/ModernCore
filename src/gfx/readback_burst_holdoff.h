// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <cstdint>

namespace mc::gfx {

// Coalesces back-to-back GPU readback bursts (e.g. Arizona 6-16x 512x512 RwRasterLock in one frame)
// by briefly holding off full-resolution Decoupled Replay frames so Readbacks #2..#N hit an empty
// GPU queue (~0.2 ms) instead of draining a freshly queued 1080p Replay frame (~3.5-5 ms each).
struct ReadbackBurstHoldoff {
	int64_t  lastDoneQpc   = 0;
	uint32_t burstCount    = 0u;
	bool     holdoffActive = false;

	void Reset() noexcept { *this = {}; }

	void RecordDone(int64_t nowQpc, int64_t qpcFreq) noexcept
	{
		if (qpcFreq > 0 && lastDoneQpc > 0 && nowQpc > lastDoneQpc &&
		    (nowQpc - lastDoneQpc) < (qpcFreq * 16LL) / 1000LL) {
			burstCount = (burstCount < 64u) ? (burstCount + 1u) : 64u;
		} else {
			burstCount = 1u;
		}
		lastDoneQpc   = nowQpc;
		holdoffActive = true;
	}

	bool InBurst(int64_t nowQpc, int64_t lastPresentQpc, int64_t qpcFreq) const noexcept
	{
		return qpcFreq > 0 && lastDoneQpc > 0 &&
		       (nowQpc - lastDoneQpc) < (qpcFreq * 8LL) / 1000LL &&
		       (lastPresentQpc <= 0 || (nowQpc - lastPresentQpc) < (qpcFreq * 16LL) / 1000LL);
	}

	// Returns true while RenderThread should wait for another back-to-back readback.
	// Never clears lastDoneQpc when holdoff expires so RecordDone() still detects bursts.
	bool ShouldHoldReplay(int64_t nowQpc, int64_t lastPresentQpc, int64_t qpcFreq) noexcept
	{
		if (!holdoffActive || lastDoneQpc <= 0 || lastPresentQpc <= 0 || qpcFreq <= 0)
			return false;
		const int64_t sinceRb   = nowQpc - lastDoneQpc;
		const int64_t sincePres = nowQpc - lastPresentQpc;
		const int64_t rbWindow  = (burstCount >= 2u) ? ((qpcFreq * 4LL) / 1000LL)
		                                             : ((qpcFreq * 2LL) / 1000LL);
		const int64_t presCap   = (burstCount >= 2u) ? ((qpcFreq * 14LL) / 1000LL)
		                                             : ((qpcFreq * 12LL) / 1000LL);
		if (sinceRb < rbWindow && sincePres < presCap)
			return true;
		holdoffActive = false;
		return false;
	}
};

} // namespace mc::gfx
