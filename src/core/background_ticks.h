// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// [SimThread] Ticks while the window is in the background. SIM_GAP covers only the focused game, but a client
// that stops ticking there stops sending packets too.
class BackgroundTicks {
public:
	static constexpr float    kGapMs      = 500.0f;
	static constexpr uint32_t kLoggedGaps = 8u;

	struct Event {
		bool     logGap = false, returned = false;
		double   awayMs = 0.0;
		float    worstGapMs = 0.0f;
		// Where an average away tick went: the part the pacer slept and the part it could not account
		// for. SIM_SLOW answers that for focused play, but it is fed from ticks that have a 3D view, and
		// an inactive window produces none - so the split has to travel with the return line instead.
		float    avgPaceMs = 0.0f, avgRestMs = 0.0f;
		uint32_t ticks = 0u, gaps = 0u;
	};

	void Reset()
	{
		m_away = false;
		m_state = {};
		m_paceSumMs = 0.0f;
		m_restSumMs = 0.0f;
	}

	// gapMs is the time since the previous tick, paceMs the part of it spent inside the pacer.
	Event Advance(bool focused, float gapMs, float paceMs = 0.0f)
	{
		Event e{};
		if (focused && !m_away) return e;
		if (!m_away) {
			// This gap began in focus, SIM_GAP reports it.
			m_away = true;
			m_state = {};
			m_paceSumMs = 0.0f;
			m_restSumMs = 0.0f;
			return e;
		}
		m_state.awayMs += gapMs;
		if (gapMs > m_state.worstGapMs) m_state.worstGapMs = gapMs;
		if (gapMs >= kGapMs) ++m_state.gaps;
		m_paceSumMs += paceMs;
		m_restSumMs += (gapMs > paceMs) ? (gapMs - paceMs) : 0.0f;
		++m_state.ticks;
		e = m_state;
		if (m_state.ticks) {
			const float inv = 1.0f / static_cast<float>(m_state.ticks);
			e.avgPaceMs = m_paceSumMs * inv;
			e.avgRestMs = m_restSumMs * inv;
		}
		e.logGap   = gapMs >= kGapMs && m_state.gaps <= kLoggedGaps;
		e.returned = focused;
		m_away     = !focused;
		return e;
	}

private:
	bool  m_away = false;
	Event m_state{};
	float m_paceSumMs = 0.0f, m_restSumMs = 0.0f;
};

} // namespace mc
