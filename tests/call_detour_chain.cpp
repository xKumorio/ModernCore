// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for chaining below a foreign detour that hooked a site through a five-byte call.
#include "core/call_detour_chain.h"

#include <cstdint>
#include <cstdio>
#if defined(_WIN32)
#include <windows.h>
#endif

using namespace mc;

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

static constexpr uintptr_t kSite   = 0x004A2C40u;
static constexpr uintptr_t kResume = kSite + 5u;
static constexpr uintptr_t kHook   = 0x10001000u;
static constexpr uintptr_t kStub   = 0x03D10685u; // allocated, belongs to no module

static CallEntryFacts Facts(bool exec, bool inModule, bool stockCall = false)
{
	CallEntryFacts f;
	f.stockStartsWithCall = stockCall;
	f.targetExecutable    = exec;
	f.targetInModule      = inModule;
	return f;
}

int main()
{
	// The three sites from a live install: prologue E8 rel32 into an allocated stub, stock prologue
	// something else entirely.
	{
		const uint8_t site[5] = { 0xE8, 0x40, 0xDA, 0x86, 0x03 };
		const uintptr_t tgt = kSite + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(CallRel32FromSite(site)));
		Check(tgt == kStub, "0x004A2C40 calls 0x03D10685");
		Check(VerdictForCallEntry(kSite, tgt, kHook, Facts(true, false)) == CallEntryVerdict::kChain,
		      "an allocated executable stub is chainable");
	}
	{
		const uint8_t site[5] = { 0xE8, 0xF3, 0xC1, 0x39, 0x04 };
		const uintptr_t tgt = 0x00534030u + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(CallRel32FromSite(site)));
		Check(tgt == 0x048D0228u, "0x00534030 calls 0x048D0228");
	}
	{
		const uint8_t site[5] = { 0xE8, 0x26, 0x88, 0xDF, 0x03 };
		const uintptr_t tgt = 0x00588050u + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(CallRel32FromSite(site)));
		Check(tgt == 0x0438087Bu, "0x00588050 calls 0x0438087B");
	}

	// Nothing is chained onto a call the stock function makes itself, nor onto anything that is not
	// an allocated executable stub. Guessing here would overwrite a real callee.
	{
		Check(VerdictForCallEntry(kSite, kStub, kHook, Facts(true, false, true)) == CallEntryVerdict::kNotADetour,
		      "a stock call is not a detour");
		Check(VerdictForCallEntry(kSite, kStub, kHook, Facts(true, true)) == CallEntryVerdict::kRefuse,
		      "a call into a module is a real callee");
		Check(VerdictForCallEntry(kSite, kStub, kHook, Facts(false, false)) == CallEntryVerdict::kRefuse,
		      "a call into unreadable memory is refused");
		Check(VerdictForCallEntry(kSite, 0u, kHook, Facts(true, false)) == CallEntryVerdict::kRefuse,
		      "a null call target is refused");
		Check(VerdictForCallEntry(kSite, kSite, kHook, Facts(true, false)) == CallEntryVerdict::kRefuse,
		      "a call to the site itself is refused");
		Check(VerdictForCallEntry(kSite, kHook, kHook, Facts(true, false)) == CallEntryVerdict::kIdempotent,
		      "the call already leads to our hook");
	}

	// The x86-32 stub must push resume (site + 5) and jmp dword ptr [absSlot] so [esp] matches E8 at site.
	{
		uint8_t code[kCallDetourTrampBytes]{};
		const uintptr_t tramp = 0x10000000u;
		Check(EmitCallDetourTrampoline(code, sizeof(code), tramp, kStub, kResume), "the stub is emitted");
		Check(code[0] == 0x68 && CallDetourReadU32(code + 1) == kResume,
		      "pushes resume address so [esp] equals site + 5");
		Check(code[5] == 0xFF && code[6] == 0x25, "jumps indirectly through an absolute 32-bit slot");
		const uintptr_t slotAbs = CallDetourReadU32(code + 7);
		Check(slotAbs == tramp + kCallDetourSlotOffset, "FF 25 operand is the absolute slot address (not rel32)");
		Check(CallDetourReadU32(code + kCallDetourSlotOffset) == kStub, "the slot holds the replaced call target");
	}

	// A buffer that cannot hold the stub is left untouched so a caller can fall back to refusing.
	{
		uint8_t code[kCallDetourTrampBytes];
		for (size_t i = 0; i < sizeof(code); ++i)
			code[i] = 0xCCu;
		Check(!EmitCallDetourTrampoline(code, kCallDetourTrampBytes - 1u, 0x10000000u, kStub, kResume),
		      "a short buffer is refused");
		bool untouched = true;
		for (size_t i = 0; i < sizeof(code); ++i)
			untouched = untouched && code[i] == 0xCCu;
		Check(untouched, "and nothing was written into it");
	}

	// 32-bit immediates are the limit: an address above 4 GB cannot be embedded.
	{
		uint8_t code[kCallDetourTrampBytes]{};
		Check(!EmitCallDetourTrampoline(code, sizeof(code), 0x10000000ull, 0x1FFFFFFFFull, kResume),
		      "a 64-bit target is refused");
		Check(!EmitCallDetourTrampoline(code, sizeof(code), 0x10000000ull, kStub, 0x1FFFFFFFFull),
		      "a 64-bit resume address is refused");
		Check(!EmitCallDetourTrampoline(code, sizeof(code), 0xFFFFFFF0ull, kStub, kResume),
		      "a trampoline overflowing 32-bit address space is refused");
	}

