// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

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

// Fixed open-addressed table without allocation. A colliding insert replaces its slot, which only costs
// one extra driver round-trip for the evicted key instead of a wrong answer.
class CapsQueryTable {
public:
	static constexpr uint32_t kSlots = 128u;

	bool Find(const CapsQueryKey &key, CapsQueryResult &out) const noexcept
	{
		const Entry &e = m_slots[SlotOf(key)];
		if (!e.valid || !(e.key == key)) return false;
		out = e.result;
		return true;
	}

	void Insert(const CapsQueryKey &key, const CapsQueryResult &result) noexcept
	{
		m_slots[SlotOf(key)] = Entry{ true, key, result };
	}

	void Clear() noexcept { for (auto &e : m_slots) e = Entry{}; }

private:
	struct Entry {
		bool            valid = false;
		CapsQueryKey    key{};
		CapsQueryResult result{};
	};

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

	Entry m_slots[kSlots]{};
};

} // namespace mc::gfx
