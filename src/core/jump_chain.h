// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

// Pure logic for walking a 32-bit jump chain one instruction at a time.
// Memory access is injected as predicates so this compiles on any host
// (the Windows implementation calls into patch.cpp's VirtualQuery-based
// predicates). No Windows headers are used here.

#include <stdint.h>

namespace mc::jump_chain {

struct Result {
	bool     valid    = false;
	uintptr_t badAddr = 0;
};

// Walks the chain starting at entry. Returns valid=true when the walk ends at
// a non-jump instruction within maxHops jumps. Returns valid=false with badAddr
// naming the offending address when the chain is null, loops, crosses the hop
// limit while still jumping, or jumps to a null/unreadable/non-executable
// target.
template <typename IsExec, typename IsReadable, typename ReadByte>
Result ValidateJumpChainExecutable(uintptr_t entry, IsExec isExec, IsReadable isReadable, ReadByte readByte, int maxHops = 8)
{
	if (entry == 0)
		return { false, 0 };

	uintptr_t visited[8]{};
	int visitedCount = 0;
	uintptr_t cur = entry;
	int jumps = 0;

	for (;;) {
		if (cur == 0)
			return { false, 0 };
		if (!isExec(cur) || !isReadable(cur, 6))
			return { false, cur };

		bool repeat = false;
		for (int i = 0; i < visitedCount; ++i)
			if (visited[i] == cur) { repeat = true; break; }
		if (repeat)
			return { false, cur };
		if (visitedCount < 8)
			visited[visitedCount++] = cur;

		const uint8_t b0 = readByte(cur);
		uintptr_t next = 0;
		bool jumped = false;
		if (b0 == 0xEB) {
			const int8_t rel = static_cast<int8_t>(readByte(cur + 1));
			next = static_cast<uintptr_t>(static_cast<intptr_t>(cur + 2) + rel);
			jumped = true;
		} else if (b0 == 0xE9) {
			const int32_t rel = static_cast<int32_t>(readByte(cur + 1)) |
				(static_cast<int32_t>(readByte(cur + 2)) << 8) |
				(static_cast<int32_t>(readByte(cur + 3)) << 16) |
				(static_cast<int32_t>(readByte(cur + 4)) << 24);
			next = static_cast<uintptr_t>(static_cast<intptr_t>(cur + 5) + rel);
			jumped = true;
		} else if (b0 == 0xFF && readByte(cur + 1) == 0x25) {
			const uint32_t ptr = static_cast<uint32_t>(readByte(cur + 2)) |
				(static_cast<uint32_t>(readByte(cur + 3)) << 8) |
				(static_cast<uint32_t>(readByte(cur + 4)) << 16) |
				(static_cast<uint32_t>(readByte(cur + 5)) << 24);
			if (!isReadable(ptr, 4))
				return { false, ptr };
			next = static_cast<uint32_t>(readByte(ptr)) |
				(static_cast<uint32_t>(readByte(ptr + 1)) << 8) |
				(static_cast<uint32_t>(readByte(ptr + 2)) << 16) |
				(static_cast<uint32_t>(readByte(ptr + 3)) << 24);
			jumped = true;
		} else if (b0 == 0x68 && readByte(cur + 5) == 0xC3) {
			next = static_cast<uint32_t>(readByte(cur + 1)) |
				(static_cast<uint32_t>(readByte(cur + 2)) << 8) |
				(static_cast<uint32_t>(readByte(cur + 3)) << 16) |
				(static_cast<uint32_t>(readByte(cur + 4)) << 24);
			jumped = true;
		}

		if (!jumped)
			return { true, 0 };

		++jumps;
		if (jumps > maxHops)
			return { false, cur };
		cur = next;
	}
}

} // namespace mc::jump_chain
