// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string.h>

namespace mc::gfx {

// Key of one CheckDeviceFormat question: every argument takes part, so two formats can never alias.
struct FormatQueryKey {
	uint32_t adapter    = 0u;
	uint32_t devType    = 0u;
	uint32_t adapterFmt = 0u;
	uint32_t usage      = 0u;
	uint32_t rType      = 0u;
	uint32_t checkFmt   = 0u;

	bool operator==(const FormatQueryKey &o) const noexcept
	{
		return adapter == o.adapter && devType == o.devType && adapterFmt == o.adapterFmt &&
		       usage == o.usage && rType == o.rType && checkFmt == o.checkFmt;
	}
};

// Two-way associative cache for CheckDeviceFormat answers. A single slot per hash index evicted a key
// as soon as another key hashed to the same index, so a mod that alternates between two formats (the
// usual "is my texture format supported" check before every draw) missed on every single call and
// asked d3d9.dll again. With two ways the alternating pattern stays a hit; a third colliding key
// evicts round-robin, which only costs a driver round-trip, never a wrong answer.
class FormatQuerySlots {
public:
	static constexpr uint32_t kSlots = 128u;

	bool Find(const FormatQueryKey &key, int32_t &hr) const noexcept
	{
		const uint32_t idx = SlotOf(key);
		for (const Entry &e : m_ways[idx]) {
			if (e.valid && e.key == key) {
				hr = e.hr;
				return true;
			}
		}
		return false;
	}

	void Insert(const FormatQueryKey &key, int32_t hr) noexcept
	{
		const uint32_t idx = SlotOf(key);
		for (uint32_t way = 0u; way < 2u; ++way) {
			Entry &e = m_ways[idx][way];
			if (e.valid && e.key == key) {
				e.hr = hr;
				return;
			}
		}
		for (uint32_t way = 0u; way < 2u; ++way) {
			Entry &e = m_ways[idx][way];
			if (!e.valid) {
				e = Entry{ true, key, hr };
				return;
			}
		}
		// Both ways are taken by other keys: replace them in turn so neither of the two hot keys is
		// punished twice in a row.
		const uint32_t way = m_next[idx] & 1u;
		m_ways[idx][way] = Entry{ true, key, hr };
		m_next[idx] = static_cast<uint8_t>(way ^ 1u);
	}

	void Clear() noexcept
	{
		memset(m_ways, 0, sizeof(m_ways));
		memset(m_next, 0, sizeof(m_next));
	}

	// Index the key maps to. Public so a test can build two keys that really collide.
	static uint32_t SlotOf(const FormatQueryKey &k) noexcept
	{
		uint32_t h = 2166136261u;
		h = (h ^ k.adapter) * 16777619u;
		h = (h ^ k.devType) * 16777619u;
		h = (h ^ k.adapterFmt) * 16777619u;
		h = (h ^ k.usage) * 16777619u;
		h = (h ^ k.rType) * 16777619u;
		h = (h ^ k.checkFmt) * 16777619u;
		return (h ^ (h >> 16u)) & (kSlots - 1u);
	}

private:
	struct Entry {
		bool           valid = false;
		FormatQueryKey key{};
		int32_t        hr = 0;
	};

	Entry    m_ways[kSlots][2]{};
	uint8_t  m_next[kSlots]{};
};

} // namespace mc::gfx
