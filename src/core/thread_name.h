// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <windows.h>

namespace mc {

namespace detail {

using SetThreadDescriptionFn = HRESULT(WINAPI *)(HANDLE, PCWSTR);

inline SetThreadDescriptionFn ResolveSetThreadDescription() noexcept
{
	static INIT_ONCE s_once = INIT_ONCE_STATIC_INIT;
	static SetThreadDescriptionFn s_fn = nullptr;
	InitOnceExecuteOnce(&s_once, [](PINIT_ONCE, PVOID, PVOID *) -> BOOL {
		const wchar_t *kDlls[2] = { L"kernel32.dll", L"kernelbase.dll" };
		for (const wchar_t *dll : kDlls) {
			if (HMODULE mod = GetModuleHandleW(dll)) {
				if (auto fn = reinterpret_cast<SetThreadDescriptionFn>(
					    reinterpret_cast<void *>(GetProcAddress(mod, "SetThreadDescription")))) {
					s_fn = fn;
					break;
				}
			}
		}
		return TRUE;
	}, nullptr, nullptr);
	return s_fn;
}

} // namespace detail

// SetThreadDescription() arrived in Windows 10 1607, so it is resolved dynamically via INIT_ONCE
// (zero TLS _Init_thread_epoch dependency; header-only so standalone unit tests that include
// log.cpp / full_log.cpp / debug_cpu_profiler.cpp / d3d11_shader_prewarm.cpp link cleanly).
inline void NameThread(const char *name) noexcept
{
	const auto fn = detail::ResolveSetThreadDescription();
	if (!fn || !name || !name[0])
		return;
	wchar_t wide[64]{};
	if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64))
		return;
	fn(GetCurrentThread(), wide);
}

} // namespace mc