#if defined(_WIN32) && defined(_M_IX86)
	// Execute the emitted x86-32 stub live to prove [esp] == resume and ret resumes at site + 5.
	{
		uint8_t *page = static_cast<uint8_t *>(VirtualAlloc(nullptr, 4096u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		Check(page != nullptr, "allocated executable test page");
		if (page) {
			uint32_t observedRet = 0u;
			uint8_t *tramp      = page + 0u;
			uint8_t *foreign    = page + 64u;
			uint8_t *resumeCode = page + 128u;
			const uint32_t obsAddr = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&observedRet));

			// foreign stub: mov eax, [esp]; mov [obsAddr], eax; mov eax, [esp+8]; add eax, 10; ret
			// (records [esp], adds 10 to arg0 at [esp+8] just like a prologue handler, then rets to resumeCode)
			size_t p = 0u;
			foreign[p++] = 0x8Bu; foreign[p++] = 0x04u; foreign[p++] = 0x24u; // mov eax, [esp]
			foreign[p++] = 0xA3u; CallDetourWriteU32(foreign + p, obsAddr); p += 4u; // mov [obsAddr], eax
			foreign[p++] = 0x8Bu; foreign[p++] = 0x44u; foreign[p++] = 0x24u; foreign[p++] = 0x08u; // mov eax, [esp+8]
			foreign[p++] = 0x83u; foreign[p++] = 0xC0u; foreign[p++] = 0x0Au; // add eax, 10
			foreign[p++] = 0xC3u; // ret -> pops resumeCode

			// resumeCode (simulates site + 5): add eax, 3; ret
			resumeCode[0] = 0x83u; resumeCode[1] = 0xC0u; resumeCode[2] = 0x03u; // add eax, 3
			resumeCode[3] = 0xC3u; // ret -> returns to caller

			Check(EmitCallDetourTrampoline(tramp, kCallDetourTrampBytes,
			                               reinterpret_cast<uintptr_t>(tramp),
			                               reinterpret_cast<uintptr_t>(foreign),
			                               reinterpret_cast<uintptr_t>(resumeCode)),
			      "emitted live x86-32 stub");
			DWORD oldProt = 0;
			Check(VirtualProtect(page, 4096u, PAGE_EXECUTE_READ, &oldProt) != FALSE, "W^X protect test page");
			FlushInstructionCache(GetCurrentProcess(), page, 256u);

			using TestFn = uint32_t(__cdecl *)(uint32_t);
			auto fn = reinterpret_cast<TestFn>(tramp);
			const uint32_t res = fn(29u);
			Check(observedRet == static_cast<uint32_t>(reinterpret_cast<uintptr_t>(resumeCode)),
			      "live stub saw exact site + 5 at [esp]");
			Check(res == 42u, "live stub ran foreign handler then resumed at site + 5");
			VirtualFree(page, 0u, MEM_RELEASE);
		}
	}
#endif

	if (g_fails == 0)
		std::printf("call_detour_chain: all checks passed\n");
	return g_fails == 0 ? 0 : 1;
}
