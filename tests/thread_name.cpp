// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/thread_name.h"

#include <cstdio>
#include <cwchar>

namespace {
int g_failures = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		++g_failures;
		std::printf("FAIL: %s\n", msg);
	}
}
} // namespace

int main()
{
	// Null, empty, and overlong names (>63 chars) must be handled silently without faulting.
	mc::NameThread(nullptr);
	mc::NameThread("");
	mc::NameThread("ModernCore:ThisThreadNameIsIntentionallyLongerThanSixtyThreeCharactersForTruncationSafety");

	mc::NameThread("ModernCore:UnitTest");

	using GetThreadDescriptionFn = HRESULT(WINAPI *)(HANDLE, PWSTR *);
	GetThreadDescriptionFn getDesc = nullptr;
	if (HMODULE k32 = GetModuleHandleW(L"kernel32.dll"))
		getDesc = reinterpret_cast<GetThreadDescriptionFn>(reinterpret_cast<void *>(GetProcAddress(k32, "GetThreadDescription")));
	if (!getDesc) {
		if (HMODULE kb = GetModuleHandleW(L"kernelbase.dll"))
			getDesc = reinterpret_cast<GetThreadDescriptionFn>(reinterpret_cast<void *>(GetProcAddress(kb, "GetThreadDescription")));
	}

	if (getDesc) {
		PWSTR desc = nullptr;
		const HRESULT hr = getDesc(GetCurrentThread(), &desc);
		Check(SUCCEEDED(hr) && desc != nullptr && std::wcscmp(desc, L"ModernCore:UnitTest") == 0,
		      "NameThread must apply the UTF-8 thread name visible via GetThreadDescription");
		if (desc)
			LocalFree(desc);
	}

	if (!g_failures)
		std::puts("PASS: thread_name sets thread description cleanly");
	return g_failures ? 1 : 0;
}
