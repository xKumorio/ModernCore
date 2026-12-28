// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "full_log.h"
#include "config.h"
#include "log.h"

#include <algorithm>
#include <new>
#include <stdio.h>
#include <string.h>
#include <string>
#include <utility>
#include <vector>
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include "thread_name.h"
#include "text_conv.h"

namespace mc {

namespace {

constexpr size_t kBufferBytes = 2u * 1024u * 1024u;

SRWLOCK           g_fillLock = SRWLOCK_INIT; // Leaf lock, taken by every logging thread.
SRWLOCK           g_ioLock   = SRWLOCK_INIT; // The file. Taken before g_fillLock.
char             *g_fill = nullptr, *g_drain = nullptr; // kBufferBytes each, kept once allocated.
size_t            g_fillSize = 0u;
uint32_t          g_dropped = 0u;
HANDLE            g_file    = INVALID_HANDLE_VALUE;
HANDLE            g_thread  = nullptr;
HANDLE            g_wake    = nullptr;
std::atomic<bool> g_stop{ false };
std::wstring      g_path, g_oldPath;
uint64_t          g_written = 0u, g_maxBytes = kFullLogMaxBytes;
bool              g_appendOnly = false;

void SinkImpl(const char *fmt, va_list args, bool nonBlocking)
{
	char line[1400];
	SYSTEMTIME st{};
	GetLocalTime(&st);
	const int head = _snprintf_s(line, sizeof(line), _TRUNCATE, "[%02u:%02u:%02u.%03u] [T:%lu] ", st.wHour, st.wMinute, st.wSecond,
	                             st.wMilliseconds, static_cast<unsigned long>(GetCurrentThreadId()));
	if (head <= 0) return;
	_vsnprintf_s(line + head, sizeof(line) - static_cast<size_t>(head) - 2u, _TRUNCATE, fmt, args);
	size_t size = strlen(line);
	line[size++] = '\r';
	line[size++] = '\n';
	bool wake = false;
	if (nonBlocking) {
		if (!TryAcquireSRWLockExclusive(&g_fillLock)) return;
	} else {
		AcquireSRWLockExclusive(&g_fillLock);
	}
	if (!g_fill || g_fillSize + size > kBufferBytes) {
		++g_dropped;
	} else {
		const size_t before = g_fillSize;
		memcpy(g_fill + before, line, size);
		g_fillSize += size;
		wake = before < kBufferBytes / 2u && g_fillSize >= kBufferBytes / 2u;
	}
	ReleaseSRWLockExclusive(&g_fillLock);
	if (wake) SetEvent(g_wake);
}

void Sink(const char *fmt, va_list args)    { SinkImpl(fmt, args, false); }
void TrySink(const char *fmt, va_list args) { SinkImpl(fmt, args, true); }

bool WriteBytes(const char *data, size_t size)
{
	DWORD written = 0;
	if (g_file == INVALID_HANDLE_VALUE || !WriteFile(g_file, data, static_cast<DWORD>(size), &written, nullptr) || written != size) return false;
	g_written += size;
	return true;
}

bool OpenLocked()
{
	if (!g_appendOnly)
		MoveFileExW(g_path.c_str(), g_oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
	g_file = CreateFileW(g_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
	                     g_appendOnly ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	g_written = 0u;
	return g_file != INVALID_HANDLE_VALUE;
}

void CloseLocked()
{
	if (g_file != INVALID_HANDLE_VALUE) CloseHandle(g_file);
	g_file = INVALID_HANDLE_VALUE;
}

// rotated: the file was full and a new one has been started.
bool Drain(bool &rotated)
{
	AcquireSRWLockExclusive(&g_ioLock);
	AcquireSRWLockExclusive(&g_fillLock);
	std::swap(g_fill, g_drain);
	const size_t size = g_fillSize;
	g_fillSize = 0u;
	const uint32_t dropped = g_dropped;
	g_dropped = 0u;
	ReleaseSRWLockExclusive(&g_fillLock);
	bool ok = size == 0u || WriteBytes(g_drain, size);
	if (ok && dropped) {
		char note[80];
		const int n = _snprintf_s(note, sizeof(note), _TRUNCATE, "=== %u lines lost, the disk was too slow ===\r\n", dropped);
		ok = n > 0 && WriteBytes(note, static_cast<size_t>(n));
	}
	if (ok && g_written >= g_maxBytes) {
		if (g_appendOnly) {
			static constexpr char kLimit[] = "=== FullLog size limit reached, stopped ===\r\n";
			WriteBytes(kLimit, sizeof(kLimit) - 1u);
			ok = false;
		} else {
			CloseLocked();
			ok = rotated = OpenLocked();
		}
	}
	ReleaseSRWLockExclusive(&g_ioLock);
	return ok;
}

void FlushNow(bool allowWait)
{
	// ExitProcess (DllMain) passes allowWait=false so we never Sleep under OS Loader Lock.
	int tries = 0;
	while (!TryAcquireSRWLockExclusive(&g_ioLock)) {
		if (!allowWait || ++tries > 100) return;
		Sleep(2);
	}
	int fillTries = 0;
	while (!TryAcquireSRWLockExclusive(&g_fillLock)) {
		if (!allowWait || ++fillTries > 50) {
			ReleaseSRWLockExclusive(&g_ioLock);
			return;
		}
		Sleep(1);
	}
	if (g_fill && g_fillSize) WriteBytes(g_fill, g_fillSize);
	g_fillSize = 0u;
	ReleaseSRWLockExclusive(&g_fillLock);
	ReleaseSRWLockExclusive(&g_ioLock);
}

struct Module {
	uintptr_t base;
	uint32_t  size;
	char      name[64];
};

class Sampler {
public:
	void Reset()
	{
		m_modules.clear();
		m_ini = {};
	}

	void System() const
	{
		SYSTEM_INFO si{};
		GetNativeSystemInfo(&si);
		MEMORYSTATUSEX ms{};
		ms.dwLength = sizeof(ms);
		GlobalMemoryStatusEx(&ms);
		OSVERSIONINFOW os{};
		os.dwOSVersionInfoSize = sizeof(os);
		using RtlGetVersionFn = LONG(WINAPI *)(OSVERSIONINFOW *);
		if (HMODULE nt = GetModuleHandleW(L"ntdll.dll"))
			if (const auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void *>(GetProcAddress(nt, "RtlGetVersion")))) fn(&os);
		SYSTEMTIME st{};
		GetLocalTime(&st);
		FullLog("SYSTEM date=%04u-%02u-%02u windows=%lu.%lu.%lu cpus=%lu ram=%lluMB ramFree=%lluMB pageFree=%lluMB", st.wYear, st.wMonth,
		        st.wDay, os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber, si.dwNumberOfProcessors,
		        ms.ullTotalPhys >> 20, ms.ullAvailPhys >> 20, ms.ullAvailPageFile >> 20);
	}

	void Memory()
	{
		PROCESS_MEMORY_COUNTERS_EX pm{};
		pm.cb = sizeof(pm);
		GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pm), sizeof(pm));
		MEMORYSTATUSEX ms{};
		ms.dwLength = sizeof(ms);
		GlobalMemoryStatusEx(&ms);
		FILETIME created{}, exited{}, kernel{}, user{};
		GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
		const auto to64 = [](const FILETIME &t) { return (static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
		const uint64_t busy = to64(kernel) + to64(user), now = GetTickCount64();
		const double cores = m_cpuAt && now > m_cpuAt ? static_cast<double>(busy - m_busy) / 10000.0 / static_cast<double>(now - m_cpuAt) : 0.0;
		m_busy  = busy;
		m_cpuAt = now;
		FullLog("MEM va=%lluMB workingSet=%zuMB private=%zuMB faults=%lu ramFree=%lluMB cpuCores=%.2f", ms.ullAvailVirtual >> 20,
		        static_cast<size_t>(pm.WorkingSetSize >> 20), static_cast<size_t>(pm.PrivateUsage >> 20), pm.PageFaultCount, ms.ullAvailPhys >> 20, cores);
	}

	// Fragmentation: an allocation fails when the largest hole is too small, whatever the total says.
	static void LargestHole()
	{
		SYSTEM_INFO si{};
		GetSystemInfo(&si);
		auto       at  = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
		const auto end = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
		size_t largest = 0u, regions = 0u;
		MEMORY_BASIC_INFORMATION mbi{};
		while (at < end && regions < 200000u && VirtualQuery(reinterpret_cast<const void *>(at), &mbi, sizeof(mbi)) == sizeof(mbi)) {
			if (mbi.State == MEM_FREE) largest = (std::max)(largest, static_cast<size_t>(mbi.RegionSize));
			++regions;
			const uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
			if (next <= at) break;
			at = next;
		}
		FullLog("VA_MAP largestFree=%zuMB regions=%zu", largest >> 20, regions);
	}

	// File names only: the full path often holds the Windows user name.
	void Modules()
	{
		const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
		if (snap == INVALID_HANDLE_VALUE) return;
		std::vector<Module> now;
		MODULEENTRY32W me{};
		me.dwSize = sizeof(me);
		for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me)) {
			Module m{ reinterpret_cast<uintptr_t>(me.modBaseAddr), me.modBaseSize, {} };
			// Convert into room for the whole name and copy what fits: with -1 and sizeof - 1 as the
			// destination a long name failed outright, and the MODULE diff reported it as nameless.
			char utf8Name[MAX_PATH * 3]{};
			if (mc::WideToCodePage(me.szModule, CP_UTF8, utf8Name, sizeof(utf8Name)))
				_snprintf_s(m.name, sizeof(m.name), _TRUNCATE, "%s", utf8Name);
			now.push_back(m);
		}
		CloseHandle(snap);
		const auto has = [](const std::vector<Module> &list, const Module &m) {
			return std::any_of(list.begin(), list.end(), [&](const Module &x) { return x.base == m.base && strcmp(x.name, m.name) == 0; });
		};
		for (const Module &m : now)
			if (!has(m_modules, m)) FullLog("MODULE + %s base=0x%08zX size=0x%X", m.name, static_cast<size_t>(m.base), m.size);
		for (const Module &m : m_modules)
			if (!has(now, m)) FullLog("MODULE - %s base=0x%08zX", m.name, static_cast<size_t>(m.base));
		m_modules.swap(now);
	}

