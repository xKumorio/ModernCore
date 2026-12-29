// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc::gfx {

// EXEC_SLOW measures the frame with four buckets - uploads, texture uploads, retained work and
// "other" - and a 50 ms frame that spent all of it in "other" cannot be acted on. This keeps the
// per-op split of that remainder: each command is charged with the time the executor spent replaying
// it, so a slow frame names the op that ate the milliseconds instead of hiding it.
inline constexpr uint32_t kExecCmdSlots = 64u; // CmdOp is 47 values wide and stays below this

struct ExecCmdCost {
	uint32_t op    = 0u;
	uint64_t qpc   = 0u;
	uint32_t count = 0u;
};

class ExecCmdBudget {
public:
	// Nothing is charged for the first command of a frame: an op is credited with the time the
	// previous command took, so the accumulator never has to guess where one command ends.
	void Add(uint32_t op, uint64_t qpc) noexcept
	{
		if (op >= kExecCmdSlots || qpc == 0u)
			return;
		if (m_slots[op].count == 0u)
			++m_distinct;
		m_slots[op].qpc += qpc;
		++m_slots[op].count;
		m_total += qpc;
	}

	void Reset() noexcept
	{
		for (uint32_t i = 0; i < kExecCmdSlots; ++i)
			m_slots[i] = ExecCmdSlot{};
		m_total = 0u;
		m_distinct = 0u;
	}

	uint64_t Qpc(uint32_t op) const noexcept { return op < kExecCmdSlots ? m_slots[op].qpc : 0u; }
	uint32_t Count(uint32_t op) const noexcept { return op < kExecCmdSlots ? m_slots[op].count : 0u; }
	uint64_t TotalQpc() const noexcept { return m_total; }
	uint32_t Distinct() const noexcept { return m_distinct; }

	// Busiest ops, highest first. Ties keep the lower op first so consecutive frames print the same
	// order for the same cost. Returns how many entries were written (at most N).
	template <size_t N>
	size_t Busiest(ExecCmdCost (&out)[N]) const noexcept
	{
		static_assert(N >= 1u, "ask for at least one slot");
		size_t n = 0;
		for (uint32_t op = 0; op < kExecCmdSlots; ++op) {
			if (m_slots[op].count == 0u)
				continue;
			const ExecCmdCost c{ op, m_slots[op].qpc, m_slots[op].count };
			if (n == N && out[N - 1u].qpc >= c.qpc)
				continue;
			size_t at = (n < N) ? n : (N - 1u);
			while (at > 0u && out[at - 1u].qpc < c.qpc) {
				out[at] = out[at - 1u];
				--at;
			}
			if (n < N)
				++n;
			out[at] = c;
		}
		return n;
	}

private:
	struct ExecCmdSlot {
		uint64_t qpc   = 0u;
		uint32_t count = 0u;
	};

	ExecCmdSlot m_slots[kExecCmdSlots]{};
	uint64_t    m_total    = 0u;
	uint32_t    m_distinct = 0u;
};

} // namespace mc::gfx
