// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/stub_branch.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using mc::CollectStubBranchTargets;
using mc::StubBranchTarget;

static int failures;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; std::printf("FAIL %s\n", message); }
}

static void PutRel32(uint8_t *code, size_t at, uint8_t opcode, uintptr_t from, uintptr_t to)
{
	code[at] = opcode;
	const int32_t rel = static_cast<int32_t>(static_cast<intptr_t>(to) - static_cast<intptr_t>(from + 5u));
	std::memcpy(code + at + 1, &rel, sizeof(rel));
}

// Immediates in a stub are 32-bit pointers. CI builds x86, where this is the identity; a 64-bit host
// truncates, which is exactly what the decoder hands back, so the expectations go through here.
static uintptr_t Imm32Ptr(uintptr_t value)
{
	return static_cast<uintptr_t>(static_cast<uint32_t>(value));
}

static void PutImm32(uint8_t *code, size_t at, uint32_t value)
{
	std::memcpy(code + at, &value, sizeof(value));
}

int main()
{
	alignas(16) uint8_t stub[64] = {};
	const uintptr_t base = reinterpret_cast<uintptr_t>(stub);
	const uintptr_t pluginFn = base + 0x8000;   // stands in for a function inside a plugin module
	StubBranchTarget out[8]{};

	// MinHook: jmp dword ptr [slot], the slot holds the destination.
	std::memset(stub, 0x90, sizeof(stub));
	stub[0] = 0xFF; stub[1] = 0x25;
	PutImm32(stub, 2, static_cast<uint32_t>(base + 0x30));
	size_t count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count >= 1, "FF 25 must be reported");
	Check(count >= 1 && out[0].indirect && out[0].value == Imm32Ptr(base + 0x30),
	      "FF 25 must report the slot, marked indirect");

	// kthook / relays: jmp rel32.
	std::memset(stub, 0x90, sizeof(stub));
	PutRel32(stub, 0, 0xE9, base, pluginFn);
	count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count >= 1 && !out[0].indirect && out[0].value == pluginFn, "E9 rel32 must resolve to its target");

	// push imm32 / ret: the address travels on the stack.
	std::memset(stub, 0x90, sizeof(stub));
	stub[0] = 0x68;
	PutImm32(stub, 1, static_cast<uint32_t>(pluginFn));
	stub[5] = 0xC3;
	count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count >= 1 && out[0].value == Imm32Ptr(pluginFn), "push imm32; ret must resolve to the pushed address");

	// mov eax, imm32 / call eax: the destination is in a register by the time it is used.
	std::memset(stub, 0x90, sizeof(stub));
	stub[0] = 0xB8;
	PutImm32(stub, 1, static_cast<uint32_t>(pluginFn));
	stub[5] = 0xFF; stub[6] = 0xD0;
	count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count >= 1 && out[0].value == Imm32Ptr(pluginFn), "mov reg, imm32; call reg must resolve to the immediate");

	// mov edx, imm32 / jmp edx (FF E2) must resolve, while FF D8..DF (call far) must be ignored.
	std::memset(stub, 0x90, sizeof(stub));
	stub[0] = 0xBA;
	PutImm32(stub, 1, static_cast<uint32_t>(pluginFn));
	stub[5] = 0xFF; stub[6] = 0xDA; // invalid/far-call ModRM, must not match
	stub[7] = 0xFF; stub[8] = 0xE2; // jmp edx
	count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count == 1 && out[0].value == Imm32Ptr(pluginFn),
	      "mov edx, imm32; jmp edx must match once and skip FF D8..DF");

	// Short 16-byte slice (e.g. trampoline near the end of a 4 KB page) still decodes cleanly.
	std::memset(stub, 0x90, sizeof(stub));
	PutRel32(stub, 2, 0xE9, base + 2, pluginFn);
	count = CollectStubBranchTargets(stub, 16, base, out, 8);
	Check(count == 1 && out[0].value == pluginFn, "short 16-byte page-tail stub must still decode");

	// A stub that jumps home first and into the plugin second: both are reported, in order, so the
	// caller can skip the game image and keep looking.
	std::memset(stub, 0x90, sizeof(stub));
	PutRel32(stub, 0, 0xE9, base, base + 0x1000);
	PutRel32(stub, 8, 0xE8, base + 8, pluginFn);
	count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count == 2 && out[0].value == base + 0x1000 && out[1].value == pluginFn,
	      "every outgoing branch must be reported in order");

	// Garbage and truncation must not walk off the buffer.
	std::memset(stub, 0x00, sizeof(stub));
	count = CollectStubBranchTargets(stub, sizeof(stub), base, out, 8);
	Check(count == 0, "zeroed bytes contain no branch");
	Check(CollectStubBranchTargets(nullptr, 64, base, out, 8) == 0, "null code has no branch");
	Check(CollectStubBranchTargets(stub, 3, base, out, 8) == 0, "a truncated stub has no branch");
	Check(CollectStubBranchTargets(stub, sizeof(stub), base, nullptr, 8) == 0, "null output has no branch");

	if (!failures) std::puts("PASS: stub branches carry the owner's address");
	return failures ? 1 : 0;
}
