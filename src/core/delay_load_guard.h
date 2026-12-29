// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <windows.h>

namespace mc {

// Pre-loads a /DELAYLOAD DLL via GetModuleHandleW / System32-first LoadLibraryExW before calling any imported entry point.
// Prevents MSVC __delayLoadHelper2 from throwing an uncaught 0xC06D007E (ERROR_MOD_NOT_FOUND) crash when
// a delay-loaded module is missing or fails to map under low 32-bit VA during device-loss recovery (#239),
// and prevents a third-party d3d11.dll wrapper in the game directory from mismatching SysWOW64\dxgi.dll (E_NOINTERFACE).
inline bool EnsureDelayLoadDll(const wchar_t *dllName, DWORD *outErr = nullptr) noexcept
{
	if (!dllName || !dllName[0]) {
		if (outErr) *outErr = ERROR_INVALID_PARAMETER;
		return false;
	}
	if (GetModuleHandleW(dllName) != nullptr) {
		if (outErr) *outErr = ERROR_SUCCESS;
		return true;
	}
	if (LoadLibraryExW(dllName, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) != nullptr) {
		if (outErr) *outErr = ERROR_SUCCESS;
		return true;
	}
	if (LoadLibraryW(dllName) != nullptr) {
		if (outErr) *outErr = ERROR_SUCCESS;
		return true;
	}
	if (outErr) *outErr = GetLastError();
	return false;
}

} // namespace mc