	void Ini()
	{
		const wchar_t *path = IniPathW();
		WIN32_FILE_ATTRIBUTE_DATA info{};
		if (!path || !path[0] || !GetFileAttributesExW(path, GetFileExInfoStandard, &info)) return;
		if (CompareFileTime(&info.ftLastWriteTime, &m_ini) == 0) return;
		m_ini = info.ftLastWriteTime;
		std::string text(32768u, '\0');
		const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
		if (file == INVALID_HANDLE_VALUE) return;
		DWORD got = 0;
		if (!ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &got, nullptr)) got = 0;
		CloseHandle(file);
		text.resize(got);
		for (size_t at = 0u; at < text.size();) {
			size_t stop = text.find_first_of("\r\n", at);
			if (stop == std::string::npos) stop = text.size();
			const std::string line = text.substr(at, stop - at);
			if (!line.empty() && line[0] != ';' && line.find('=') != std::string::npos) FullLog("INI %s", line.c_str());
			at = stop + 1u;
		}
	}

private:
	std::vector<Module> m_modules;
	FILETIME            m_ini{};
	uint64_t            m_busy = 0u, m_cpuAt = 0u;
};

// The boot lines were written before the game thread could start this log.
void CopyMainLog()
{
	const wchar_t *path = LogPathW();
	if (!path || !path[0]) return;
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE) return;
	static constexpr char kEnd[] = "=== end of the ModernCore.log copy ===\r\n";
	DWORD got = 0;
	AcquireSRWLockExclusive(&g_ioLock);
	if (ReadFile(file, g_drain, static_cast<DWORD>(kBufferBytes), &got, nullptr) && got && WriteBytes(g_drain, got))
		WriteBytes(kEnd, sizeof(kEnd) - 1u);
	ReleaseSRWLockExclusive(&g_ioLock);
	CloseHandle(file);
}

