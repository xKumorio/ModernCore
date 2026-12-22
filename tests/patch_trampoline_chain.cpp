// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Drives PatchTrampoline against synthetic detours and checks the chain decision:
// refused chains must leave the foreign detour bytes exactly as they were.
#pragma comment(lib, "build/obj/moderncore_test.lib")
#include "core/patch.h"
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) { std::printf("FAIL %s\n", what); ++g_fails; }
}

namespace {

constexpr size_t kPage = 4096;

struct Page
{
	void *mem = nullptr;
	bool exec = false;
	Page(bool executable = true)
	{
		exec = executable;
		mem = VirtualAlloc(nullptr, kPage, MEM_COMMIT | MEM_RESERVE,
			 executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE);
		if (mem) memset(mem, 0x90, kPage);
	}
	~Page() { if (mem) VirtualFree(mem, 0, MEM_RELEASE); }
	uintptr_t Base() const { return reinterpret_cast<uintptr_t>(mem); }
	uint8_t *At(uint32_t offset) const { return static_cast<uint8_t *>(mem) + offset; }
};

void WriteE9(Page &p, uint32_t siteOff, uintptr_t targetAbs)
{
	int32_t rel = static_cast<int32_t>(targetAbs - (p.Base() + siteOff + 5u));
	p.At(siteOff)[0] = 0xE9;
	memcpy(p.At(siteOff) + 1, &rel, 4);
}
void WriteEBF9(Page &p, uint32_t off)
{
	p.At(off)[0] = 0xEB; p.At(off)[1] = 0xF9;
}
void WritePushRet(Page &p, uint32_t off, uintptr_t targetAbs)
{
	uint32_t abs = static_cast<uint32_t>(targetAbs);
	p.At(off)[0] = 0x68;
	memcpy(p.At(off) + 1, &abs, 4);
	p.At(off)[5] = 0xC3;
}
void WriteIndirect(Page &p, uint32_t off, uintptr_t slotAddr)
{
	uint32_t slot = static_cast<uint32_t>(slotAddr);
	p.At(off)[0] = 0xFF; p.At(off)[1] = 0x25;
	memcpy(p.At(off) + 2, &slot, 4);
}

// Refuses must leave the site's bytes exactly where they were - otherwise the
// other mod's detour gets overwritten by our trampoline chain, or worse, the
// orig call recurses into the very site we patched.
bool SiteBytes(const Page &p, uint32_t off, uint8_t *want, size_t n)
{
	return memcmp(p.At(off), want, n) == 0;
}

} // namespace

void hkTest() {}

