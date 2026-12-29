// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/hitch_breakdown.h"

#include <cmath>
#include <cstdio>

using mc::HitchParts;
using mc::HitchRestMs;

static int g_fails = 0;

static void Check(bool ok, const char *what)
{
	if (!ok) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

static bool Near(float got, float want, float tolerance = 0.01f)
{
	return std::fabs(got - want) <= tolerance;
}

static float Rest(float dt, float exec, float pres, float sim)
{
	return HitchRestMs(dt, HitchParts{ exec, pres, sim });
}

int main()
{
	// The sample from a live report: 75.19 ms of interval, 28.48 ms of sections, so 46.71 ms happened
	// somewhere the three sections do not cover. The line used to print only the sections.
	Check(Near(Rest(75.19f, 3.90f, 0.19f, 24.39f), 46.71f), "the live hitch leaves 46.71 ms unaccounted");

	// A frame whose sections do cover the interval has nothing left over.
	Check(Near(Rest(2.5f, 1.0f, 0.6f, 0.9f), 0.0f), "a fully accounted frame has no remainder");
	Check(Near(Rest(2.5f, 1.0f, 0.6f, 0.4f), 0.5f), "a partly accounted frame reports the difference");

	// Sections measured against a different clock can add up to more than the interval; the line must not
	// report negative time.
	Check(Near(Rest(10.0f, 6.0f, 5.0f, 4.0f), 0.0f), "sections longer than the interval clamp to zero");

	// A sample that was never filled in leaves the whole interval as the remainder.
	Check(Near(Rest(75.19f, 0.0f, 0.0f, 0.0f), 75.19f), "no sections means the whole interval is unaccounted");

	// Negative sections cannot be subtracted from the interval to inflate the remainder.
	Check(Near(Rest(10.0f, -4.0f, 2.0f, 1.0f), 7.0f), "a negative section counts as zero");

	// Garbage in, zero out: a log line must never read "rest=nan".
	Check(Near(Rest(std::nanf(""), 1.0f, 1.0f, 1.0f), 0.0f), "a NaN interval reports zero");
	Check(Near(Rest(10.0f, std::nanf(""), 1.0f, 1.0f), 8.0f), "a NaN section counts as zero");
	Check(Near(Rest(-5.0f, 0.0f, 0.0f, 0.0f), 0.0f), "a negative interval reports zero");

	if (g_fails == 0)
		std::printf("hitch_breakdown: all checks passed\n");
	return g_fails == 0 ? 0 : 1;
}
