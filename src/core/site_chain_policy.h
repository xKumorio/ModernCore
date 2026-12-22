// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// A site that already starts with E9 is chained onto, not overwritten: the other module keeps its hook
// and our trampoline calls through it. The three other prologue forms (EB F9 hotpatch, push+ret and
// jmp [mem32]) used to only check that the destination was executable code.
constexpr bool CanChainOntoInlineJump(uintptr_t site, uintptr_t target, bool targetIsExecutable)
{
	return target != 0u && target != site && targetIsExecutable;
}

enum class ChainVerdict
{
	kIdempotent, // the previous detour already points at our hook; nothing to do
	kChain,      // safe to chain: our trampoline calls through the previous detour
	kRefuse,     // null target, self-referential, or not executable
};

// site: first byte of the site being patched (the EB F9 entry for a hotpatch, the landing page of
// the E9 for the others). isHotpatch: the detour is EB F9 with a five-byte E9 at site - 5.
// hookAddr: our hook. isExec is injected so the decision stays testable without executable memory.
template <typename IsExec>
ChainVerdict VerdictForDetour(uintptr_t site, bool isHotpatch, uintptr_t oldTgt, uintptr_t hookAddr, IsExec isExec)
{
	if (oldTgt == hookAddr) return ChainVerdict::kIdempotent;
	if (oldTgt == 0) return ChainVerdict::kRefuse;
	const uintptr_t patchSite = isHotpatch ? site - 5u : site;
	if (oldTgt == patchSite || oldTgt == site) return ChainVerdict::kRefuse;
	if (!isExec(oldTgt)) return ChainVerdict::kRefuse;
	return ChainVerdict::kChain;
}

} // namespace mc
