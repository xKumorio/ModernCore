// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// [SimThread] Where an average tick goes. SIM_SPIKE shows single long ticks, not a game that is slow all the time.
class SimPhaseAverage {
public:
	struct Phases {
		float tick = 0.0f, game = 0.0f, scene = 0.0f, endToPresent = 0.0f, present = 0.0f, pace = 0.0f, waitSlot = 0.0f;
	};
	static constexpr uint32_t kMinTicks   = 20u;
	static constexpr uint32_t kMinPauseMs = 30000u;

	void Reset()
	{
		m_sum = {};
		m_targetMsSum = 0.0;
		m_ticks = 0u;
		m_targetTicks = 0u;
	}

	void Add(const Phases &p, uint32_t targetHz = 0u)
	{
		m_sum.tick += p.tick;
		m_sum.game += p.game;
		m_sum.scene += p.scene;
		m_sum.endToPresent += p.endToPresent;
		m_sum.present += p.present;
		m_sum.pace += p.pace;
		m_sum.waitSlot += p.waitSlot;
		if (targetHz > 0u) {
			m_targetMsSum += 1000.0 / static_cast<double>(targetHz);
			++m_targetTicks;
		}
		++m_ticks;
	}

	// Closes the window. True when the tick rate stayed 15% under the target and a line is due.
	bool Take(uint32_t targetHz, uint32_t nowMs, Phases &average, float &hz)
	{
		const Phases   sum          = m_sum;
		const uint32_t ticks        = m_ticks;
		const double   targetMsSum  = m_targetMsSum;
		const uint32_t targetTicks  = m_targetTicks;
		m_sum         = {};
		m_targetMsSum = 0.0;
		m_ticks       = 0u;
		m_targetTicks = 0u;
		if (ticks < kMinTicks || targetHz == 0u || sum.tick <= 0.0f) return false;
		const float inv = 1.0f / static_cast<float>(ticks);
		average = { sum.tick * inv, sum.game * inv, sum.scene * inv, sum.endToPresent * inv,
		            sum.present * inv, sum.pace * inv, sum.waitSlot * inv };
		hz      = 1000.0f / average.tick;
		const float effTargetHz = (targetTicks == ticks && targetMsSum > 0.0)
			? static_cast<float>(static_cast<double>(targetTicks) * 1000.0 / targetMsSum)
			: static_cast<float>(targetHz);
		if (hz >= effTargetHz * 0.85f || (m_logged && nowMs - m_lastMs < kMinPauseMs)) return false;
		m_logged = true;
		m_lastMs = nowMs;
		return true;
	}

private:
	Phases   m_sum{};
	double   m_targetMsSum = 0.0;
	uint32_t m_ticks = 0u, m_targetTicks = 0u, m_lastMs = 0u;
	bool     m_logged = false;
};

} // namespace mc
