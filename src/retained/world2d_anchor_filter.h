// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc::retained {

// Pure acceptance filter for CSprite::CalcScreenCoors anchors before they consume one of the
// kMaxWorld2DAnchors slots. Mods such as SALodLights.asi / Project2DFX call CalcScreenCoors
// hundreds of times per frame for off-screen and >250 m distant streetlamp coronas; without
// tight viewport bounds, caller-sweep detection, and a near-anchor slot reserve, those calls
// fill the 511-slot cap and hijack near SA-MP / custom nametags and static HUD text (#489).
inline constexpr bool IsCalcScreenAnchorInBounds(float sx, float sy, float vpW, float vpH) noexcept
{
	const float marginX = 0.25f * vpW;
	const float marginY = 0.25f * vpH;
	return sx >= -marginX && sx <= vpW + marginX &&
	       sy >= -marginY && sy <= vpH + marginY;
}

inline constexpr bool ShouldAcceptCalcScreenAnchor(float sx, float sy, float depthZ,
                                                   float vpW, float vpH,
                                                   size_t currentCount, size_t maxCount) noexcept
{
	if (currentCount >= maxCount)
		return false;
	if (!IsCalcScreenAnchorInBounds(sx, sy, vpW, vpH))
		return false;
	// Reserve the upper half of the anchor budget for near/mid-range (< 250 m) world UI
	// so distant LOD-light corona sweeps can never starve nametags or 3D labels.
	if (depthZ > 250.0f && currentCount >= (maxCount / 2u))
		return false;
	return true;
}

// Per-return-address classifier for CSprite::CalcScreenCoors: identifies distant LOD-corona
// sweeps (e.g. SALodLights.asi / Project2DFX emitting >=24 projections >250 m from one callsite
// per frame) and suppresses all anchors from that callsite so 200+ streetlamps cannot pollute
// World2DAnchors or hijack foreground nametags and static HUD clusters (#489/#576360).
class CalcScreenCallerFilter {
public:
	static constexpr size_t   kMaxCallers    = 16u;
	static constexpr uint16_t kFarTripCount  = 24u;
	static constexpr uint16_t kFarKeepCount  = 8u;
	static constexpr uint8_t  kQuietRelease  = 4u;
	static constexpr float    kFarDepthM     = 250.0f;

	void Reset() noexcept
	{
		m_count = 0u;
		m_justSuppressed = false;
	}

	// Returns true when anchors from retAddr should be dropped as a distant LOD-corona sweep.
	// Sets JustSuppressed() on the exact call that first trips suppression in the current frame
	// so the collector can strip earlier anchors from the same retAddr retroactively.
	bool Observe(uintptr_t retAddr, float depthZ) noexcept
	{
		m_justSuppressed = false;
		if (retAddr == 0u)
			return false;
		Entry *e = FindOrAdd(retAddr);
		if (!e)
			return false;
		if (e->curCalls < 0xFFFFu) ++e->curCalls;
		if (depthZ > kFarDepthM && e->curFarCalls < 0xFFFFu)
			++e->curFarCalls;
		if (!e->suppressed && e->curFarCalls >= kFarTripCount) {
			e->suppressed = true;
			e->quietFrames = 0u;
			m_justSuppressed = true;
		}
		return e->suppressed;
	}

	bool JustSuppressed() const noexcept { return m_justSuppressed; }

	void EndFrame() noexcept
	{
		m_justSuppressed = false;
		size_t dst = 0u;
		for (size_t i = 0u; i < m_count; ++i) {
			Entry e = m_entries[i];
			if (e.suppressed) {
				if (e.curCalls > 0u) {
					if (e.curFarCalls >= kFarKeepCount)
						e.quietFrames = 0u;
					else if (++e.quietFrames >= kQuietRelease)
						e.suppressed = false;
				}
			}
			e.curCalls = 0u;
			e.curFarCalls = 0u;
			if (e.suppressed)
				m_entries[dst++] = e;
		}
		m_count = dst;
	}

private:
	struct Entry {
		uintptr_t retAddr     = 0u;
		uint16_t  curCalls    = 0u;
		uint16_t  curFarCalls = 0u;
		uint8_t   quietFrames = 0u;
		bool      suppressed  = false;
	};

	Entry *FindOrAdd(uintptr_t retAddr) noexcept
	{
		for (size_t i = 0u; i < m_count; ++i) {
			if (m_entries[i].retAddr == retAddr)
				return &m_entries[i];
		}
		if (m_count < kMaxCallers) {
			Entry &e = m_entries[m_count++];
			e = Entry{};
			e.retAddr = retAddr;
			return &e;
		}
		// Never evict an already-suppressed LOD-corona caller; reuse the first non-suppressed slot.
		for (size_t i = 0u; i < m_count; ++i) {
			if (!m_entries[i].suppressed) {
				m_entries[i] = Entry{};
				m_entries[i].retAddr = retAddr;
				return &m_entries[i];
			}
		}
		return nullptr;
	}

	Entry  m_entries[kMaxCallers]{};
	size_t m_count          = 0u;
	bool   m_justSuppressed = false;
};

} // namespace mc::retained
