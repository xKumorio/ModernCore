// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/readback_burst_holdoff.h"
#include <cstdio>

namespace {
int g_fail = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		std::printf("FAIL: %s\n", msg);
		++g_fail;
	}
}
} // namespace

int main()
{
	constexpr int64_t kFreq = 10000000LL; // 10 MHz QPC
	constexpr int64_t kMs   = kFreq / 1000LL;

	// 1. Regression for #258/#451064: Readback #1 finishes 4.5 ms after last Present (draining GPU).
	//    Old presCap=4ms fired Replay immediately AND zeroed lastDoneQpc, resetting burstCount to 1 forever.
	{
		mc::gfx::ReadbackBurstHoldoff h{};
		const int64_t lastPres = 100 * kMs;
		const int64_t rb1Done  = lastPres + (45 * kMs) / 10; // +4.5 ms
		h.RecordDone(rb1Done, kFreq);
		Check(h.burstCount == 1u && h.holdoffActive, "rb1 arms holdoff with burstCount=1");
		Check(h.ShouldHoldReplay(rb1Done + (2 * kMs) / 10, lastPres, kFreq),
		      "rb1 at +4.5ms since Present still holds Replay for back-to-back readback #2");
		// Readback #2 arrives 0.4 ms later (hitting empty GPU queue -> completes in 0.3 ms)
		const int64_t rb2Done = rb1Done + (7 * kMs) / 10;
		h.RecordDone(rb2Done, kFreq);
		Check(h.burstCount == 2u, "rb2 promotes burstCount to 2");
		Check(h.InBurst(rb2Done + (3 * kMs) / 10, lastPres, kFreq), "InBurst true during burst");
	}

	// 2. Full 16-readback Arizona burst (each subsequent readback takes 0.3 ms on empty GPU queue):
	//    Zero interleaved Replays; burstCount climbs cleanly to 16.
	{
		mc::gfx::ReadbackBurstHoldoff h{};
		const int64_t lastPres = 500 * kMs;
		int64_t t = lastPres + 4 * kMs; // Readback #1 drains earlier frame in 4 ms
		h.RecordDone(t, kFreq);
		int replays = 0;
		for (int i = 2; i <= 16; ++i) {
			// RenderThread polls 0.15 ms after readback completes
			if (!h.ShouldHoldReplay(t + (15 * kMs) / 100, lastPres, kFreq)) ++replays;
			// SimThread submits readback #i at +0.25 ms, finishes on empty GPU queue at +0.45 ms
			t += (45 * kMs) / 100;
			h.RecordDone(t, kFreq);
		}
		Check(replays == 0, "16-readback burst triggers 0 premature 1080p Replays");
		Check(h.burstCount == 16u, "16-readback burst tracks burstCount == 16");
	}

	// 3. Long burst hitting 14 ms presCap yields 1 Replay without destroying burst continuity.
	{
		mc::gfx::ReadbackBurstHoldoff h{};
		int64_t lastPres = 1000 * kMs;
		h.RecordDone(lastPres + 5 * kMs, kFreq);
		h.RecordDone(lastPres + 10 * kMs, kFreq);
		Check(h.burstCount == 2u, "burstCount == 2 before presCap");
		Check(!h.ShouldHoldReplay(lastPres + 14 * kMs, lastPres, kFreq),
		      "burst yields Replay once 14 ms presCap reached");
		Check(!h.holdoffActive && h.lastDoneQpc > 0,
		      "holdoff deactivates without clearing lastDoneQpc");
		// Replay updates lastPresentQpc; Readback #3 arrives 1 ms later -> burstCount climbs to 3!
		lastPres += 15 * kMs;
		h.RecordDone(lastPres + 1 * kMs, kFreq);
		Check(h.burstCount == 3u, "burst continuity survives presCap Replay");
		Check(h.ShouldHoldReplay(lastPres + 2 * kMs, lastPres, kFreq),
		      "coalescing resumes immediately after presCap Replay");
	}

	// 4. Isolated single readback releases Replay after 2.0 ms idle window.
	{
		mc::gfx::ReadbackBurstHoldoff h{};
		const int64_t lastPres = 2000 * kMs;
		const int64_t rbDone   = lastPres + 1 * kMs;
		h.RecordDone(rbDone, kFreq);
		Check(h.ShouldHoldReplay(rbDone + (19 * kMs) / 10, lastPres, kFreq), "holds at 1.9 ms");
		Check(!h.ShouldHoldReplay(rbDone + 2 * kMs, lastPres, kFreq), "releases at 2.0 ms");
		Check(!h.holdoffActive, "holdoffActive cleared after idle timeout");
	}

	// 5. After >16 ms idle gap, next readback starts a fresh burstCount=1.
	{
		mc::gfx::ReadbackBurstHoldoff h{};
		h.RecordDone(100 * kMs, kFreq);
		h.RecordDone(105 * kMs, kFreq);
		Check(h.burstCount == 2u, "burstCount == 2");
		h.RecordDone(125 * kMs, kFreq); // +20 ms gap
		Check(h.burstCount == 1u, "burstCount resets to 1 after >16 ms gap");
	}

	if (g_fail == 0) std::puts("PASS: readback_burst_holdoff");
	return g_fail ? 1 : 0;
}
