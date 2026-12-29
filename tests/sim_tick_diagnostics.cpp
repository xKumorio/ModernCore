// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/sim_tick_diagnostics.h"
#include <cstdio>

namespace {

bool CheckBoundary(bool background, int64_t gap)
{
	mc::DiagCounters d{};
	mc::SimTickWindow window{};
	constexpr int64_t freq = 1000000;
	int64_t now = freq;
	if (window.Advance(d, now, freq, true).active) return false;
	now += 10000;
	const auto first = window.Advance(d, now, freq, true);
	if (!first.active || first.texCrQpc != 0) return false;

	d.simTexCrQpc = 246100;
	d.simTexUpQpc = 96000;
	d.simPresQpc = 313600;
	d.simTexCrCnt = 4227;
	d.readbackCnt.store(170);
	d.fontReal.store(40);
	now += gap;
	const auto skipped = window.Advance(d, now, freq, !background);
	if (skipped.active) return false;
	if (background) {
		now += 10000;
		if (window.Advance(d, now, freq, true).active) return false;
	}
	d.simTexCrQpc += 200;
	d.simTexUpQpc += 100;
	d.simPresQpc += 500;
	++d.simTexCrCnt;
	d.readbackCnt.fetch_add(2);
	d.fontReal.fetch_add(3);
	const auto tick = window.Advance(d, now + 34600, freq, true);
	return tick.active && tick.gapMs > 34.59f && tick.gapMs < 34.61f &&
	       tick.texCrQpc == 200 && tick.texUpQpc == 100 && tick.presQpc == 500 &&
	       tick.texCrCnt == 1 && tick.readbacks == 2 && tick.fonts == 3 &&
	       d.readbackCnt.load() == 172 && d.fontReal.load() == 43;
}

bool CheckStreamingBurst()
{
	mc::DiagCounters d{};
	mc::SimTickWindow window{};
	window.Advance(d, 1000, 1000000, true);
	d.RecordTextureCreation(47000, 512, 512, 21, 10);
	d.RecordTextureCreation(14000, 256, 256, 22, 9);
	const auto burst = window.Advance(d, 349300, 1000000, true);
	const auto next = window.Advance(d, 399300, 1000000, true);
	return burst.texCrQpc == 61000 && burst.texCrCnt == 2 && burst.peakCreation.qpc == 47000 &&
	       burst.peakCreation.width == 512 && burst.peakCreation.height == 512 &&
	       burst.peakCreation.format == 21 && burst.peakCreation.mips == 10 &&
	       next.peakCreation.qpc == 0 && next.peakCreation.width == 0 && next.texCrCnt == 0;
}

bool CheckCounters()
{
	mc::DiagCounters d{};
	mc::SimTickWindow window{};
	d.readbackCnt.store(UINT32_MAX);
	d.fontReal.store(UINT32_MAX - 1);
	d.simPresQpc = 90000;
	window.Advance(d, 1000, 1000000, true);
	d.readbackCnt.fetch_add(2);
	d.fontReal.fetch_add(3);
	d.simTexCrQpc = 132;
	const auto tick = window.Advance(d, 500000, 1000000, true);
	const auto next = window.Advance(d, 510000, 1000000, true);
	return tick.active && tick.gapMs == 499.0f && tick.texCrQpc == 132 && tick.presQpc == 0 &&
	       tick.readbacks == 2 && tick.fonts == 3 && next.active &&
	       next.readbacks == 0 && next.fonts == 0 && next.texCrQpc == 0;
}

// A client hook that works for 9 ms before calling us must not be charged to the game (#318, #320).
bool CheckForeignPresent()
{
	const float hooked = mc::ForeignPresentMs(1000000, 1009000, 0.001);
	return hooked > 8.99f && hooked < 9.01f && mc::ForeignPresentMs(0, 1009000, 0.001) == 0.0f &&
	       mc::ForeignPresentMs(1009000, 1000000, 0.001) == 0.0f;
}

} // namespace

int main()
{
	const bool focus = CheckBoundary(true, 30000);
	const bool boundary = CheckBoundary(false, 500000);
	const bool stall = CheckBoundary(false, 8500000);
	const bool counters = CheckCounters();
	std::printf("sim_tick_diagnostics: focus=%d gap500=%d stall=%d counters=%d\n", focus, boundary, stall, counters);
	return CheckStreamingBurst() && CheckForeignPresent() && focus && boundary && stall && counters ? 0 : 1;
}
