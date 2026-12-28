// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/stat_format.h"
#include <cstdio>
#include <cstring>
#include <limits>

int main()
{
	int bad = 0;
	char buf[32]{};
	const auto expect = [&](const char *got, const char *want, const char *name) {
		if (strcmp(got, want) != 0) {
			std::printf("FAIL %s: got \"%s\", want \"%s\"\n", name, got, want);
			++bad;
		}
	};
	const float nan = std::numeric_limits<float>::quiet_NaN();

	// What an unfocused window produces: no samples at all.
	expect(mc::FormatStatOrNa(nan, buf, sizeof(buf), false), "n/a", "NaN fps");
	expect(mc::FormatStatOrNa(nan, buf, sizeof(buf), true), "n/a", "NaN ms");
	expect(mc::FormatStatOrNa(0.0f, buf, sizeof(buf), false), "n/a", "zero fps is not a measurement");
	expect(mc::FormatStatOrNa(-1.0f, buf, sizeof(buf), true), "n/a", "negative ms is not a measurement");

	// Real values keep their formatting, so the line still reads as before when there is data.
	expect(mc::FormatStatOrNa(115.0f, buf, sizeof(buf), false), "115", "1% low");
	expect(mc::FormatStatOrNa(41.4f, buf, sizeof(buf), false), "41", "0.1% low rounds down");
	expect(mc::FormatStatOrNa(63.3f, buf, sizeof(buf), true), "63.3ms", "max frame dt");

	// The buffer argument is honoured: a squeezed buffer truncates, it does not overrun.
	char tight[8]{};
	mc::FormatStatOrNa(123456.0f, tight, sizeof(tight), false);
	if (strlen(tight) >= sizeof(tight)) { std::printf("FAIL tight buffer\n"); ++bad; }

	std::printf(bad ? "stat format: %d failures\n" : "stat format PASS\n", bad);
	return bad ? 1 : 0;
}