int main()
{
	const uintptr_t hookAddr = reinterpret_cast<uintptr_t>(&hkTest);

	// E9 chain onto a working detour: accepted, bytes rewritten, orig points at the detour.
	{
		Page fn(true), detour(true);
		const uint32_t addr = fn.Base();
		WriteE9(fn, 0, detour.Base());
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(ok, "E9 chain is accepted");
		Check(reinterpret_cast<uintptr_t>(orig) == detour.Base(), "E9 chain orig points at the detour");
		Check(fn.At(0)[0] == 0xE9, "E9 chain kept the site a jump");
		Check(memcmp(fn.At(0), cur, 5) != 0, "E9 chain rewrote the site");
	}

	// E9 chain onto a target that is not executable: refused, site unchanged.
	{
		Page fn(true), data(false);
		const uint32_t addr = fn.Base();
		WriteE9(fn, 0, data.Base());
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "E9 chain to non-executable target is refused");
		Check(orig == nullptr, "E9 refusal did not install a trampoline");
		Check(SiteBytes(fn, 0, cur, 5), "E9 refusal left the site bytes untouched");
	}

	// E9 chain onto the site itself: refused, site unchanged.
	{
		Page fn(true);
		const uint32_t addr = fn.Base();
		WriteE9(fn, 0, addr);
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "E9 chain onto its own site is refused");
		Check(SiteBytes(fn, 0, cur, 5), "E9 self-refusal left the site bytes untouched");
	}

	// E9 already points at our hook: idempotent, returns true, bytes untouched.
	{
		Page fn(true);
		const uint32_t addr = fn.Base();
		WriteE9(fn, 0, hookAddr);
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(ok, "E9 chain already pointing at our hook is idempotent");
		Check(SiteBytes(fn, 0, cur, 5), "E9 idempotent case left the site bytes untouched");
	}

	// Hotpatch chain accept: EB F9 entry, E9 at addr-5 chained through our hook.
	{
		Page fn(true), detour(true);
		const uint32_t addr = fn.Base() + 5u;
		WriteE9(fn, 0, detour.Base());
		WriteEBF9(fn, 5);
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(ok, "hotpatch chain is accepted");
		Check(reinterpret_cast<uintptr_t>(orig) == detour.Base(), "hotpatch chain orig points at the detour");
		Check(fn.At(0)[0] == 0xE9, "hotpatch chain rewrote the site");
	}

	// Hotpatch refuse: detour target points at the EB F9 entry itself (circular).
	{
		Page fn(true);
		const uint32_t addr = fn.Base() + 5u;
		WriteE9(fn, 0, addr);       // detour jumps back to the EB F9 entry
		WriteEBF9(fn, 5);
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "hotpatch chain onto its own EB F9 entry is refused");
		Check(orig == nullptr, "hotpatch refusal did not install a trampoline");
		Check(SiteBytes(fn, 0, cur, 5), "hotpatch self-refusal left the site bytes untouched");
	}

	// Hotpatch refuse: detour target points at the E9 landing page (our patch site).
	{
		Page fn(true);
		const uint32_t addr = fn.Base() + 5u;
		WriteE9(fn, 0, addr - 5u);  // detour jumps into the site we are about to write
		WriteEBF9(fn, 5);
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "hotpatch chain onto its patch site is refused");
		Check(SiteBytes(fn, 0, cur, 5), "hotpatch patch-site refusal left the site bytes untouched");
	}

	// Hotpatch refuse: detour target not executable.
	{
		Page fn(true), data(false);
		const uint32_t addr = fn.Base() + 5u;
		WriteE9(fn, 0, data.Base());
		WriteEBF9(fn, 5);
		uint8_t cur[5]{};
		memcpy(cur, fn.At(0), 5);
		uint8_t prologue[5]{};
		memcpy(prologue, fn.At(5), 5);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 5, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "hotpatch chain to non-executable target is refused");
		Check(SiteBytes(fn, 0, cur, 5), "hotpatch data-refusal left the site bytes untouched");
		Check(SiteBytes(fn, 5, prologue, 5), "hotpatch data-refusal left the EB F9 intact");
	}

	// Push+ret accept: 68 <target> C3 chains through our hook.
	{
		Page fn(true), detour(true);
		const uint32_t addr = fn.Base();
		WritePushRet(fn, 0, detour.Base());
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(ok, "push+ret chain is accepted");
		Check(reinterpret_cast<uintptr_t>(orig) == detour.Base(), "push+ret chain orig points at the detour");
		Check(fn.At(0)[0] == 0xE9, "push+ret chain rewrote the site");
	}

	// Push+ret refuse: target is the site itself (circular).
	{
		Page fn(true);
		const uint32_t addr = fn.Base();
		WritePushRet(fn, 0, addr);
		uint8_t cur[6]{};
		memcpy(cur, fn.At(0), 6);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "push+ret chain onto its own site is refused");
		Check(SiteBytes(fn, 0, cur, 6), "push+ret self-refusal left the site bytes untouched");
	}

	// Push+ret refuse: target not executable.
	{
		Page fn(true), data(false);
		const uint32_t addr = fn.Base();
		WritePushRet(fn, 0, data.Base());
		uint8_t cur[6]{};
		memcpy(cur, fn.At(0), 6);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "push+ret chain to non-executable target is refused");
		Check(orig == nullptr, "push+ret refusal did not install a trampoline");
		Check(SiteBytes(fn, 0, cur, 6), "push+ret refusal left the site bytes untouched");
	}

	// Indirect chain accept: FF 25 [slot] chains through our hook.
	{
		Page fn(true), detour(true), slot(false);
		const uint32_t addr = fn.Base();
		WriteIndirect(fn, 0, slot.Base());
		*reinterpret_cast<uint32_t *>(slot.mem) = detour.Base();
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(ok, "indirect chain is accepted");
		Check(reinterpret_cast<uintptr_t>(orig) == detour.Base(), "indirect chain orig points at the detour");
		Check(fn.At(0)[0] == 0xE9, "indirect chain rewrote the site");
	}

	// Indirect refuse: target is the site itself (circular).
	{
		Page fn(true), slot(false);
		const uint32_t addr = fn.Base();
		WriteIndirect(fn, 0, slot.Base());
		*reinterpret_cast<uint32_t *>(slot.mem) = addr;
		uint8_t cur[6]{};
		memcpy(cur, fn.At(0), 6);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "indirect chain onto its own site is refused");
		Check(SiteBytes(fn, 0, cur, 6), "indirect self-refusal left the site bytes untouched");
	}

	// Indirect refuse: target not executable.
	{
		Page fn(true), data(false), slot(false);
		const uint32_t addr = fn.Base();
		WriteIndirect(fn, 0, slot.Base());
		*reinterpret_cast<uint32_t *>(slot.mem) = data.Base();
		uint8_t cur[6]{};
		memcpy(cur, fn.At(0), 6);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "indirect chain to non-executable target is refused");
		Check(orig == nullptr, "indirect refusal did not install a trampoline");
		Check(SiteBytes(fn, 0, cur, 6), "indirect refusal left the site bytes untouched");
	}

	// Indirect refuse: slot unreadable.
	{
		Page fn(true);
		const uint32_t addr = fn.Base();
		WriteIndirect(fn, 0, 0xDE000F00ull); // sentinel address, unmapped
		uint8_t cur[6]{};
		memcpy(cur, fn.At(0), 6);
		void *orig = nullptr;
		const bool ok = mc::PatchTrampoline(addr, 6, nullptr, reinterpret_cast<void *>(&hkTest), &orig);
		Check(!ok, "indirect chain with unreadable slot is refused");
		Check(orig == nullptr, "indirect unreadable-slot refusal did not install a trampoline");
		Check(SiteBytes(fn, 0, cur, 6), "indirect unreadable-slot refusal left the site bytes untouched");
	}

	if (g_fails == 0) std::printf("ALL CHAIN CHECKS PASSED\n");
	return g_fails == 0 ? 0 : 1;
}
