// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

#include "../core/config.h"

namespace mc::sim {

// On Amazing Online, never boost SimHz above 100 Hz during UI/CEF/cursor states: jumping Sim from 100 Hz
// to 175-200.2 Hz while running on foot in interiors triggers Amazing's server-side tickrate/speed AC (#243).
// Non-Amazing servers keep a 240 Hz UI boost ceiling while respecting user MaxFps and a 100 Hz floor.
inline uint32_t ComputeUiBoostSimHz(uint32_t monitorHz, uint32_t capFps, bool hasAmazing) noexcept
{
	const uint32_t maxUiHz = hasAmazing ? 100u : 240u;
	const uint32_t targetUiHz = (monitorHz >= 100u) ? ((monitorHz <= maxUiHz) ? monitorHz : maxUiHz) : 100u;
	return (capFps > 0u && capFps < targetUiHz) ? capFps : targetUiHz;
}

// GTA:SA sniper bullet range degrades above 60 Hz (#314), so cap SimHz to 60 Hz ONLY when GPU Replay
// is actually active to keep visual Render FPS uncapped. CameraInterp=1 alone is insufficient: with
// MaxFps <= SimHz the presenter is in 1:1 lockstep and capping SimHz still hard-locks Render FPS (#490).
inline constexpr bool ShouldCapSniperSimHz(uint32_t hz, uint32_t presentStride,
                                           uint32_t simHz, uint32_t capFps,
                                           bool cameraInterp, bool usingSniper) noexcept
{
	return hz > 60u && presentStride == 0u &&
	       mc::IsSubTickInterpActive(simHz, capFps, cameraInterp) && usingSniper;
}

// QPC fixed-timestep Sim pacer (60 / 90 / 100 Hz presets, Bresenham integer-ms dithering,
// CREATE_WAITABLE_TIMER_HIGH_RESOLUTION + <0.5ms spin-wait, MAX_CATCHUP_TICKS=2 anti-spiral).
class DecoupledLoop {
public:
	static DecoupledLoop &Instance();

	bool Install();
	void Shutdown();
	bool InstallSampFpsLimitHook();

	int64_t  QpcNow() const;
	int64_t  SimPeriodQpc() const { return m_targetPeriodQpc; }
	uint32_t FullTickTargetHz() const { return m_fullTickTargetHz; }
	int64_t  LastSimTickQpc() const { return m_lastTickQpc; }
	float    MeasuredSimHz() const { return m_measuredSimHz; }
	float    LastPaceMs() const { return m_lastPaceMs; }
	int64_t  LastPaceSleepQpc() const { return m_lastPaceQpc; }
	bool     IsActive() const { return m_installed; }
	void     PaceBeforeTimerUpdate();

private:
	DecoupledLoop() = default;
	~DecoupledLoop() { Shutdown(); }

	bool     m_installed       = false;
	void    *m_waitTimer       = nullptr;
	int64_t  m_qpcFreq         = 1;
	int64_t  m_targetPeriodQpc = 1;
	uint32_t m_fullTickTargetHz = 0; // [SimThread] Zero means unpaced, even though the camera needs a period.
	int64_t  m_nextTickQpc     = 0;
	int64_t  m_lastTickQpc     = 0;

	// Bresenham integer-ms accumulator for exact 60/90 Hz wall-clock lock (zero CTimer drift).
	uint32_t m_bresAccum       = 0;

	// Rolling Sim Hz & Sim CPU work ms telemetry
	int64_t  m_fpsWindowQpc    = 0;
	uint32_t m_fpsTicks        = 0;
	float    m_measuredSimHz   = 0.0f;
	float    m_simWorkMsAccum  = 0.0f;
	uint32_t m_simWorkSamples  = 0;
	float    m_measuredSimMs   = 0.0f;
	float    m_lastPaceMs      = 0.0f;
	int64_t  m_lastPaceQpc     = 0;
};

} // namespace mc::sim
