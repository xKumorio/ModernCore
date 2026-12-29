// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace mc {

// One outgoing branch a hook stub can encode. `indirect` means `value` is the address of a slot that
// holds the real destination (FF 15 / FF 25), so the caller has to read memory before resolving it.
struct StubBranchTarget {
	uintptr_t value;
	bool      indirect;
};

// An allocated stub lives outside every module, so nothing in the process points at it in a way
// GetModuleHandleEx understands - what it does have is a branch *out* into the module that owns it.
// MinHook jumps through a slot, kthook jumps by rel32, some packers push the address and return, some
// move it into a register first. Collect those shapes in order; the caller resolves each one and
// keeps the first that lands in a plugin. Pure byte work: a host test feeds it a synthetic stub.
inline size_t CollectStubBranchTargets(const uint8_t *code, size_t size, uintptr_t stubAddr,
                                       StubBranchTarget *out, size_t cap)
{
	if (!code || !out || !cap)
		return 0;
	uintptr_t regImm[8]{};
	bool regKnown[8]{};
	size_t found = 0;
	size_t i = 0;
	while (i < size && found < cap) {
		const uint8_t op = code[i];
		if (op == 0xE8u || op == 0xE9u) {
			if (i + 5 > size)
				break;
			int32_t rel = 0;
			memcpy(&rel, code + i + 1, sizeof(rel));
			out[found++] = { stubAddr + i + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(rel)), false };
			i += 5;
			continue;
		}
		if (op == 0xFFu && i + 6 <= size && (code[i + 1] == 0x15u || code[i + 1] == 0x25u)) {
			uint32_t slot = 0;
			memcpy(&slot, code + i + 2, sizeof(slot));
			out[found++] = { static_cast<uintptr_t>(slot), true };
			i += 6;
			continue;
		}
		if (op == 0x68u && i + 6 <= size && code[i + 5] == 0xC3u) {
			uint32_t value = 0;
			memcpy(&value, code + i + 1, sizeof(value));
			out[found++] = { static_cast<uintptr_t>(value), false };
			i += 6;
			continue;
		}
		if (op >= 0xB8u && op <= 0xBFu && i + 5 <= size) {
			uint32_t value = 0;
			memcpy(&value, code + i + 1, sizeof(value));
			regImm[op - 0xB8u] = static_cast<uintptr_t>(value);
			regKnown[op - 0xB8u] = true;
			i += 5;
			continue;
		}
		if (op == 0xFFu && i + 2 <= size &&
		    ((code[i + 1] >= 0xD0u && code[i + 1] <= 0xD7u) ||
		     (code[i + 1] >= 0xE0u && code[i + 1] <= 0xE7u))) {
			const uint8_t reg = static_cast<uint8_t>(code[i + 1] & 0x07u);
			if (regKnown[reg]) {
				out[found++] = { regImm[reg], false };
				i += 2;
				continue;
			}
		}
		++i;
	}
	return found;
}

} // namespace mc
