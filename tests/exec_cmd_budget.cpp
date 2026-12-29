// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for the per-op split of the executor frame that EXEC_SLOW reports.
#include "gfx/exec_cmd_budget.h"

#include <cstdint>
#include <cstdio>

using namespace mc::gfx;

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

// Matches the CmdOp values the executor charges, so a renamed op fails here instead of silently
// landing in the wrong slot.
enum : uint32_t { kUploadBuffer = 1u, kSetTexture = 14u, kDrawPrim = 32u, kDrawIndexed = 33u };

int main()
{
	// A frame that spent most of its time replaying draws must say so, largest first.
	{
		ExecCmdBudget b;
		b.Add(kDrawPrim, 100u);
		b.Add(kSetTexture, 4000u);
		b.Add(kDrawIndexed, 900u);
		b.Add(kDrawIndexed, 100u);
		ExecCmdCost top[3]{};
		const size_t n = b.Busiest(top);
		Check(n == 3u, "three ops were charged");
		Check(top[0].op == kSetTexture && top[0].qpc == 4000u && top[0].count == 1u, "busiest op first");
		Check(top[1].op == kDrawIndexed && top[1].qpc == 1000u && top[1].count == 2u, "two draws aggregate");
		Check(top[2].op == kDrawPrim, "cheapest op last");
		Check(b.TotalQpc() == 5100u, "total is the sum");
		Check(b.Distinct() == 3u, "three distinct ops");
		Check(b.Count(kDrawIndexed) == 2u, "per-op count");
		Check(b.Qpc(kDrawIndexed) == 1000u, "per-op time");
	}

	// Asking for fewer entries than were charged keeps only the busiest ones, regardless of op order.
	{
		ExecCmdBudget b;
		b.Add(kUploadBuffer, 50u);
		b.Add(kDrawPrim, 500u);
		b.Add(kDrawIndexed, 5000u);
		ExecCmdCost top[2]{};
		const size_t n = b.Busiest(top);
		Check(n == 2u, "the array bounds the answer");
		Check(top[0].op == kDrawIndexed && top[1].op == kDrawPrim, "the cheapest op is dropped");
	}
	{
		ExecCmdBudget b;
		b.Add(kUploadBuffer, 5000u);
		b.Add(kSetTexture, 500u);
		b.Add(kDrawPrim, 50u);
		b.Add(kDrawIndexed, 500u);
		ExecCmdCost top[2]{};
		const size_t n = b.Busiest(top);
		Check(n == 2u, "descending order still bounds the answer");
		Check(top[0].op == kUploadBuffer && top[0].qpc == 5000u, "descending keeps busiest op");
		Check(top[1].op == kSetTexture && top[1].qpc == 500u,
		      "a cheaper or tied later op must not overwrite the N-th slot");
	}

	// A tie keeps the lower op first, so two frames with the same cost print the same order.
	{
		ExecCmdBudget b;
		b.Add(kDrawPrim, 700u);
		b.Add(kDrawIndexed, 700u);
		ExecCmdCost top[2]{};
		Check(b.Busiest(top) == 2u && top[0].op == kDrawPrim, "ties are ordered by op");
	}

	// An op introduced past the slot array is dropped instead of writing out of bounds, and a zero
	// duration (a command the clock could not separate from its neighbour) is not a measurement.
	{
		ExecCmdBudget b;
		b.Add(kExecCmdSlots, 1000u);
		b.Add(kExecCmdSlots + 7u, 1000u);
		b.Add(kDrawPrim, 0u);
		Check(b.TotalQpc() == 0u && b.Distinct() == 0u, "out-of-range op and zero time are ignored");
		ExecCmdCost top[1]{};
		Check(b.Busiest(top) == 0u, "nothing to report");
	}

	// The executor keeps one budget per frame; the frame boundary must not carry cost over.
	{
		ExecCmdBudget b;
		b.Add(kDrawPrim, 800u);
		b.Reset();
		Check(b.TotalQpc() == 0u && b.Distinct() == 0u && b.Count(kDrawPrim) == 0u, "reset clears every slot");
		b.Add(kSetTexture, 20u);
		ExecCmdCost top[1]{};
		Check(b.Busiest(top) == 1u && top[0].qpc == 20u, "cost after reset is the new frame only");
	}

	// 64-bit accumulation must survive a long session of 32-bit-sized per-command times.
	{
		ExecCmdBudget b;
		for (uint32_t i = 0; i < 1000u; ++i)
			b.Add(kDrawIndexed, 0x00FFFFFFull);
		Check(b.Qpc(kDrawIndexed) == 1000ull * 0x00FFFFFFull, "accumulation stays 64-bit");
		Check(b.Count(kDrawIndexed) == 1000u, "count stays exact");
	}

	if (g_fails == 0)
		std::printf("exec_cmd_budget: all checks passed\n");
	return g_fails == 0 ? 0 : 1;
}
