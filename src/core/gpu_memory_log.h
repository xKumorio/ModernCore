// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

struct GpuMemoryMb {
	uint32_t localUsed = 0u, localBudget = 0u, sharedUsed = 0u, sharedBudget = 0u;

	// Windows starts moving resources out of video memory past the budget.
	bool Over() const { return localBudget != 0u && localUsed > localBudget; }
};

// [SimThread] Reports the memory when it moves, so a long session does not fill the log.
class GpuMemoryLog {
public:
	static constexpr uint32_t kStepMb = 128u;

	bool Take(const GpuMemoryMb &now)
	{
		if (now.localBudget == 0u && now.sharedBudget == 0u) return false; // The adapter gave no answer.
		if (m_logged && now.Over() == m_last.Over() && !Moved(now.localUsed, m_last.localUsed) &&
		    !Moved(now.sharedUsed, m_last.sharedUsed) && !Moved(now.localBudget, m_last.localBudget))
			return false;
		m_logged = true;
		m_last   = now;
		return true;
	}

private:
	static bool Moved(uint32_t a, uint32_t b) { return (a > b ? a - b : b - a) >= kStepMb; }

	GpuMemoryMb m_last{};
	bool        m_logged = false;
};

} // namespace mc
