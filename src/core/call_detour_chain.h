// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc {

// A foreign detour does not have to enter through a jump. Some hook libraries hold the site's first
// five bytes as a call to an allocated stub that runs their handler and then continues at site + 5,
// and PatchTrampoline used to read that as an unrecognised prologue and drop the feature: a live
// install lost the FxPrimBP empty-emitter skip (CPU opt), FxParentLifetime and the radar blips HUD
// capture to exactly this shape. The shape is chainable - our own E9 takes the site and the stub
// below replays the call the other module placed, so it keeps running as before.
enum class CallEntryVerdict
{
	kNotADetour, // the stock function starts with a call as well; the normal prologue path owns it
	kIdempotent, // the call already leads to our hook
	kChain,      // a foreign call-form detour: replay its call, then resume after it
	kRefuse,     // not a stub this code can replay safely
};

struct CallEntryFacts
{
	bool stockStartsWithCall = false; // the prologue we asked for also begins with E8
	bool targetExecutable    = false;
	bool targetInModule      = false; // a call into a loaded image is a real callee, not an allocated stub
};

constexpr CallEntryVerdict VerdictForCallEntry(uintptr_t site, uintptr_t callTgt, uintptr_t hookAddr,
                                              const CallEntryFacts &facts)
{
	if (facts.stockStartsWithCall) return CallEntryVerdict::kNotADetour;
	if (callTgt == 0u || callTgt == site) return CallEntryVerdict::kRefuse;
	if (callTgt == hookAddr) return CallEntryVerdict::kIdempotent;
	if (!facts.targetExecutable || facts.targetInModule) return CallEntryVerdict::kRefuse;
	return CallEntryVerdict::kChain;
}

// Layout of the x86-32 stub:
//   push resume                         (68 imm32)      - places site + 5 on [esp], identical to E8 at site
//   jmp  dword ptr [tramp + slotOffset] (FF 25 abs32)   - branches directly to callTgt through the slot
// This clobbers no register, needs no +-2 GB placement, preserves the exact [esp] return address for
// call-hook dispatchers that inspect or pop it, and returns to site + 5 when the foreign stub executes ret.
inline constexpr size_t kCallDetourTrampBytes = 24u;
inline constexpr size_t kCallDetourSlotOffset = 16u;

inline void CallDetourWriteU32(uint8_t *dst, uint32_t v)
{
	dst[0] = static_cast<uint8_t>(v);
	dst[1] = static_cast<uint8_t>(v >> 8);
	dst[2] = static_cast<uint8_t>(v >> 16);
	dst[3] = static_cast<uint8_t>(v >> 24);
}

inline uint32_t CallDetourReadU32(const uint8_t *src)
{
	return static_cast<uint32_t>(src[0]) | (static_cast<uint32_t>(src[1]) << 8) |
	       (static_cast<uint32_t>(src[2]) << 16) | (static_cast<uint32_t>(src[3]) << 24);
}

// Returns false when the buffer is too small or an address does not fit a 32-bit immediate; the
// caller then leaves the site alone rather than installing a half-built stub.
inline bool EmitCallDetourTrampoline(uint8_t *out, size_t cap, uint64_t trampAddr, uint64_t callTgt,
                                     uint64_t resume)
{
	if (!out || cap < kCallDetourTrampBytes)
		return false;
	if (trampAddr > 0xFFFFFFFFull - kCallDetourTrampBytes || callTgt > 0xFFFFFFFFull || resume > 0xFFFFFFFFull)
		return false;
	for (size_t i = 0; i < kCallDetourTrampBytes; ++i)
		out[i] = static_cast<uint8_t>(0x90u);
	const uint32_t slotAbs = static_cast<uint32_t>(trampAddr + kCallDetourSlotOffset);
	out[0] = static_cast<uint8_t>(0x68u); // push imm32 (resume = site + 5)
	CallDetourWriteU32(out + 1, static_cast<uint32_t>(resume));
	out[5] = static_cast<uint8_t>(0xFFu); // jmp dword ptr [abs32]
	out[6] = static_cast<uint8_t>(0x25u);
	CallDetourWriteU32(out + 7, slotAbs);
	CallDetourWriteU32(out + kCallDetourSlotOffset, static_cast<uint32_t>(callTgt));
	return true;
}

// The displacement of a five-byte E8 call, so the verdict above can be reached from raw site bytes.
inline int32_t CallRel32FromSite(const uint8_t *siteBytes)
{
	return static_cast<int32_t>(CallDetourReadU32(siteBytes + 1));
}

} // namespace mc
