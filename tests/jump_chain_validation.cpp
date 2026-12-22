// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#include "core/patch.h"
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Chains that ValidateJumpChainExecutable must reject: null entry, self-loops,
// cycles, jumps that cross the 8-hop budget, jumps to null/low addresses.
// Chains that must stay accepted: terminal instruction, clean short chains.

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) { std::printf("FAIL %s\n", what); ++g_fails; }
}

namespace {

struct Page
{
	void *mem = nullptr;
	size_t size = 4096;
	Page()
	{
		mem = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
		if (mem) memset(mem, 0x90, size);
	}
	~Page() { if (mem) VirtualFree(mem, 0, MEM_RELEASE); }
	void WriteE9(size_t off, uintptr_t targetAbs)
	{
		uint8_t *b = static_cast<uint8_t *>(mem);
		b[off] = 0xE9;
		const int32_t rel = static_cast<int32_t>(targetAbs - (reinterpret_cast<uintptr_t>(mem) + static_cast<uintptr_t>(off) + 5u));
		memcpy(b + off + 1, &rel, 4);
	}
	void WriteEB(size_t off, uintptr_t targetAbs)
	{
		uint8_t *b = static_cast<uint8_t *>(mem);
		b[off] = 0xEB;
		const int8_t rel = static_cast<int8_t>(targetAbs - (reinterpret_cast<uintptr_t>(mem) + static_cast<uintptr_t>(off) + 2u));
		b[off + 1] = static_cast<uint8_t>(rel);
	}
	void SetTerminal(size_t off)
	{
		static_cast<uint8_t *>(mem)[off] = 0xC3;
	}
	uintptr_t Abs(size_t off) const { return reinterpret_cast<uintptr_t>(mem) + static_cast<uintptr_t>(off); }
};

// Fresh executable page per scenario so allocations never overlap.
struct Scenario
{
	Page page;
	uintptr_t Base() const { return reinterpret_cast<uintptr_t>(page.mem); }
};

} // namespace

int main()
{
	// Null entry is rejected.
	Check(!mc::ValidateJumpChainExecutable(nullptr), "null entry is rejected");

	// Terminal instruction is accepted.
	{
		Scenario sc;
		sc.page.SetTerminal(0);
		Check(mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "terminal instruction is accepted");
	}

	// Self-loop is rejected.
	{
		Scenario sc;
		static_cast<uint8_t *>(sc.page.mem)[0] = 0xEB;
		static_cast<uint8_t *>(sc.page.mem)[1] = 0xFE;
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "self-loop EB FE is rejected");
	}

	// Two-node E9 cycle is rejected.
	{
		Scenario sc;
		sc.page.WriteE9(0, sc.Base() + 16u);
		sc.page.WriteE9(16, sc.Base());
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "two-node E9 cycle is rejected");
	}

	// Chain longer than 8 hops is rejected.
	{
		Scenario sc;
		for (int i = 0; i < 9; ++i)
			sc.page.WriteE9(16u * static_cast<uint32_t>(i), sc.Base() + (i == 8 ? 256u : 16u * static_cast<uint32_t>(i + 1)));
		sc.page.SetTerminal(256);
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "chain longer than 8 hops is rejected");
	}

	// Jump to null target is rejected.
	{
		Scenario sc;
		sc.page.WriteE9(0, 0u);
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "jump to null is rejected");
	}

	// Clean two-hop chain (E9 + EB) ending in terminal is accepted.
	{
		Scenario sc;
		sc.page.WriteE9(0, sc.Base() + 32u);
		sc.page.WriteEB(32, sc.Base() + 64u);
		sc.page.SetTerminal(64);
		Check(mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "clean 2-hop chain is accepted");
	}

	// Jump into a readable but non-executable page is rejected.
	{
		Scenario sc;
		const void *data = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		std::memset(const_cast<void *>(data), 0x90, 4096);
		if (!data) { std::printf("FAIL could not allocate data page\n"); ++g_fails; return 1; }
		sc.page.WriteE9(0, reinterpret_cast<uintptr_t>(data));
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "jump into non-executable page is rejected");
		VirtualFree(const_cast<void *>(data), 0, MEM_RELEASE);
	}

	// Indirect jmp [mem32] to a low address is rejected.
	{
		Scenario sc;
		void *data = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
		if (!data) { std::printf("FAIL could not allocate indirect data page\n"); ++g_fails; return 1; }
		*static_cast<uint32_t *>(data) = 0x00000100u;
		static_cast<uint8_t *>(sc.page.mem)[0] = 0xFF;
		static_cast<uint8_t *>(sc.page.mem)[1] = 0x25;
		*reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(sc.page.mem) + 2) = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(data));
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "indirect jump to low address is rejected");
		VirtualFree(data, 0, MEM_RELEASE);
	}

	// Push+ret hop landing on terminal is accepted.
	{
		Scenario sc;
		static_cast<uint8_t *>(sc.page.mem)[0] = 0x68;
		*reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(sc.page.mem) + 1) = static_cast<uint32_t>(sc.Base() + 32u);
		static_cast<uint8_t *>(sc.page.mem)[5] = 0xC3;
		sc.page.SetTerminal(32);
		Check(mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "push+ret hop to terminal is accepted");
	}

	// Short chain hitting the hop limit while still jumping is rejected.
	{
		Scenario sc;
		sc.page.WriteEB(0, sc.Base() + 8u);
		sc.page.WriteEB(8, sc.Base() + 16u);
		sc.page.WriteEB(16, sc.Base() + 24u);
		sc.page.WriteEB(24, sc.Base() + 32u);
		sc.page.WriteEB(32, sc.Base() + 40u);
		sc.page.WriteEB(40, sc.Base() + 48u);
		sc.page.WriteEB(48, sc.Base() + 56u);
		sc.page.WriteEB(56, sc.Base() + 64u);
		sc.page.WriteE9(64, sc.Base() + 72u);
		sc.page.SetTerminal(72);
		Check(!mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "EB chain hitting the hop limit is rejected");
	}

	// Short chain terminating on hop 8 is accepted.
	{
		Scenario sc;
		sc.page.WriteEB(0, sc.Base() + 8u);
		sc.page.WriteEB(8, sc.Base() + 16u);
		sc.page.WriteEB(16, sc.Base() + 24u);
		sc.page.WriteEB(24, sc.Base() + 32u);
		sc.page.WriteEB(32, sc.Base() + 40u);
		sc.page.WriteEB(40, sc.Base() + 48u);
		sc.page.WriteEB(48, sc.Base() + 56u);
		sc.page.WriteEB(56, sc.Base() + 64u);
		sc.page.SetTerminal(64);
		Check(mc::ValidateJumpChainExecutable(reinterpret_cast<void *>(sc.Base())), "EB chain terminating on hop 8 is accepted");
	}

	if (g_fails == 0) std::printf("ALL JUMP-CHAIN CHECKS PASSED\n");
	return g_fails == 0 ? 0 : 1;
}
