// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc {

// A hitch line reports the frame interval and the sections measured inside it. A live report read
// "dt=75.19ms exec=3.90ms pres=0.19ms sim=24.39ms", which accounts for 28 of 75 ms and leaves whoever
// reads the log believing the frame cost 28 ms. The parts cannot add up to dt by construction: dt runs
// from the previous frame start to this one, the sections sit inside that interval. The remainder is the
// only number that says "most of this hitch happened outside exec/pres/sim" - a deschedule, a wait, a
// driver call - so it is reported instead of being left for the reader to subtract.
struct HitchParts
{
	float execMs = 0.0f;
	float presMs = 0.0f;
	float simMs  = 0.0f;
};

// A part that is negative (a sample that was never filled in) is treated as zero rather than shrinking
// the measured total, and anything that is not a number yields zero instead of poisoning the log line.
inline float HitchRestMs(float dtMs, const HitchParts &parts)
{
	const auto atLeastZero = [](float v) { return (v > 0.0f) ? v : 0.0f; };
	const float measured = atLeastZero(parts.execMs) + atLeastZero(parts.presMs) + atLeastZero(parts.simMs);
	const float rest = atLeastZero(dtMs) - measured;
	return (rest > 0.0f) ? rest : 0.0f;
}

} // namespace mc
