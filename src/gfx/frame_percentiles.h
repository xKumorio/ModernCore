// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <algorithm>
#include <limits>
#include <stdint.h>
#include <string.h>

namespace mc::gfx {

// RenderThread only. Keep 30 s where possible, but a 30 FPS cap needs over 33 s for 1000 intervals.
class FramePercentiles {
public:
	void Reset()
	{
		m_head = m_count = 0;
		m_totalMs = 0.0;
	}

	void Record(float ms, bool focused)
	{
		if (!focused || ms >= 500.0f) {
			Reset();
			return;
		}
		if (!(ms > 0.01f)) return;
		while (m_count == kCapacity || (m_count >= 1000u && m_totalMs + ms > 30000.0)) {
			m_totalMs -= m_values[(m_head + kCapacity - m_count) % kCapacity];
			--m_count;
		}
		m_values[m_head] = ms;
		m_totalMs += ms;
		m_head = (m_head + 1u) % kCapacity;
		++m_count;
	}

	// A percentile that has not been sampled yet is unknown, not zero: an unfocused window throws the
	// history away on purpose, and a reader of "1%=0" would take it for a 0 FPS floor. Unknown comes back
	// as NaN, which the STAT line prints as n/a and the report JSON writes as null.
	bool Read(float &one, float &tenth)
	{
		constexpr float kUnavailable = std::numeric_limits<float>::quiet_NaN();
		one = tenth = kUnavailable;
		if (m_count < 100u) return false;
		const uint32_t first = (m_head + kCapacity - m_count) % kCapacity;
		const uint32_t span = (std::min)(m_count, kCapacity - first);
		memcpy(m_scratch, m_values + first, span * sizeof(float));
		memcpy(m_scratch + span, m_values, (m_count - span) * sizeof(float));
		// Nearest rank. Leave each low unavailable until there is at least one full tail sample.
		const uint32_t p99 = m_count - 1u - m_count / 100u;
		std::nth_element(m_scratch, m_scratch + p99, m_scratch + m_count);
		one = 1000.0f / m_scratch[p99];
		if (m_count < 1000u) return true;
		const uint32_t p999 = m_count - 1u - m_count / 1000u;
		std::nth_element(m_scratch + p99 + 1, m_scratch + p999, m_scratch + m_count);
		tenth = 1000.0f / m_scratch[p999];
		return true;
	}

private:
	static constexpr uint32_t kCapacity = 4096;
	float m_values[kCapacity]{};
	float m_scratch[kCapacity]{};
	uint32_t m_head = 0, m_count = 0;
	double m_totalMs = 0.0;
};

} // namespace mc::gfx
