// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Exercise the real workers offline. A sampled background response has no stored report ID.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#pragma comment(lib, "user32.lib")

namespace {
std::string_view response;
std::string logText, warnings, chat;
DWORD g_testStatus = 200, chunk = 5;
bool readError = false;
DWORD sendError = 0, receiveError = 0;
char g_pendingPath[MAX_PATH]{}, currentIni[MAX_PATH]{}, currentLog[MAX_PATH]{};
std::string multipart;
int errors = 0;
HANDLE retryEntered{}, retryRelease{};
LONG retryPosts = 0;

void Check(bool ok, const char *what)
{
	if (!ok) { ++errors; printf("FAIL %s\n", what); }
}

HINTERNET FakeHandle() { return &g_testStatus; }
BOOL FakeStatus(void *, DWORD, const wchar_t *, void *value, DWORD *, DWORD *)
{
	*static_cast<DWORD *>(value) = g_testStatus;
	return TRUE;
}
BOOL FakeAvailable(void *, DWORD *bytes)
{
	*bytes = (std::min)(chunk, static_cast<DWORD>(response.size()));
	return TRUE;
}
BOOL FakeRead(void *, void *out, DWORD size, DWORD *got)
{
	if (readError && response.size() <= chunk) return FALSE;
	*got = (std::min)(static_cast<DWORD>(response.size()), size);
	memcpy(out, response.data(), *got);
	response.remove_prefix(*got);
	return TRUE;
}

BOOL FakeSend(void *, const wchar_t *, DWORD, void *data, DWORD size, DWORD, DWORD_PTR)
{
	if (sendError) { SetLastError(sendError); return FALSE; }
	if (retryEntered) {
		if (InterlockedIncrement(&retryPosts) != 1) return FALSE;
		SetEvent(retryEntered);
		if (WaitForSingleObject(retryRelease, 10000) != WAIT_OBJECT_0) return FALSE;
	}
	multipart.assign(static_cast<const char *>(data), size);
	return TRUE;
}

BOOL FakeReceive(HINTERNET, void *)
{
	if (receiveError) { SetLastError(receiveError); return FALSE; }
	return TRUE;
}

BOOL FakeClose(HINTERNET)
{
	SetLastError(ERROR_SUCCESS);
	return TRUE;
}

template<typename... T> BOOL Success(T...) { return TRUE; }
template<typename... T> HINTERNET Open(T...) { return FakeHandle(); }
}

#define WinHttpOpen Open
#define WinHttpConnect Open
#define WinHttpOpenRequest Open
#define WinHttpSetTimeouts Success
#define WinHttpSendRequest FakeSend
#define WinHttpReceiveResponse FakeReceive
#define WinHttpCloseHandle FakeClose
#define WinHttpQueryHeaders FakeStatus
#define WinHttpQueryDataAvailable FakeAvailable
#define WinHttpReadData FakeRead
#include "../src/core/issue_reporter.cpp"

namespace mc {
Config g_cfg{};
uint32_t GetMaxFps() { return 0; }
const char *LogPath() { return currentLog; }
const wchar_t *LogPathW()
{
	static wchar_t w[MAX_PATH]{};
	w[0] = L'\0';
	MultiByteToWideChar(CP_UTF8, 0, currentLog, -1, w, MAX_PATH);
	return w;
}
const char *IniPath() { return currentIni; }
const wchar_t *IniPathW()
{
	static wchar_t w[MAX_PATH]{};
	w[0] = L'\0';
	MultiByteToWideChar(CP_UTF8, 0, currentIni, -1, w, MAX_PATH);
	return w;
}
const char *PrevLogPath() { return ""; }
const wchar_t *PrevLogPathW() { return L""; }
const char *PendingCrashPath() { return g_pendingPath; }
void TelemetryRead(TelemetrySnapshot &) {}
DiagCounters &Diag() { static DiagCounters d{}; return d; }
void RequestFrameDump() {}
bool IsSimDumpActive() { return false; }
void DebugDumpWaitComplete(uint32_t) {}
void FlushPendingSampChatOnSimThread() {}
void SendSampChatInfo(const char *s) { chat = s; }
void LogInfo(const char *fmt, ...)
{
	char msg[512]{};
	va_list args;
	va_start(args, fmt);
	vsnprintf(msg, sizeof(msg), fmt, args);
	va_end(args);
	logText = msg;
}
void LogWarn(const char *fmt, ...)
{
	char msg[512]{};
	va_list args;
	va_start(args, fmt);
	vsnprintf(msg, sizeof(msg), fmt, args);
	va_end(args);
	warnings += msg;
	warnings += '\n';
}
}

