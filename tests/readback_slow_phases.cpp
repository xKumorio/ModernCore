// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/readback_profile.h"

#include <string.h>

using mc::FormatReadbackPhasesUs;
using mc::ReadbackPhaseTicks;

static int failures = 0;

static void Check(bool ok, const char *what)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		++failures;
	}
}

int main()
{
	// Invalid phases must produce an empty string, never a line of zeroes: "0/0/0/..." in a bug report
	// reads as "the readback was instant", which is the opposite of the truth.
	{
		char out[96];
		memset(out, 'x', sizeof(out));
		const ReadbackPhaseTicks none{};
		Check(!FormatReadbackPhasesUs(none, 1000.0, out, sizeof(out)), "invalid phases report false");
		Check(out[0] == '\0', "invalid phases write an empty string");
	}

	// 1 us per tick keeps the arithmetic readable.
	{
		char out[96];
		ReadbackPhaseTicks p{};
		p.valid = true;
		// queued, renderStart, execStart, execEnd, copyStart are absolute stamps; ticks[] is the split.
		p.ticks = { 0, 12, 34, 0, 56, 120, 7, 3 };
		Check(FormatReadbackPhasesUs(p, 1.0, out, sizeof(out)), "valid phases report true");
		Check(strcmp(out, "0/12/34/0/56/120/7/3") == 0, "phases are printed in split order");
	}

	// 18.5 ms is 18500 us: the real case this line exists for (512x512, 1 MB moved, most of it spent waiting).
	{
		char out[96];
		ReadbackPhaseTicks p{};
		p.valid = true;
		p.ticks = { 0, 0, 0, 17000, 0, 900, 600, 0 };
		Check(FormatReadbackPhasesUs(p, 1.0, out, sizeof(out)), "ms-scale phases fit");
		Check(strcmp(out, "0/0/0/17000/0/900/600/0") == 0, "exec wait dominates the split");
	}

	// A buffer too small for the full split must fail rather than truncate: half a breakdown misleads.
	{
		char out[8];
		ReadbackPhaseTicks p{};
		p.valid = true;
		p.ticks = { 0, 12, 34, 0, 56, 120, 7, 3 };
		Check(!FormatReadbackPhasesUs(p, 1.0, out, sizeof(out)), "small buffer reports false");
		Check(out[0] == '\0', "small buffer leaves an empty string");
	}

	// Nonsense tick rate must not divide the report by zero.
	{
		char out[96];
		ReadbackPhaseTicks p{};
		p.valid = true;
		Check(!FormatReadbackPhasesUs(p, 0.0, out, sizeof(out)), "zero rate reports false");
		Check(!FormatReadbackPhasesUs(p, -1.0, out, sizeof(out)), "negative rate reports false");
		Check(!FormatReadbackPhasesUs(p, 1.0, nullptr, 0), "null buffer reports false");
	}

	if (failures == 0) printf("readback_slow_phases: OK\n");
	return failures == 0 ? 0 : 1;
}
