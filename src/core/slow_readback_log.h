// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// [SimThread] Decides which synchronous readbacks are worth walking the stack for.
class SlowReadbackLog {
public:
	static constexpr double   kSlowMs     = 8.0;
	static constexpr uint32_t kMinPauseMs = 2000u;
	static constexpr uint32_t kMaxLines   = 32u;

	bool Take(double ms, uint32_t nowMs)
	{
		if (ms < kSlowMs) return false;
		++m_slow;
		if (m_lines >= kMaxLines || (m_lines > 0u && nowMs - m_lastMs < kMinPauseMs)) return false;
		m_lastMs = nowMs;
		++m_lines;
		return true;
	}

	uint32_t Slow() const { return m_slow; }

private:
	uint32_t m_lastMs = 0u, m_lines = 0u, m_slow = 0u;
};

} // namespace mc