namespace {
void Run(std::string_view reply, int expected, bool silent = true)
{
	response = reply;
	logText.clear();
	warnings.clear();
	chat.clear();
	auto *args = new mc::WorkerArgs();
	args->silent = silent;
	args->descUtf8 = silent ? "[AUTO-BG]" : "manual";
	mc::ReportWorkerProc(args);
	mc::IssueReportPollChatStatus();
	const std::string tag = "report #" + std::to_string(expected) + " ";
	const bool accepted = logText.find("uploaded report #") != std::string::npos;
	Check(expected ? accepted && logText.find(tag) != std::string::npos : !accepted, "incorrect upload acknowledgement");
	if (silent) Check(chat.empty(), "background report produced chat");
	else Check(expected ? chat.find(tag) != std::string::npos : chat.find("report #") == std::string::npos && !chat.empty(), "incorrect manual status");
}

void Crash(std::string_view reply)
{
	response = reply;
	auto *args = new mc::CrashUploadArgs{};
	strcpy_s(args->summary, "[AUTO-CRASH] Code=0xC0000005");
	mc::CrashReportWorkerProc(args);
}
}

int main()
{
	constexpr auto skipped = R"({"ok": true, "id": 0, "sampled": false})";
	sendError = ERROR_WINHTTP_CANNOT_CONNECT;
	Run("", 0, false);
	Check(warnings.find("WinHttpSendRequest failed (Win32 12029)") != std::string::npos,
	      "transport send failure lost the stage or error code");
	sendError = 0;
	receiveError = ERROR_WINHTTP_TIMEOUT;
	Run("", 0, false);
	Check(warnings.find("WinHttpReceiveResponse failed (Win32 12002)") != std::string::npos,
	      "transport receive failure lost the stage or error code");
	receiveError = 0;
	Run(skipped, 0);
	Check(logText.find("skipped by server") != std::string::npos, "sampling was not explained");
	Run(skipped, 0, false);
	Run(R"({"sampled":true,"id":2147483647,"ok":true})", 2147483647);
	Run(R"({"ok": true, "id": 112768})", 112768, false);
	Run(" { \"id\" : 9 , \"ok\" : true }\n", 9);
	Run("{}", 0, false);
	for (const char *bad : { "", "not JSON", R"({"ok":false,"id":44})", R"({"id":33})", R"({"ok":true,"id":00})", R"({"ok":true,"id":0})",
	                         R"({"ok":true,"id":-1})", R"({"ok":true,"id":2147483648})",
	                         R"({"ok":true,"id":12)", R"({"ok":true,"id":12.5})", R"({"ok":true,"id":1,"id":2})",
	                         R"({"ok":true,"id":1,"sampled":false})", R"({"ok":true,"id":8}trailing)" })
		Run(bad, 0);
	g_testStatus = 429;
	Run(R"({"ok":true,"id":888})", 0);
	g_testStatus = 200;
	readError = true;
	Run(R"({"ok":true,"id":12345} )", 0);
	Run(R"({"ok":true,"id":123}  )", 0);
	readError = false;
	chunk = 1;
	Run(R"({"ok":true,"id":7})", 7);
	chunk = 10000;
	Run(std::string(R"({"ok":true,"id":1})") + std::string(5000, ' '), 0);
	char dir[MAX_PATH]{};
	const DWORD n = GetTempPathA(MAX_PATH, dir);
	if (!n || n >= MAX_PATH || !GetTempFileNameA(dir, "mci", 0, currentIni) ||
	    !GetTempFileNameA(dir, "mcl", 0, currentLog)) return 2;
	FILE *stream = nullptr;
	if (fopen_s(&stream, currentIni, "wb") || !stream) return 2;
	fputs("INI_IN_PLUGIN_DIRECTORY", stream);
	fclose(stream);
	if (fopen_s(&stream, currentLog, "wb") || !stream) return 2;
	fputs("LOG_IN_PLUGIN_DIRECTORY", stream);
	fclose(stream);
	Run(R"({"ok":true,"id":8})", 8, false);
	Check(multipart.find("INI_IN_PLUGIN_DIRECTORY") != std::string::npos, "report omitted the active plugin INI");
	Check(multipart.find("LOG_IN_PLUGIN_DIRECTORY") != std::string::npos, "report omitted the active plugin log");
	DeleteFileA(currentIni);
	DeleteFileA(currentLog);
	currentIni[0] = currentLog[0] = 0;
	if (!n || n >= MAX_PATH || !GetTempFileNameA(dir, "mcr", 0, g_pendingPath)) return 2;
	FILE *f = nullptr;
	if (fopen_s(&f, g_pendingPath, "wb") || !f) { DeleteFileA(g_pendingPath); return 2; }
	fputs("[AUTO-CRASH] Code=0xC0000005\r\nCode=0xC0000005 TID=9\r\n", f);
	fclose(f);
	Crash(skipped);
	Check(GetFileAttributesA(g_pendingPath) != INVALID_FILE_ATTRIBUTES, "sampled response deleted pending crash");
	Crash(R"({"ok":true,"id":77)");
	Check(GetFileAttributesA(g_pendingPath) != INVALID_FILE_ATTRIBUTES, "truncated response deleted pending crash");
	Crash(R"({"ok":true,"id":78})");
	Check(GetFileAttributesA(g_pendingPath) == INVALID_FILE_ATTRIBUTES, "stored crash did not clear pending file");
	if (fopen_s(&f, g_pendingPath, "wb") || !f) return 2;
	fputs("[AUTO-CRASH] Code=0xC0000005\r\nConcurrent boot replay\r\n", f);
	fclose(f);
	retryEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	retryRelease = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	if (!retryEntered || !retryRelease) return 2;
	response = R"({"ok":true,"id":79})";
	auto pendingRetry = [] {
		auto *args = new mc::CrashUploadArgs{};
		args->fromNextBoot = true;
		return args;
	};
	auto *first = pendingRetry();
	HANDLE worker = CreateThread(nullptr, 0, &mc::CrashReportWorkerProc, first, 0, nullptr);
	if (!worker) { delete first; return 2; }
	const bool entered = WaitForSingleObject(retryEntered, 10000) == WAIT_OBJECT_0;
	if (entered) mc::CrashReportWorkerProc(pendingRetry());
	SetEvent(retryRelease);
	if (WaitForSingleObject(worker, 15000) != WAIT_OBJECT_0) return 2;
	CloseHandle(worker);
	CloseHandle(retryRelease);
	CloseHandle(retryEntered);
	retryEntered = retryRelease = nullptr;
	Check(entered, "first pending retry reached the network");
	Check(InterlockedCompareExchange(&retryPosts, 0, 0) == 1, "concurrent boots uploaded one crash twice");
	Check(GetFileAttributesA(g_pendingPath) == INVALID_FILE_ATTRIBUTES, "winning pending retry did not clear the file");
	DeleteFileA(g_pendingPath);
	const std::string b1 = mc::MakeMultipartBoundary("Report");
	const std::string b2 = mc::MakeMultipartBoundary("Report");
	const std::string bc = mc::MakeMultipartBoundary("Crash");
	auto validBoundary = [](const std::string &b, const char *prefix) {
		const size_t pLen = strlen(prefix);
		if (b.size() != pLen + 32u || b.size() > 70u || b.compare(0, pLen, prefix) != 0) return false;
		for (size_t i = pLen; i < b.size(); ++i)
			if (!((b[i] >= '0' && b[i] <= '9') || (b[i] >= 'a' && b[i] <= 'f'))) return false;
		return true;
	};
	Check(validBoundary(b1, "----ModernCoreReport"), "report boundary format/RFC2046 length");
	Check(validBoundary(b2, "----ModernCoreReport"), "second report boundary format");
	Check(validBoundary(bc, "----ModernCoreCrash"), "crash boundary format/RFC2046 length");
	Check(b1 != b2, "consecutive multipart boundaries must be random");
	{
		// Ansi1251ToUtf8: exact length, no terminating null, correct Cyrillic.
		Check(mc::Ansi1251ToUtf8("") == "", "empty string");
		Check(mc::Ansi1251ToUtf8("abc") == "abc", "ASCII passthrough");
		const char cp1251Privet[] = { '\xCF', '\xF0', '\xE8', '\xE2', '\xE5', '\xF2', '\0' };
		const std::string privetUtf8 = "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
		Check(mc::Ansi1251ToUtf8(cp1251Privet) == privetUtf8, "CP1251 Cyrillic to UTF-8");
		const std::string longCp1251(4000, '\xFF');
		const std::string longUtf8 = mc::Ansi1251ToUtf8(longCp1251.c_str());
		Check(longUtf8.size() == 8000, "long CP1251 string length (2 UTF-8 bytes per char, no trailing NUL)");
		Check(!longUtf8.empty() && longUtf8.back() != '\0', "no embedded or trailing NUL");
		// The ASCII case has to survive the same path unchanged, including its size.
		const std::string longAscii(4000, 'a');
		const std::string asciiUtf8 = mc::Ansi1251ToUtf8(longAscii.c_str());
		Check(asciiUtf8 == longAscii, "long ASCII passthrough is byte-identical");
		// A C string stops at the first null, and so does this function.
		Check(mc::Ansi1251ToUtf8("abc\0def") == "abc", "embedded NUL ends the C string");
	}
	printf("report acknowledgements: %d failures\n", errors);
	return errors ? 1 : 0;
}
