// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "thread_name.h"

#include <windows.h>

namespace mc {

namespace {

using SetThreadDescriptionFn = HRESULT(WINAPI *)(HANDLE, PCWSTR);

SetThreadDescriptionFn ResolveSetThreadDescription()
{
	static SetThreadDescriptionFn fn = [] {
		HMODULE kernel = GetModuleHandleA("kernel32.dll");
		return kernel ? reinterpret_cast<SetThreadDescriptionFn>(GetProcAddress(kernel, "SetThreadDescription"))
		              : nullptr;
	}();
	return fn;
}

} // namespace

void NameThread(const char *name)
{
	const SetThreadDescriptionFn fn = ResolveSetThreadDescription();
	if (!fn || !name || !name[0])
		return;
	wchar_t wide[64]{};
	if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64))
		return;
	fn(GetCurrentThread(), wide);
}

} // namespace mc
