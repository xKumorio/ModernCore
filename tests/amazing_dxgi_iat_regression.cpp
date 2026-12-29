// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")

#include "core/delay_load_guard.h"
#include "core/patch.h"
#include <cstdio>
#include <windows.h>

namespace {

int g_failures = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		std::printf("FAIL: %s\n", msg);
		++g_failures;
	}
}

void TestSystem32DelayLoad()
{
	DWORD err = 0u;
	Check(mc::EnsureDelayLoadDll(L"dxgi.dll", &err) && err == ERROR_SUCCESS, "EnsureDelayLoadDll(dxgi.dll)");
	Check(mc::EnsureDelayLoadDll(L"d3d11.dll", &err) && err == ERROR_SUCCESS, "EnsureDelayLoadDll(d3d11.dll)");
	HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
	HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
	Check(dxgi != nullptr && mc::IsSystemModulePath(dxgi), "dxgi.dll loaded from system directory");
	Check(d3d11 != nullptr && mc::IsSystemModulePath(d3d11), "d3d11.dll loaded from system directory");
}

void TestDxgiDelayIatGuard()
{
	HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
	Check(dxgi != nullptr, "dxgi.dll handle valid");
	if (!dxgi) return;

	// Verify PatchDelayIat rejects bogus targets cleanly without crashing.
	Check(!mc::PatchDelayIat(dxgi, nullptr, "NonExistentWin32Api_9999", reinterpret_cast<void *>(&TestDxgiDelayIatGuard), nullptr),
	      "PatchDelayIat returns false for missing symbol");

	// Verify InstallAmazingDxgiWindowLongGuard patches dxgi.dll WindowLongA (on Win10/11 dxgi delay-imports it).
	const bool installed = mc::InstallAmazingDxgiWindowLongGuard();
	void *slotNow = nullptr;
	const bool foundAgain = mc::PatchDelayIat(dxgi, nullptr, "GetWindowLongA",
	                                          reinterpret_cast<void *>(&GetWindowLongW), &slotNow);
	if (foundAgain) {
		Check(installed && slotNow != nullptr && slotNow != reinterpret_cast<void *>(&GetWindowLongW),
		      "InstallAmazingDxgiWindowLongGuard patched dxgi.dll delay-IAT GetWindowLongA");
		// Restore guard wrapper on slotNow so dxgi stays usable.
		mc::PatchDelayIat(dxgi, nullptr, "GetWindowLongA", slotNow, nullptr);
	}
	// Idempotent second call must always succeed.
	Check(mc::InstallAmazingDxgiWindowLongGuard(), "InstallAmazingDxgiWindowLongGuard is idempotent");
}

} // namespace

int main()
{
	TestSystem32DelayLoad();
	TestDxgiDelayIatGuard();
	if (g_failures == 0)
		std::puts("PASS: amazing_dxgi_iat_regression");
	return g_failures ? 1 : 0;
}