DWORD WINAPI WriterThread(LPVOID module)
{
	NameThread("ModernCore:LogWriter");
	Sampler sampler;
	if (!g_appendOnly) CopyMainLog();
	sampler.System();
	uint64_t nextSecond = 0u, nextSlow = 0u;
	bool ok = true;
	while (ok && !g_stop.load(std::memory_order_acquire)) {
		const uint64_t now = GetTickCount64();
		if (now >= nextSecond) {
			nextSecond = now + 1000u;
			sampler.Memory();
		}
		if (now >= nextSlow) {
			nextSlow = now + 15000u;
			sampler.Modules();
			sampler.Ini();
			sampler.LargestHole();
		}
		bool rotated = false;
		ok = Drain(rotated);
		if (rotated) {
			// The older file may be gone by the time someone reads this one.
			sampler.Reset();
			sampler.System();
			nextSlow = 0u;
		}
		if (ok) WaitForSingleObject(g_wake, 200u);
	}
	g_fullLogSink.store(nullptr, std::memory_order_release);
	g_fullLogTrySink.store(nullptr, std::memory_order_release);
	g_fullLogFlush.store(nullptr, std::memory_order_release);
	g_fullLogAppendsMain.store(false, std::memory_order_release);
	if (ok) {
		bool rotated = false;
		Drain(rotated);
	} else if (!g_appendOnly || g_written < g_maxBytes) {
		LogWarn("FullLog: writing failed (error %lu), stopped until it is switched on again", GetLastError());
	}
	AcquireSRWLockExclusive(&g_ioLock);
	AcquireSRWLockExclusive(&g_fillLock);
	CloseLocked();
	delete[] g_fill;  g_fill = nullptr;
	delete[] g_drain; g_drain = nullptr;
	g_fillSize = 0u;
	ReleaseSRWLockExclusive(&g_fillLock);
	ReleaseSRWLockExclusive(&g_ioLock);
	if (module) FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
	return 0;
}

} // namespace

