// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "caller_scan.h"

#include <intrin.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

namespace mc {

namespace {

bool IsPrecededByX86Call(uintptr_t cand, uintptr_t regionBase)
{
	if (cand < regionBase + 7u) return false;
	const auto *p = reinterpret_cast<const uint8_t *>(cand);
	if (p[-5] == 0xE8u) {
		int32_t rel = 0;
		memcpy(&rel, p - 4, sizeof(rel));
		const uintptr_t tgt = cand + static_cast<uintptr_t>(rel);
		if (tgt >= 0x10000u && tgt < 0x7FFF0000u) return true;
	}
	if (p[-2] == 0xFFu && ((p[-1] & 0xF8u) == 0xD0u || ((p[-1] & 0xF8u) == 0x10u && (p[-1] & 7u) != 4u && (p[-1] & 7u) != 5u)))
		return true;
	if (p[-3] == 0xFFu && (p[-2] == 0x14u || ((p[-2] & 0xF8u) == 0x50u && (p[-2] & 7u) != 4u)))
		return true;
	if (p[-4] == 0xFFu && p[-3] == 0x54u) return true;
	if (p[-6] == 0xFFu && (p[-5] == 0x15u || ((p[-5] & 0xF8u) == 0x90u && (p[-5] & 7u) != 4u)))
		return true;
	return (p[-7] == 0xFFu && p[-6] == 0x94u);
}

} // namespace

void FormatExternalCaller(char *out, size_t cap, const void *stackFrom)
{
	if (!out || cap == 0) return;
	out[0] = '\0';
	HMODULE selfMod = nullptr;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                   reinterpret_cast<LPCSTR>(&FormatExternalCaller), &selfMod);
	const auto *sp = static_cast<const uintptr_t *>(stackFrom ? stackFrom : _AddressOfReturnAddress());
	const uintptr_t stackBase = __readfsdword(0x04u);
	uintptr_t cachedBase = 0, cachedEnd = 0; DWORD cachedProt = 0;
	size_t pos = 0; int found = 0;
	for (size_t i = 0; i < 160u && found < 4; ++i) {
		const uintptr_t slotAddr = reinterpret_cast<uintptr_t>(sp + i);
		if (stackBase != 0 && slotAddr + sizeof(uintptr_t) > stackBase) break;
		const uintptr_t cand = sp[i];
		if (cand < 0x10000u) continue;
		HMODULE hm = nullptr;
		if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		                        reinterpret_cast<LPCSTR>(cand), &hm) || !hm || hm == selfMod) continue;
		if (cand < cachedBase || cand >= cachedEnd) {
			MEMORY_BASIC_INFORMATION mbi{};
			if (!VirtualQuery(reinterpret_cast<LPCVOID>(cand), &mbi, sizeof(mbi))) continue;
			cachedBase = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
			cachedEnd  = cachedBase + mbi.RegionSize;
			cachedProt = mbi.Protect & 0xFFu;
		}
		if (cachedProt != PAGE_EXECUTE_READ && cachedProt != PAGE_EXECUTE_READWRITE && cachedProt != PAGE_EXECUTE_WRITECOPY) continue;
		if (!IsPrecededByX86Call(cand, cachedBase)) continue;
		char modPath[MAX_PATH] = {}; GetModuleFileNameA(hm, modPath, MAX_PATH);
		const char *base = strrchr(modPath, '\\'); base = base ? (base + 1) : modPath;
		if (_stricmp(base, "ntdll.dll") == 0 || _stricmp(base, "kernel32.dll") == 0 ||
		    _stricmp(base, "kernelbase.dll") == 0 || _stricmp(base, "user32.dll") == 0 ||
		    _stricmp(base, "win32u.dll") == 0 || _stricmp(base, "gdi32.dll") == 0 ||
		    _stricmp(base, "gdi32full.dll") == 0 || _stricmp(base, "ucrtbase.dll") == 0) continue;
		const int n = _snprintf_s(out + pos, cap - pos, _TRUNCATE, "%s%s+0x%X", found ? " <- " : "", base, static_cast<unsigned>(cand - reinterpret_cast<uintptr_t>(hm)));
		if (n > 0) pos += static_cast<size_t>(n);
		++found;
	}
	if (found == 0) _snprintf_s(out, cap, _TRUNCATE, "unknown");
}

} // namespace mc
