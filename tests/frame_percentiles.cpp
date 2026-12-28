// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/frame_percentiles.h"
#include <cmath>
#include <cstdio>

int main()
{
	static mc::gfx::FramePercentiles samples;
	float one{}, tenth{};
	int bad = 0;
	const auto isNa = [](float v) { return std::isnan(v); };
	const auto expect = [&](bool ok, const char *name) {
		if (!ok) { std::printf("FAIL %s\n", name); ++bad; }
	};

	for (unsigned i = 0; i < 999; ++i) samples.Record(1.0f, true);
	expect(samples.Read(one, tenth) && one == 1000.0f && isNa(tenth),
	       "999 samples give the 1% low and leave the 0.1% unknown, not zero");

	samples.Record(100.0f, true);
	expect(samples.Read(one, tenth) && tenth == 1000.0f, "1000 samples fill the 0.1%");

	samples.Record(10.0f, true);
	expect(samples.Read(one, tenth) && one == 1000.0f && tenth == 100.0f, "one slow frame moves the tail");

	for (unsigned i = 0; i < 5000; ++i) samples.Record(2.0f, true);
	expect(samples.Read(one, tenth) && one == 500.0f && tenth == 500.0f, "a steady stream replaces the history");

	// A 500 ms stall is not a frame: the window starts over and both percentiles are unknown again.
	samples.Record(500.0f, true);
	expect(!samples.Read(one, tenth) && isNa(one) && isNa(tenth), "a stall resets the window to unknown");

	for (unsigned i = 0; i < 1000; ++i) samples.Record(1.0f, true);
	samples.Read(one, tenth);
	samples.Record(1.0f, false);
	expect(!samples.Read(one, tenth) && isNa(one) && isNa(tenth),
	       "losing focus resets the window to unknown rather than to zero");

	std::printf(bad ? "Frame percentiles: %d failures\n" : "Frame percentiles PASS\n", bad);
	return bad ? 1 : 0;
}
