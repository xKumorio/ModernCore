// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "trampoline_owner.h"

#include "log.h"
#include "stub_branch.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>

namespace mc {

namespace {

constexpr size_t kStubProbeBytes = 256;
// MinHook jumps into the plugin, some packers jump to a second stub first. Two hops cover both
// without letting a pathological chain walk the process.
constexpr int kMaxHops = 2;
constexpr size_t kMaxBranches = 8;

size_t ReadableSpanFrom(uintptr_t addr, size_t maxBytes)
{
	if (addr < 0x10000u || !maxBytes)
		return 0;
	MEMORY_BASIC_INFORMATION mbi{};
	if (!VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)))
		return 0;
	if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
		return 0;
	const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
	if (regionEnd <= addr)
		return 0;
	const size_t avail = static_cast<size_t>(regionEnd - addr);
	return avail < maxBytes ? avail : maxBytes;
}

size_t ReadStubBytesSeh(uintptr_t addr, uint8_t *dst, size_t len)
{
	__try {
		memcpy(dst, reinterpret_cast<const void *>(addr), len);
		return len;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return 0;
	}
}

size_t ReadStubBytes(uintptr_t addr, uint8_t *dst, size_t maxBytes)
{
	const size_t len = ReadableSpanFrom(addr, maxBytes);
	if (!len)
		return 0;
	ScopedSehProbe probe;
	return ReadStubBytesSeh(addr, dst, len);
}

bool ReadSlotSeh(uintptr_t slot, uintptr_t &value)
{
	__try {
		value = *reinterpret_cast<const uintptr_t *>(slot);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool ReadSlot(uintptr_t slot, uintptr_t &value)
{
	if (ReadableSpanFrom(slot, sizeof(uintptr_t)) < sizeof(uintptr_t))
		return false;
	ScopedSehProbe probe;
	return ReadSlotSeh(slot, value);
}

HMODULE SelfModule()
{
	HMODULE self = nullptr;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
	                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                   reinterpret_cast<LPCSTR>(&SelfModule), &self);
	return self;
}

// gta_sa.exe holds the patched site itself, ModernCore is our own DLL, and Windows DLLs only appear
// because a stub called a system helper - none of them is the owning third-party plugin.
bool IsGameSelfOrSystem(HMODULE mod, const char *path)
{
	if (mod == GetModuleHandleA(nullptr) || mod == SelfModule())
		return true;
	char windows[MAX_PATH]{};
	const UINT len = GetWindowsDirectoryA(windows, MAX_PATH);
	if (!len || len >= MAX_PATH)
		return false;
	return _strnicmp(path, windows, len) == 0 && (path[len] == '\\' || path[len] == '/');
}

enum class ModuleLookup : uint8_t {
	kUnbacked, // Allocated stub / heap / JIT: not inside any loaded PE image.
	kIgnored,  // gta_sa.exe, ModernCore itself, or a Windows system DLL.
	kPlugin,   // Third-party plugin module (e.g. MoonLoader.asi, core.asi, samp.dll).
};

ModuleLookup ResolveModuleKind(uintptr_t addr, char *scratch, size_t cap, HMODULE &mod, const char *&name)
{
	mod = nullptr;
	name = nullptr;
	if (!addr || !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
	                                 GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                                 reinterpret_cast<LPCSTR>(addr), &mod) || !mod)
		return ModuleLookup::kUnbacked;
	if (!GetModuleFileNameA(mod, scratch, static_cast<DWORD>(cap)))
		return ModuleLookup::kIgnored;
	const char *base = scratch;
	for (const char *p = scratch; *p; ++p)
		if (*p == '\\' || *p == '/')
			base = p + 1;
	if (IsGameSelfOrSystem(mod, scratch))
		return ModuleLookup::kIgnored;
	name = base;
	return ModuleLookup::kPlugin;
}

} // namespace

bool NameTrampolineOwner(uintptr_t target, char *out, size_t cap)
{
	if (!target || !out || cap < 32)
		return false;

	uintptr_t current = target;
	for (int hop = 0; hop < kMaxHops; ++hop) {
		uint8_t bytes[kStubProbeBytes]{};
		const size_t readLen = ReadStubBytes(current, bytes, sizeof(bytes));
		if (!readLen)
			return false;

		StubBranchTarget branches[kMaxBranches]{};
		const size_t count = CollectStubBranchTargets(bytes, readLen, current, branches, kMaxBranches);
		if (!count)
			return false;

		uintptr_t next = 0;
		for (size_t i = 0; i < count; ++i) {
			uintptr_t candidate = branches[i].value;
			if (branches[i].indirect && !ReadSlot(candidate, candidate))
				continue;
			char path[MAX_PATH]{};
			HMODULE mod = nullptr;
			const char *name = nullptr;
			const ModuleLookup kind = ResolveModuleKind(candidate, path, sizeof(path), mod, name);
			if (kind == ModuleLookup::kPlugin && name) {
				_snprintf_s(out, cap, _TRUNCATE, "0x%08X (via %s+0x%X)", static_cast<unsigned>(target),
				            name, static_cast<unsigned>(candidate - reinterpret_cast<uintptr_t>(mod)));
				return true;
			}
			// Only follow a second hop into another unbacked stub (never back into gta_sa.exe or Windows DLLs).
			if (kind == ModuleLookup::kUnbacked && candidate >= 0x10000u && candidate != current && !next)
				next = candidate;
		}
		if (!next)
			return false;
		current = next;
	}
	return false;
}

} // namespace mc
