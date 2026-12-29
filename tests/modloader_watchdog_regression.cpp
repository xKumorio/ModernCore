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

#include "core/crash_record.h"
#include "core/patch.h"
#include <cstdio>
#include <cstring>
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

void TestModloaderMappingIsolation()
{
	char buf[32]{};
	const LPCSTR mapped = mc::FormatModloaderSdkMappingName("GTA_PLUGIN_SDK", 0x1234u, buf);
	Check(mapped == buf && strcmp(mapped, "MLSDK_00001234") == 0,
	      "FormatModloaderSdkMappingName rewrites GTA_PLUGIN_SDK to per-PID name");
	const LPCSTR other = mc::FormatModloaderSdkMappingName("OTHER_MAPPING", 0x1234u, buf);
	Check(strcmp(other, "OTHER_MAPPING") == 0, "unrelated mapping names stay untouched");

	// Install the real kernelbase hook and prove Create/OpenFileMappingA("GTA_PLUGIN_SDK")
	// isolates into "MLSDK_<PID>" without exposing the global un-namespaced "GTA_PLUGIN_SDK".
	mc::InstallModloaderExceptionGuard();
	HANDLE hMap = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, "GTA_PLUGIN_SDK");
	Check(hMap != nullptr, "hooked CreateFileMappingA(GTA_PLUGIN_SDK) succeeds");
	if (hMap) {
		char pidName[32]{};
		_snprintf_s(pidName, sizeof(pidName), _TRUNCATE, "MLSDK_%08lX", static_cast<unsigned long>(GetCurrentProcessId()));
		HANDLE hByPid = OpenFileMappingA(FILE_MAP_READ, FALSE, pidName);
		Check(hByPid != nullptr, "underlying mapping exists under per-PID name MLSDK_<PID>");
		if (hByPid) CloseHandle(hByPid);

		HANDLE hBySdk = OpenFileMappingA(FILE_MAP_READ, FALSE, "GTA_PLUGIN_SDK");
		Check(hBySdk != nullptr, "same-process OpenFileMappingA(GTA_PLUGIN_SDK) resolves to per-PID mapping");
		if (hBySdk) CloseHandle(hBySdk);
		CloseHandle(hMap);
	}
}

void TestCrashRecordAndAmazingExitFilters()
{
	const char *trace =
		"ModernCore 1.4 beta - Crash Observer\r\n"
		"Build=Dec 17 2026 01:54:31\r\n"
		"Code=0xC00000FD EIP=0x6BB1D36C (ModernCore.asi+0xBD36C) Addr=0x01582FB8\r\n";
	Check(mc::ExtractBuildFromCrashTrace(trace) == "Dec 17 2026 01:54:31",
	      "ExtractBuildFromCrashTrace preserves original build stamp (#276448)");
	Check(mc::ExtractBuildFromCrashTrace("no build header here").empty(),
	      "ExtractBuildFromCrashTrace returns empty when absent");

	Check(mc::IsThirdPartyCrashTitle("[AUTO-CRASH] Code=0xC0000005 EIP=0x004C4576 (gta_sa.exe+0xC4576) Addr=0x00000012"),
	      "gta_sa.exe boot crash recognized as third-party");
	Check(mc::IsThirdPartyCrashTitle("[AUTO-CRASH] Code=0xC0000005 EIP=0x10000003 (samp.dll+0x3) Addr=0x00000000"),
	      "samp.dll crash recognized as third-party");
	Check(!mc::IsThirdPartyCrashTitle("[AUTO-CRASH] Code=0xC00000FD EIP=0x51DAD963 (ModernCore(tg @softik_inquisitor).asi+0x13D963) Addr=0x00000000"),
	      "ModernCore self-crash is NOT treated as third-party");
	Check(!mc::IsThirdPartyCrashTitle("[AUTO-CRASH] Code=0xC0000005 EIP=0xFADDD441 (?) Addr=0xFADDD441"),
	      "unknown (?) module is NOT treated as third-party");

	static constexpr uint8_t kAggOp[3] = { 0x8Bu, 0x42u, 0x04u };
	for (uint32_t b = 0u; b < 8u; ++b) {
		const uint32_t edx = b * 8u;
		const uint32_t addr = edx + 4u;
		Check(mc::IsKnownAmazingExitCrash(0xC0000005u, addr, 0u, 0u, edx, "0x597871C2 (aggmain.asi+0xB71C2)", kAggOp, false),
		      "aggmain.asi ESC-exit static-dtor bucket recognized");
	}
	Check(!mc::IsKnownAmazingExitCrash(0xC0000005u, 0x100u, 0u, 0u, 0xFCu, "0x597871C2 (aggmain.asi+0xB71C2)", kAggOp, false),
	      "aggmain.asi non-bucket address is NOT suppressed");
	Check(mc::IsKnownAmazingExitCrash(0xC0000005u, 0u, 0u, 0u, 0u, "0x04133571 (azmp.dll+0x13571)", nullptr, true),
	      "azmp.dll /q exit crash suppressed when quit flag is set");
	Check(!mc::IsKnownAmazingExitCrash(0xC0000005u, 0u, 0u, 0u, 0u, "0x04133571 (azmp.dll+0x13571)", nullptr, false),
	      "azmp.dll crash is NOT suppressed during live play when quit flag is 0");
}

} // namespace

int main()
{
	TestModloaderMappingIsolation();
	TestCrashRecordAndAmazingExitFilters();
	if (g_failures == 0)
		std::puts("PASS: modloader_watchdog_regression");
	return g_failures ? 1 : 0;
}