bool StartFullLog(const wchar_t *path, uint64_t maxBytes, bool appendOnly)
{
	if (!path || !path[0]) return false;
	StopFullLog(true);
	if (g_thread) return false; // The last writer is still busy.
	if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!g_wake) return false;
	g_path       = path;
	g_appendOnly = appendOnly;
	g_oldPath    = g_path;
	const size_t dot = g_oldPath.rfind(L'.');
	g_oldPath.insert(dot == std::wstring::npos ? g_oldPath.size() : dot, L"_old");
	g_maxBytes = maxBytes;
	if (!g_fill) g_fill = new (std::nothrow) char[kBufferBytes];
	if (!g_drain) g_drain = new (std::nothrow) char[kBufferBytes];
	if (!g_fill || !g_drain) {
		delete[] g_fill;  g_fill = nullptr;
		delete[] g_drain; g_drain = nullptr;
		return false;
	}
	g_fillSize = 0u;
	g_dropped  = 0u;
	if (!OpenLocked()) {
		delete[] g_fill;  g_fill = nullptr;
		delete[] g_drain; g_drain = nullptr;
		return false;
	}
	g_stop.store(false, std::memory_order_release);
	g_fullLogAppendsMain.store(appendOnly, std::memory_order_release);
	g_fullLogFlush.store(&FlushNow, std::memory_order_release);
	g_fullLogTrySink.store(&TrySink, std::memory_order_release);
	g_fullLogSink.store(&Sink, std::memory_order_release);
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&WriterThread), &self);
	g_thread = CreateThread(nullptr, 0, WriterThread, self, 0, nullptr);
	if (!g_thread) {
		g_fullLogSink.store(nullptr, std::memory_order_release);
		g_fullLogTrySink.store(nullptr, std::memory_order_release);
		g_fullLogFlush.store(nullptr, std::memory_order_release);
		g_fullLogAppendsMain.store(false, std::memory_order_release);
		CloseLocked();
		delete[] g_fill;  g_fill = nullptr;
		delete[] g_drain; g_drain = nullptr;
		if (self) FreeLibrary(self);
		return false;
	}
	SetThreadPriority(g_thread, THREAD_PRIORITY_BELOW_NORMAL);
	return true;
}

void StopFullLog(bool wait)
{
	g_fullLogSink.store(nullptr, std::memory_order_release);
	g_fullLogTrySink.store(nullptr, std::memory_order_release);
	if (!g_thread) return;
	g_stop.store(true, std::memory_order_release);
	SetEvent(g_wake);
	if (WaitForSingleObject(g_thread, wait ? 5000u : 0u) != WAIT_OBJECT_0) return;
	CloseHandle(g_thread);
	g_thread = nullptr;
}

void SyncFullLog()
{
	static bool s_wanted = false;
	const bool wanted = g_cfg.fullLog && g_cfg.logEnabled;
	if (wanted == s_wanted) return;
	s_wanted = wanted;
	if (!wanted) {
		StopFullLog(false);
		LogInfo("FullLog: off");
		return;
	}
	const wchar_t *path = LogPathW();
	if (path && path[0] && StartFullLog(path, kFullLogMaxBytes, /*appendOnly=*/true))
		LogInfo("FullLog: on, appending detailed trace to ModernCore.log (up to %llu MB)", kFullLogMaxBytes >> 20);
	else
		LogWarn("FullLog: cannot start on ModernCore.log (error %lu)", GetLastError());
}

} // namespace mc
