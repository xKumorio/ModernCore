// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "psapi.lib")
#include "core/full_log.cpp"

#include <fstream>
#include <iterator>
#include <thread>

namespace mc {
Config g_cfg;
static wchar_t g_testIni[MAX_PATH];
const wchar_t *IniPathW() { return g_testIni; }
const wchar_t *LogPathW() { return g_testIni; } // Any file: its text must be copied to the start.
void LogInfo(const char *, ...) {}
void LogWarn(const char *, ...) {}
} // namespace mc

static int g_failures = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++g_failures; } } while (0)

static std::string Read(const std::wstring &path)
{
	std::string out;
	const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (file == INVALID_HANDLE_VALUE) return out;
	char  chunk[65536];
	DWORD got = 0;
	while (ReadFile(file, chunk, sizeof(chunk), &got, nullptr) && got) out.append(chunk, got);
	CloseHandle(file);
	return out;
}

static size_t Count(const std::string &text, const char *what)
{
	size_t n = 0u;
	for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1u)) ++n;
	return n;
}

static DWORD WINAPI ExitPath(LPVOID)
{
	mc::FullLogProcessExit();
	mc::FullLog("after exit");
	return 0;
}

int main()
{
	wchar_t temp[MAX_PATH]{};
	GetTempPathW(MAX_PATH, temp);
	const std::wstring base = std::wstring(temp) + L"mc_full_log_" + std::to_wstring(GetCurrentProcessId());
	const std::wstring path = base + L".log", old = base + L"_old.log", ini = base + L".ini";
	wcscpy_s(mc::g_testIni, ini.c_str());
	std::ofstream(ini.c_str(), std::ios::binary) << "[ModernCore]\r\n; comment=1\r\nSimHz=100\r\n";

	// Off: nothing is taken and nothing is created.
	mc::FullLog("while off");
	CHECK(!mc::FullLogOn());

	CHECK(mc::StartFullLog(path.c_str()));
	CHECK(mc::FullLogOn());
	std::vector<std::thread> threads;
	for (int t = 0; t < 4; ++t)
		threads.emplace_back([t] { for (int i = 0; i < 2000; ++i) mc::FullLog("line t=%d i=%d end", t, i); });
	for (auto &t : threads) t.join();
	mc::FullLogWindowMessage(0x001Cu, 1u, 0);
	mc::FullLogWindowMessage(0x0102u, 'p', 0); // WM_CHAR
	mc::FullLogWindowMessage(0x0100u, 'p', 0); // WM_KEYDOWN
	mc::FullLog("%s", std::string(5000u, 'x').c_str());
	for (int i = 0; i < 100 && Count(Read(path), "VA_MAP") == 0u; ++i) Sleep(50); // The last of the first samples.
	mc::StopFullLog(true);
	CHECK(!mc::FullLogOn());
	std::string text = Read(path);
	CHECK(Count(text, "line t=") == 8000u);
	CHECK(Count(text, " end\r\n") == 8000u);
	CHECK(text.rfind("[ModernCore]\r\n", 0) == 0);
	CHECK(Count(text, "=== end of the ModernCore.log copy ===") == 1u);
	CHECK(Count(text, "WINDOW ACTIVATEAPP w=0x1") == 1u);
	CHECK(Count(text, "WINDOW ") == 1u);
	CHECK(Count(text, "while off") == 0u);
	CHECK(Count(text, "SYSTEM date=") == 1u);
	CHECK(Count(text, "MEM va=") >= 1u);
	CHECK(Count(text, "MODULE + ") >= 1u);
	CHECK(Count(text, "INI SimHz=100") == 1u);
	CHECK(Count(text, "INI ;") == 0u);
	CHECK(text.size() > 2u && text.compare(text.size() - 2u, 2u, "\r\n") == 0);

	// A new start keeps the last file as the old one.
	CHECK(mc::StartFullLog(path.c_str()));
	CHECK(Count(Read(old), "line t=") == 8000u);
	// The crash path does not wait for the writer, and retries brief g_fillLock contention.
	mc::FullLog("before crash");
	std::atomic<bool> held{ false };
	std::thread briefHolder([&held] {
		AcquireSRWLockExclusive(&mc::g_fillLock);
		held.store(true, std::memory_order_release);
		Sleep(5);
		ReleaseSRWLockExclusive(&mc::g_fillLock);
	});
	while (!held.load(std::memory_order_acquire)) Sleep(0);
	mc::FullLogFlushNow();
	briefHolder.join();
	CHECK(Count(Read(path), "before crash") == 1u);
	mc::StopFullLog(true);

	// A full file is rotated and never grows without limit.
	CHECK(mc::StartFullLog(path.c_str(), 20000u));
	// The writer may take the lines in any number of pieces.
	for (int i = 0; i < 200 && Count(Read(old), "rotate ") == 0u; ++i) {
		for (int k = 0; k < 100; ++k) mc::FullLog("rotate %d", k);
		Sleep(20);
	}
	mc::StopFullLog(true);
	CHECK(Count(Read(old), "rotate ") > 0u);
	CHECK(Read(old).size() >= 20000u);

	// Overflow is reported instead of blocking the game.
	CHECK(mc::StartFullLog(path.c_str()));
	AcquireSRWLockExclusive(&mc::g_ioLock);
	for (int i = 0; i < 60000; ++i) mc::FullLog("overflow line with some padding to fill the buffer %d", i);
	ReleaseSRWLockExclusive(&mc::g_ioLock);
	mc::StopFullLog(true);
	CHECK(Count(Read(path), "lines lost") == 1u);

	// ExitProcess can stop a thread that owns either lock.
	for (SRWLOCK *lock : { &mc::g_fillLock, &mc::g_ioLock }) {
		CHECK(mc::StartFullLog(path.c_str()));
		AcquireSRWLockExclusive(lock);
		const HANDLE thread = CreateThread(nullptr, 0, ExitPath, nullptr, 0, nullptr);
		CHECK(thread && WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0);
		ReleaseSRWLockExclusive(lock);
		if (thread) {
			WaitForSingleObject(thread, 5000);
			CloseHandle(thread);
		}
		mc::StopFullLog(true);
	}

	CHECK(!mc::StartFullLog(L""));
	CHECK(!mc::StartFullLog((base + L"\\missing\\x.log").c_str()));
	CHECK(!mc::FullLogOn());

	// Single-file append mode (used by /mc log on ModernCore.log): appends without creating _old,
	// stops cleanly at maxBytes, and frees the 4 MB buffers on shutdown.
	const std::wstring single = base + L"_single.log", singleOld = base + L"_single_old.log";
	DeleteFileW(single.c_str());
	DeleteFileW(singleOld.c_str());
	std::ofstream(single.c_str(), std::ios::binary) << "existing boot banner\r\n";
	CHECK(mc::StartFullLog(single.c_str(), 16384u, true));
	CHECK(mc::g_fullLogAppendsMain.load());
	mc::FullLogTry("lockfree lifecycle event");
	for (int i = 0; i < 600 && mc::FullLogOn(); ++i) {
		mc::FullLog("single-file payload line %04d padding padding padding padding", i);
		if ((i & 31) == 31) Sleep(10);
	}
	mc::StopFullLog(true);
	CHECK(!mc::g_fullLogAppendsMain.load());
	CHECK(mc::g_fill == nullptr && mc::g_drain == nullptr);
	CHECK(GetFileAttributesW(singleOld.c_str()) == INVALID_FILE_ATTRIBUTES);
	const std::string singleText = Read(single);
	CHECK(singleText.rfind("existing boot banner\r\n", 0) == 0);
	CHECK(Count(singleText, "lockfree lifecycle event") == 1u);
	CHECK(Count(singleText, "FullLog size limit reached") == 1u);
	DeleteFileW(single.c_str());

	DeleteFileW(path.c_str());
	DeleteFileW(old.c_str());
	DeleteFileW(ini.c_str());
	printf(g_failures ? "full_log: %d failures\n" : "full_log: ok\n", g_failures);
	return g_failures ? 1 : 0;
}
