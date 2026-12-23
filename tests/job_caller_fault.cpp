// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <windows.h>

// The pool starts no workers on small CI machines, so report six physical cores.
static BOOL WINAPI NoTopology(LOGICAL_PROCESSOR_RELATIONSHIP, PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, PDWORD len)
{
	*len = 0;
	return FALSE;
}
static void WINAPI TwelveThreads(SYSTEM_INFO *info)
{
	GetNativeSystemInfo(info);
	info->dwNumberOfProcessors = 12;
}
#define GetLogicalProcessorInformationEx NoTopology
#define GetSystemInfo TwelveThreads
#include "core/job_system.cpp"
#undef GetSystemInfo
#undef GetLogicalProcessorInformationEx
#include <cstdio>

namespace mc {
void LogInfo(const char *, ...) {}
} // namespace mc

static constexpr DWORD kFault = 0xE0001234u;

struct Wave {
	DWORD caller;
	HANDLE workerIn;
	volatile LONG inside, workerRanges;
};

static void FaultOnCaller(uint32_t, uint32_t, void *ctx)
{
	auto &w = *static_cast<Wave *>(ctx);
	if (GetCurrentThreadId() == w.caller) {
		WaitForSingleObject(w.workerIn, 5000);
		RaiseException(kFault, 0, 0, nullptr);
	}
	InterlockedIncrement(&w.inside);
	InterlockedIncrement(&w.workerRanges);
	SetEvent(w.workerIn);
	Sleep(50);
	InterlockedDecrement(&w.inside);
}

static bool RunFaulting(Wave &w)
{
	__try {
		mc::JobSystem::Instance().ParallelFor(64, 1, FaultOnCaller, &w);
	} __except (GetExceptionCode() == kFault ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		return true;
	}
	return false;
}

struct Next {
	DWORD caller;
	volatile LONG hits[64], byWorkers;
};

static void Visit(uint32_t begin, uint32_t end, void *ctx)
{
	auto &n = *static_cast<Next *>(ctx);
	if (GetCurrentThreadId() != n.caller) InterlockedIncrement(&n.byWorkers);
	for (uint32_t i = begin; i < end; ++i) InterlockedIncrement(&n.hits[i]);
	Sleep(1);
}

int main()
{
	auto &pool = mc::JobSystem::Instance();
	pool.InitLazy();
	if (!pool.WorkerCount()) { std::puts("FAIL no workers"); return 2; }

	static Wave wave;
	wave.caller = GetCurrentThreadId();
	wave.workerIn = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	int failures = 0;
	auto check = [&](bool ok, const char *what) { if (!ok) { ++failures; std::printf("FAIL %s\n", what); } };
	check(RunFaulting(wave), "the exception must reach the caller");
	check(wave.inside == 0, "workers were still using the context");
	check(wave.workerRanges < 64, "ranges after the fault must not start");

	static Next next;
	next.caller = GetCurrentThreadId();
	pool.ParallelFor(64, 1, Visit, &next);
	check(next.byWorkers > 0, "the pool stayed busy after the fault");
	for (LONG n : next.hits) if (n != 1) { check(false, "each index once"); break; }
	std::printf("job_caller_fault failures=%d\n", failures);
	std::fflush(stdout);
	// Shutdown would wait forever for a pool that stayed busy.
	if (failures) ExitProcess(1);
	pool.Shutdown();
	return 0;
}
