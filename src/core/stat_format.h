// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdio.h>

namespace mc {

// A statistic the window never sampled is not zero, and printing 0 gives a reader a number to believe:
// an unfocused window discards the frame-time history on purpose, so "1%=0" looked like a 0 FPS floor
// for 532 of the 541 STAT windows in one live log. Zero and NaN both render as "n/a" here.
// snprintf rather than _snprintf_s so the formatting can be unit-tested off Windows; it truncates into
// the buffer the same way.
inline const char *FormatStatOrNa(float value, char *buf, size_t cap, bool asMs)
{
	if (!buf || !cap)
		return "";
	if (value > 0.0f)
		snprintf(buf, cap, asMs ? "%.1fms" : "%.0f", static_cast<double>(value));
	else
		snprintf(buf, cap, "n/a");
	return buf;
}

} // namespace mc
