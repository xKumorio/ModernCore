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
#include "core/full_log.h"
#include "core/log.cpp"
#include "core/sentinel.h"

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID);

static std::atomic<int> g_fullLines{ 0 };
static void CountLine(const char *, va_list) { g_fullLines.fetch_add(1); }

static DWORD WINAPI ProcessExit(void *started)
{
	SetEvent(started);
	return DllMain(nullptr, DLL_PROCESS_DETACH, started) ? 0u : 1u;
}

int main()
{
	mc::InitPaths(nullptr);
	mc::SentinelSetPhase("INIT_D3D11");
	if (GetFileAttributesA(mc::StatePath()) == INVALID_FILE_ATTRIBUTES) return 2;
	mc::g_startupDiagnostics.store(true, std::memory_order_relaxed);
	mc::g_logFile = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (mc::g_logFile == INVALID_HANDLE_VALUE) return 7;

	// The full log gets every line of the main one, and takes none once the process is exiting.
	mc::g_fullLogSink.store(&CountLine);
	mc::LogWarn("mirrored %d", 1);
	if (g_fullLines.load() != 1) return 9;

	// Model an SRW owner stopped by ExitProcess. Keep the owner alive so a regression can unwind.
	HANDLE started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!started) return 3;
	AcquireSRWLockExclusive(&mc::g_logLock);
	HANDLE exitThread = CreateThread(nullptr, 0, ProcessExit, started, 0, nullptr);
	const bool entered = exitThread && WaitForSingleObject(started, 5000) == WAIT_OBJECT_0;
	const bool completed = entered && WaitForSingleObject(exitThread, 3000) == WAIT_OBJECT_0;
	ReleaseSRWLockExclusive(&mc::g_logLock);
	if (!exitThread || WaitForSingleObject(exitThread, 5000) != WAIT_OBJECT_0) return 4;
	DWORD result = 1;
	GetExitCodeThread(exitThread, &result);
	CloseHandle(exitThread);
	CloseHandle(started);
	if (!completed) {
		puts("FAIL process detach blocked until the log owner resumed");
		return 5;
	}
	if (result != 0 || !mc::g_processShuttingDown.load() ||
	    GetFileAttributesA(mc::StatePath()) != INVALID_FILE_ATTRIBUTES) return 6;
	if (mc::FullLogOn()) return 10;

	// FreeLibrary still has to close the file while the process stays up.
	if (!DllMain(nullptr, DLL_PROCESS_DETACH, nullptr) || mc::g_logFile != INVALID_HANDLE_VALUE) return 8;
	puts("PASS process exit avoids stranded log lock, clears boot state and preserves explicit unload");
	return 0;
}
