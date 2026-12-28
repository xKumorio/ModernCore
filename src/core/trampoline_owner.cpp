// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "trampoline_owner.h"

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

bool ReadSlot(uintptr_t slot, uintptr_t &value)
{
	__try {
		value = *reinterpret_cast<const uintptr_t *>(slot);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

// gta_sa.exe holds the patched site itself and Windows DLLs only ever appear because a plugin called
// into them - neither is the owner we are after, and printing one of them reads as an answer.
bool IsGameOrSystem(HMODULE mod, const char *path)
{
	if (mod == GetModuleHandleA(nullptr))
		return true;
	char windows[MAX_PATH]{};
	const UINT len = GetWindowsDirectoryA(windows, MAX_PATH);
	if (!len || len >= MAX_PATH)
		return false;
	return _strnicmp(path, windows, len) == 0 && (path[len] == '\\' || path[len] == '/');
}

bool ResolvePluginModule(uintptr_t addr, char *scratch, size_t cap, HMODULE &mod, const char *&name)
{
	mod = nullptr;
	if (!addr || !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
	                                 GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                                 reinterpret_cast<LPCSTR>(addr), &mod) || !mod)
		return false;
	if (!GetModuleFileNameA(mod, scratch, static_cast<DWORD>(cap)))
		return false;
	const char *base = scratch;
	for (const char *p = scratch; *p; ++p)
		if (*p == '\\' || *p == '/')
			base = p + 1;
	if (IsGameOrSystem(mod, scratch))
		return false;
	name = base;
	return true;
}

} // namespace

bool NameTrampolineOwner(uintptr_t target, char *out, size_t cap)
{
	if (!target || !out || cap < 32)
		return false;

	uintptr_t current = target;
	for (int hop = 0; hop < kMaxHops; ++hop) {
		uint8_t bytes[kStubProbeBytes]{};
		__try {
			memcpy(bytes, reinterpret_cast<const void *>(current), sizeof(bytes));
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}

		StubBranchTarget branches[kMaxBranches]{};
		const size_t count = CollectStubBranchTargets(bytes, sizeof(bytes), current, branches, kMaxBranches);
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
			if (ResolvePluginModule(candidate, path, sizeof(path), mod, name)) {
				_snprintf_s(out, cap, _TRUNCATE, "0x%08X (called from %s+0x%X)", static_cast<unsigned>(target),
				            name, static_cast<unsigned>(candidate - reinterpret_cast<uintptr_t>(mod)));
				return true;
			}
			if (candidate && !next)
				next = candidate;
		}
		if (!next)
			return false;
		current = next;
	}
	return false;
}

} // namespace mc
