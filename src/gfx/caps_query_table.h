// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string.h>

namespace mc::gfx {

// Memo for D3D9 capability queries whose answer cannot change while the device lives. GetDeviceCaps and
// CheckDeviceFormat are already cached, but CheckDeviceMultiSampleType / CheckDeviceFormatConversion /
// CheckDepthStencilMatch still reached d3d9.dll on every call, and mods query them per texture and per Reset.
struct CapsQueryKey {
	uint32_t kind = 0u; // query kind, so equal argument tuples never alias across query types
	uint32_t a = 0u;
	uint32_t b = 0u;
	uint32_t c = 0u;
	uint32_t d = 0u;
	uint32_t e = 0u;

	bool operator==(const CapsQueryKey &o) const noexcept
	{
		return kind == o.kind && a == o.a && b == o.b && c == o.c && d == o.d && e == o.e;
	}
};

struct CapsQueryResult {
	int32_t  hr      = 0;   // HRESULT of the original query, including D3DERR_NOTAVAILABLE
	uint32_t quality = 0u;  // multisample quality levels; 0 for queries that do not report any
};

// Fixed table without allocation, two ways per hash index. A third key that collides replaces one of
// the ways round-robin, which only costs one extra driver round-trip for the evicted key instead of a
// wrong answer. Two ways matter in practice: the game and a mod usually ask about the same two or three
// multisample formats in a row, and with one slot per index those alternated and missed every call.
class CapsQueryTable {
public:
	static constexpr uint32_t kSlots = 128u;

	bool Find(const CapsQueryKey &key, CapsQueryResult &out) const noexcept
	{
		for (uint32_t way = 0u; way < kWays; ++way) {
			const Entry &e = m_slots[SlotOf(key)][way];
			if (e.valid && e.key == key) {
				out = e.result;
				return true;
			}
		}
		return false;
	}

	void Insert(const CapsQueryKey &key, const CapsQueryResult &result) noexcept
	{
		const uint32_t idx = SlotOf(key);
		for (uint32_t way = 0u; way < kWays; ++way) {
			Entry &e = m_slots[idx][way];
			if (e.valid && e.key == key) {
				e.result = result;
				return;
			}
		}
		for (uint32_t way = 0u; way < kWays; ++way) {
			Entry &e = m_slots[idx][way];
			if (!e.valid) {
				e = Entry{ true, key, result };
				return;
			}
		}
		const uint32_t way = m_next[idx] % kWays;
		m_slots[idx][way] = Entry{ true, key, result };
		m_next[idx] = static_cast<uint8_t>((way + 1u) % kWays);
	}

	void Clear() noexcept
	{
		for (auto &slot : m_slots)
			for (auto &e : slot) e = Entry{};
		memset(m_next, 0, sizeof(m_next));
	}

	// Index the key maps to. Public so a test can build two keys that really collide.
	static uint32_t SlotOf(const CapsQueryKey &k) noexcept
	{
		uint32_t h = 2166136261u ^ k.kind;
		h = (h ^ k.a) * 16777619u;
		h = (h ^ k.b) * 16777619u;
		h = (h ^ k.c) * 16777619u;
		h = (h ^ k.d) * 16777619u;
		h = (h ^ k.e) * 16777619u;
		return (h ^ (h >> 15u)) & (kSlots - 1u);
	}

private:
	static constexpr uint32_t kWays = 2u;

	struct Entry {
		bool            valid = false;
		CapsQueryKey    key{};
		CapsQueryResult result{};
	};

	Entry   m_slots[kSlots][kWays]{};
	uint8_t m_next[kSlots]{};
};

} // namespace mc::gfx
