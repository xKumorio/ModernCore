// ModernCore by Softik Inquisitor (https://github.com/xKumorio/ModernCore), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace mc::sim {

// core.asi draws a text (number plates, signs) into its 512x512 target, then moves it to the final texture by hand:
//   if (drawn) { s = RwRasterLock(target, 0, READ); d = RwRasterLock(raster /* edi */, 0, WRITE); copy rows; unlock }
//   return drawn;
// '?' is an address operand. Everything else has to match, so a changed function is left alone.
struct TextCopyVariant {
	const char *signature;
	size_t      readRel;  // offset of the operand of the call that locks the target for reading
	size_t      writeRel; // offset of the operand of the call that locks the final texture
	size_t      done;     // offset of the common exit
};
inline constexpr TextCopyVariant kTextCopyVariants[] = {
	// Up to the client of 26 December 2026. The result is expected in al.
	{ "84 C0 0F 84 B1 00 00 00 6A 02 6A 00 FF 35 ? ? ? ? E8 ? ? ? ? 6A 01 6A 00 57 89 45 C4 E8 ? ? ? ? 8B 4D C4 83 "
	  "C4 18 8B D8 85 C9 74 52 85 DB 74 61 8B 15 ? ? ? ? 8B 52 18 3B 57 18 0F 4D 57 18 33 F6 89 55 B8 39 77 10 7E "
	  "38 66 0F 1F 44 00 00 A1 ? ? ? ? 52 8B 40 18 0F AF C6 03 C1 50 8B 47 18 0F AF C6 03 C3 50 E8 ? ? ? ? 8B 4D C4 "
	  "46 8B 55 B8 83 C4 0C 3B 77 10 7C D4 EB 04 85 DB 74 1D 57 E8 ? ? ? ? 83 C4 04 83 7D C4 00 74 0E FF 35 ? ? ? ? "
	  "E8 ? ? ? ? 83 C4 04 8A 45 CB 5F 5E 5B 8B 4D FC 33 CD E8 ? ? ? ? 8B E5 5D C3 32 C0 8B 4D FC 5F 5E 33 CD 5B E8 "
	  "? ? ? ? 8B E5 5D C3",
	  19u, 32u, 185u },
	// The client of 27 December 2026. ebx is 0, the exit takes the result from the stack: mov al, [esp + 13h].
	{ "38 5C 24 13 0F 84 85 00 00 00 6A 02 53 FF 35 ? ? ? ? E8 ? ? ? ? 6A 01 53 57 8B E8 E8 ? ? ? ? 83 C4 18 8B F0 "
	  "85 ED 74 48 85 F6 74 53 A1 ? ? ? ? 8B 48 18 3B 4F 18 0F 4D 4F 18 89 4C 24 1C 39 5F 10 7E 30 8B 40 18 0F AF C3 "
	  "51 03 C5 50 8B 47 18 0F AF C3 03 C6 50 E8 ? ? ? ? 83 C4 0C 43 3B 5F 10 7D 0F A1 ? ? ? ? 8B 4C 24 1C EB D4 85 "
	  "F6 74 17 57 E8 ? ? ? ? 59 85 ED 74 0C FF 35 ? ? ? ? E8 ? ? ? ? 59 8A 44 24 13 EB 02 32 C0 8B 4C 24 54 5F 5E "
	  "5D 5B 33 CC E8 ? ? ? ? 83 C4 48 C3",
	  20u, 31u, 143u },
};

struct TextCopySite {
	size_t readReturn = 0u; // offset just after the call that locks the target for reading
	size_t lockCall   = 0u; // offset of that call
	size_t done       = 0u; // offset of the common exit
};

// Offsets of the only match, or readReturn == 0 when there is none or more than one.
inline TextCopySite FindTextCopySite(const uint8_t *code, size_t size)
{
	constexpr size_t kMax = 256u;
	const auto hex = [](char c) { return c <= '9' ? c - '0' : c - 'A' + 10; };
	TextCopySite site;
	if (!code) return site;
	for (const TextCopyVariant &v : kTextCopyVariants) {
		int16_t sig[kMax]{};
		size_t  len = 0u;
		for (const char *p = v.signature; *p && len < kMax;) {
			if (*p == ' ') { ++p; continue; }
			if (*p == '?') { sig[len++] = -1; ++p; continue; }
			sig[len++] = static_cast<int16_t>(hex(p[0]) * 16 + hex(p[1]));
			p += 2;
		}
		for (size_t i = 0; i + len <= size; ++i) {
			if (code[i] != static_cast<uint8_t>(sig[0]) || code[i + 1] != static_cast<uint8_t>(sig[1])) continue;
			size_t k = 2u;
			while (k < len && (sig[k] < 0 || code[i + k] == static_cast<uint8_t>(sig[k]))) ++k;
			if (k != len) continue;
			uint32_t readRel = 0, writeRel = 0;
			memcpy(&readRel, code + i + v.readRel, 4);
			memcpy(&writeRel, code + i + v.writeRel, 4);
			// Both calls have to reach the same function.
			if (static_cast<uint32_t>(v.readRel) + readRel != static_cast<uint32_t>(v.writeRel) + writeRel) continue;
			if (site.readReturn != 0u) return {};
			site.lockCall   = i + v.readRel - 1u;
			site.readReturn = i + v.readRel + 4u;
			site.done       = i + v.done;
		}
	}
	return site;
}

// The client reaches RwRasterLock through a stub: mov eax, RwRasterLock; jmp eax, with or without a frame around it.
inline bool IsRasterLockStub(const uint8_t *fn, size_t size)
{
	constexpr uint8_t kFramed[] = { 0x55, 0x8B, 0xEC, 0xB8, 0xD0, 0xB2, 0x7F, 0x00, 0x5D, 0xFF, 0xE0 };
	constexpr uint8_t kPlain[]  = { 0xB8, 0xD0, 0xB2, 0x7F, 0x00, 0xFF, 0xE0 };
	return (size >= sizeof(kFramed) && memcmp(fn, kFramed, sizeof(kFramed)) == 0) ||
	       (size >= sizeof(kPlain) && memcmp(fn, kPlain, sizeof(kPlain)) == 0);
}

} // namespace mc::sim
