// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "auto_updater.h"

#include "config.h"
#include "log.h"
#include "samp_detect.h"
#include "sentinel.h"

#include <windows.h>
#include <bcrypt.h>
#include <intrin.h>
#include <winhttp.h>

#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

namespace mc {
namespace {

constexpr wchar_t kUpdateHost[]        = L"46.138.253.157";
constexpr INTERNET_PORT kUpdatePort    = 8765;
constexpr wchar_t kVersionPath[]       = L"/api/version";
constexpr wchar_t kDownloadPath[]      = L"/api/download/ModernCore.asi";
constexpr size_t   kMaxVersionJsonBytes = 16u * 1024u;
constexpr size_t   kMaxBinaryBytes      = 16u * 1024u * 1024u;
constexpr size_t   kMinBinaryBytes      = 32u * 1024u;
// Build generation for remote kill-switch:
// - Gen 1 (all old builds) read legacy "enabled": false -> stay permanently disabled.
// - Gen 2+ (this build & all newer builds) require "gate_enabled": true AND kBuildGateGen >= min_gen.
constexpr uint32_t kBuildGateGen        = 2u;
constexpr DWORD    kBootGateTimeoutMs   = 3000u;
constexpr DWORD    kGateHeartbeatMs     = 60000u;
constexpr bool     kFailClosedBetaGate  = true;

std::atomic<bool> g_started{false};
std::atomic<bool> g_busy{false};
std::atomic<bool> g_updatedThisSession{false};
std::atomic<int>  g_bootGateState{0}; // 0 = pending, 1 = allowed, -1 = denied
std::atomic<bool> g_prefetchStarted{false};
std::atomic<bool> g_shutdownReq{false};
INIT_ONCE         g_syncInitOnce = INIT_ONCE_STATIC_INIT;
HANDLE            g_gateDoneEv     = nullptr;
HANDLE            g_stopEv         = nullptr;
HANDLE            g_prefetchThread = nullptr;
HANDLE            g_bgThread       = nullptr;

SRWLOCK g_chatLock = SRWLOCK_INIT;
std::string g_pendingChat;
std::atomic<bool> g_hasPendingChat{false};

#if !defined(MC_HWID_LOCK_HASH) && !defined(MC_OFFLINE_BUILD)
BOOL CALLBACK InitGateSyncOnce(PINIT_ONCE, PVOID, PVOID *)
{
	g_gateDoneEv = CreateEventA(nullptr, TRUE, FALSE, nullptr);
	g_stopEv     = CreateEventA(nullptr, TRUE, FALSE, nullptr);
	return TRUE;
}

void EnsureGateSyncObjects()
{
	InitOnceExecuteOnce(&g_syncInitOnce, InitGateSyncOnce, nullptr, nullptr);
}

void SetPendingChat(const char *msg)
{
	AcquireSRWLockExclusive(&g_chatLock);
	g_pendingChat = msg ? msg : "";
	g_hasPendingChat.store(!g_pendingChat.empty(), std::memory_order_release);
	ReleaseSRWLockExclusive(&g_chatLock);
}

bool Sha256Hex(const uint8_t *data, size_t len, char outHex[65])
{
	outHex[0] = '\0';
	BCRYPT_ALG_HANDLE hAlg = nullptr;
	BCRYPT_HASH_HANDLE hHash = nullptr;
	bool ok = false;

	if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
		DWORD objLen = 0, cbData = 0;
		if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen),
		                      sizeof(objLen), &cbData, 0) == 0 && objLen > 0) {
			std::vector<uint8_t> hashObj(objLen);
			if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0) == 0) {
				if (len == 0 || BCryptHashData(hHash, const_cast<PUCHAR>(data),
				                               static_cast<ULONG>(len), 0) == 0) {
					uint8_t digest[32]{};
					if (BCryptFinishHash(hHash, digest, sizeof(digest), 0) == 0) {
						static const char kHex[] = "0123456789abcdef";
						for (int i = 0; i < 32; ++i) {
							outHex[i * 2]     = kHex[(digest[i] >> 4) & 0xF];
							outHex[i * 2 + 1] = kHex[digest[i] & 0xF];
						}
						outHex[64] = '\0';
						ok = true;
					}
				}
				BCryptDestroyHash(hHash);
			}
		}
		BCryptCloseAlgorithmProvider(hAlg, 0);
	}
	return ok;
}

bool ReadWholeFile(const char *path, std::vector<uint8_t> &out, size_t maxBytes)
{
	out.clear();
	HANDLE hf = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hf == INVALID_HANDLE_VALUE)
		return false;
	LARGE_INTEGER sz{};
	bool ok = false;
	if (GetFileSizeEx(hf, &sz) && sz.QuadPart > 0 && static_cast<uint64_t>(sz.QuadPart) <= maxBytes) {
		out.resize(static_cast<size_t>(sz.QuadPart));
		DWORD got = 0;
		if (ReadFile(hf, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size())
			ok = true;
		else
			out.clear();
	}
	CloseHandle(hf);
	return ok;
}

bool WriteWholeFile(const char *path, const uint8_t *data, size_t len)
{
	HANDLE hf = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hf == INVALID_HANDLE_VALUE)
		return false;
	DWORD written = 0;
	const BOOL ok = WriteFile(hf, data, static_cast<DWORD>(len), &written, nullptr);
	FlushFileBuffers(hf);
	CloseHandle(hf);
	return ok && written == len;
}

bool HttpGetWithAccess(DWORD accessType, const wchar_t *path, std::vector<uint8_t> &out,
                       size_t maxBytes, DWORD &outStatus, DWORD &outErr, DWORD timeoutMs)
{
	out.clear();
	outStatus = 0;
	outErr    = 0;
	HINTERNET hSess = WinHttpOpen(L"ModernCoreUpdater/2.0", accessType,
	                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSess) { outErr = GetLastError(); return false; }
	const int t = static_cast<int>(timeoutMs);
	WinHttpSetTimeouts(hSess, t, t, t, t);

	HINTERNET hConn = WinHttpConnect(hSess, kUpdateHost, kUpdatePort, 0);
	HINTERNET hReq  = hConn ? WinHttpOpenRequest(hConn, L"GET", path, nullptr,
	                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
	bool ok = false;
	if (hReq) {
		if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
		                       WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
		    WinHttpReceiveResponse(hReq, nullptr)) {
			DWORD statusSize = sizeof(outStatus);
			WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			                    WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &statusSize, WINHTTP_NO_HEADER_INDEX);
			if (outStatus == 200u) {
				ok = true;
				for (;;) {
					DWORD avail = 0;
					if (!WinHttpQueryDataAvailable(hReq, &avail)) { ok = false; outErr = GetLastError(); break; }
					if (avail == 0) break;
					if (out.size() + avail > maxBytes) { ok = false; break; }
					const size_t prev = out.size();
					out.resize(prev + avail);
					DWORD got = 0;
					if (!WinHttpReadData(hReq, out.data() + prev, avail, &got)) { ok = false; outErr = GetLastError(); break; }
					out.resize(prev + got);
				}
			}
		} else {
			outErr = GetLastError();
		}
		WinHttpCloseHandle(hReq);
	} else {
		outErr = GetLastError();
	}
	if (hConn) WinHttpCloseHandle(hConn);
	WinHttpCloseHandle(hSess);
	if (!ok) out.clear();
	return ok;
}

bool HttpGet(const wchar_t *path, std::vector<uint8_t> &out, size_t maxBytes, DWORD &outStatus, DWORD timeoutMs = 4000u)
{
	DWORD err = 0;
	// Direct IPv4 first (immune to stale/broken Windows HTTP proxy), then fall back to system/VPN proxy.
	if (HttpGetWithAccess(WINHTTP_ACCESS_TYPE_NO_PROXY, path, out, maxBytes, outStatus, err, timeoutMs))
		return true;
	if (outStatus == 0u) {
		DWORD err2 = 0;
		if (HttpGetWithAccess(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, path, out, maxBytes, outStatus, err2, timeoutMs))
			return true;
		LogWarn("AutoUpdater: HTTP GET failed (directErr=%lu, proxyErr=%lu)",
		        static_cast<unsigned long>(err), static_cast<unsigned long>(err2));
	}
	return false;
}

bool ExtractJsonString(const std::string &json, const char *key, std::string &out)
{
	out.clear();
	std::string pat = "\"";
	pat += key;
	pat += "\"";
	size_t p = json.find(pat);
	if (p == std::string::npos) return false;
	p = json.find(':', p + pat.size());
	if (p == std::string::npos) return false;
	++p;
	while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
	if (p >= json.size() || json[p] != '"') return false;
	++p;
	while (p < json.size()) {
		char c = json[p++];
		if (c == '\\' && p < json.size()) {
			out.push_back(json[p++]);
			continue;
		}
		if (c == '"') return true;
		out.push_back(c);
	}
	return false;
}

bool ExtractJsonUint(const std::string &json, const char *key, uint64_t &out)
{
	out = 0;
	std::string pat = "\"";
	pat += key;
	pat += "\"";
	size_t p = json.find(pat);
	if (p == std::string::npos) return false;
	p = json.find(':', p + pat.size());
	if (p == std::string::npos) return false;
	++p;
	while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
	if (p >= json.size() || json[p] < '0' || json[p] > '9') return false;
	out = _strtoui64(json.c_str() + p, nullptr, 10);
	return true;
}

bool ExtractJsonBool(const std::string &json, const char *key, bool &out)
{
	std::string pat = "\"";
	pat += key;
	pat += "\"";
	size_t p = json.find(pat);
	if (p == std::string::npos) return false;
	p = json.find(':', p + pat.size());
	if (p == std::string::npos) return false;
	++p;
	while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
	if (p + 4 <= json.size() && json.compare(p, 4, "true") == 0)  { out = true;  return true; }
	if (p + 5 <= json.size() && json.compare(p, 5, "false") == 0) { out = false; return true; }
	return false;
}

enum class GateCheckStatus {
	kAllowed,
	kDeniedByServer,
	kNetworkError,
};

GateCheckStatus FetchRemoteGate(std::string &outJson, uint64_t &outMinGen, DWORD &outStatus, DWORD timeoutMs)
{
	outJson.clear();
	outMinGen = ~0ull;
	outStatus = 0;

	std::vector<uint8_t> verBytes;
	if (!HttpGet(kVersionPath, verBytes, kMaxVersionJsonBytes, outStatus, timeoutMs))
		return GateCheckStatus::kNetworkError;

	outJson.assign(reinterpret_cast<const char *>(verBytes.data()), verBytes.size());

	// Fail-closed Gen 2+ gate: requires explicit "gate_enabled": true AND kBuildGateGen >= min_gen.
	bool gateEnabled = false;
	uint64_t minGen  = ~0ull;
	const bool hasGate = ExtractJsonBool(outJson, "gate_enabled", gateEnabled);
	const bool hasMin  = ExtractJsonUint(outJson, "min_gen", minGen);
	outMinGen = minGen;
	if (!hasGate || !gateEnabled || !hasMin || static_cast<uint64_t>(kBuildGateGen) < minGen)
		return GateCheckStatus::kDeniedByServer;
	return GateCheckStatus::kAllowed;
}

void EvaluateBootGateOnce()
{
	if (g_bootGateState.load(std::memory_order_acquire) != 0)
		return;

	std::string verJson;
	uint64_t minGen = 0;
	DWORD status    = 0;
	const GateCheckStatus res = FetchRemoteGate(verJson, minGen, status, kBootGateTimeoutMs);
	if (res == GateCheckStatus::kAllowed) {
		if (SentinelIsRemoteDisabled())
			SentinelSetRemoteDisabled(false);
		g_bootGateState.store(1, std::memory_order_release);
		LogInfo("RemoteGate: verified OK (gen=%u >= min_gen=%llu)", kBuildGateGen, static_cast<unsigned long long>(minGen));
	} else {
		SentinelSetRemoteDisabled(true);
		g_bootGateState.store(-1, std::memory_order_release);
		if (res == GateCheckStatus::kDeniedByServer) {
			LogWarn("RemoteGate: build disabled by developer (gen=%u, min_gen=%llu) -> staying passive (L1)",
			        kBuildGateGen, static_cast<unsigned long long>(minGen));
		} else {
			LogWarn("RemoteGate: fail-closed offline/unreachable (HTTP %lu) -> staying passive (L1)",
			        static_cast<unsigned long>(status));
		}
	}
	if (g_gateDoneEv)
		SetEvent(g_gateDoneEv);
}

DWORD WINAPI BootGatePrefetchProc(LPVOID)
{
	EvaluateBootGateOnce();
	return 0;
}

void RunOptionalAutoUpdate(const std::string &verJson, bool manual)
{
	bool autoUpdateAllowed = false;
	ExtractJsonBool(verJson, "auto_update", autoUpdateAllowed);
	uint64_t remoteBuildGen = 0;
	ExtractJsonUint(verJson, "build_gen", remoteBuildGen);

	// Never downgrade or overwrite local/test builds unless server explicitly enables auto_update for gen >= ours.
	if (!autoUpdateAllowed || remoteBuildGen < static_cast<uint64_t>(kBuildGateGen)) {
		if (manual)
			SetPendingChat("{FF6EC7}<ModernCore> {A8FFB0}Build verified OK {CCCCCC}(test channel, auto-update off)");
		return;
	}

	const char *asiPath = PluginModulePath();
	if (!asiPath || asiPath[0] == '\0')
		return;

	std::vector<uint8_t> curBytes;
	char curSha[65]{};
	if (!ReadWholeFile(asiPath, curBytes, kMaxBinaryBytes) || !Sha256Hex(curBytes.data(), curBytes.size(), curSha)) {
		LogWarn("AutoUpdater: failed to hash local module '%s'", asiPath);
		if (manual) SetPendingChat("-> ModernCore: update check failed (local read error)");
		return;
	}
	curBytes.clear();

	std::string remoteVer, remoteSha, notes;
	uint64_t remoteSize = 0;
	if (!ExtractJsonString(verJson, "version", remoteVer) ||
	    !ExtractJsonString(verJson, "sha256", remoteSha) ||
	    !ExtractJsonUint(verJson, "size", remoteSize) ||
	    remoteSha.size() != 64u || remoteSize < kMinBinaryBytes || remoteSize > kMaxBinaryBytes) {
		LogWarn("AutoUpdater: malformed version.json");
		if (manual) SetPendingChat("-> ModernCore: update check failed (bad version.json)");
		return;
	}
	ExtractJsonString(verJson, "notes", notes);

	if (_stricmp(curSha, remoteSha.c_str()) == 0) {
		LogInfo("AutoUpdater: up to date (ver=%s)", remoteVer.c_str());
		if (manual) {
			char msg[160];
			if (g_updatedThisSession.load(std::memory_order_relaxed))
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> ModernCore: already updated to %s (restart game to apply)", remoteVer.c_str());
			else
				_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> ModernCore: up to date (%s)", remoteVer.c_str());
			SetPendingChat(msg);
		}
		return;
	}

	LogInfo("AutoUpdater: new build %s available (%llu B), downloading...",
	        remoteVer.c_str(), static_cast<unsigned long long>(remoteSize));
	std::vector<uint8_t> newBytes;
	DWORD status = 0;
	if (!HttpGet(kDownloadPath, newBytes, kMaxBinaryBytes, status, 5000u) ||
	    newBytes.size() != static_cast<size_t>(remoteSize) ||
	    newBytes.size() < 2u || newBytes[0] != 'M' || newBytes[1] != 'Z') {
		LogWarn("AutoUpdater: download failed or invalid binary (HTTP %lu, got %zu B)",
		        static_cast<unsigned long>(status), newBytes.size());
		if (manual) SetPendingChat("-> ModernCore: update download failed");
		return;
	}

	char newSha[65]{};
	if (!Sha256Hex(newBytes.data(), newBytes.size(), newSha) || _stricmp(newSha, remoteSha.c_str()) != 0) {
		LogWarn("AutoUpdater: SHA-256 mismatch (expected %.12s, got %.12s)", remoteSha.c_str(), newSha);
		if (manual) SetPendingChat("-> ModernCore: update aborted (SHA-256 mismatch)");
		return;
	}

	const std::string newPath = std::string(asiPath) + ".new";
	const std::string oldPath = std::string(asiPath) + ".old";
	if (!WriteWholeFile(newPath.c_str(), newBytes.data(), newBytes.size())) {
		LogWarn("AutoUpdater: failed to write '%s' (err=%lu)", newPath.c_str(), static_cast<unsigned long>(GetLastError()));
		if (manual) SetPendingChat("-> ModernCore: update failed (cannot write .new)");
		return;
	}

	DeleteFileA(oldPath.c_str());
	if (!MoveFileExA(asiPath, oldPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
		LogWarn("AutoUpdater: MoveFileEx(asi -> old) failed (err=%lu)", static_cast<unsigned long>(GetLastError()));
		DeleteFileA(newPath.c_str());
		if (manual) SetPendingChat("-> ModernCore: update failed (file locked)");
		return;
	}
	if (!MoveFileExA(newPath.c_str(), asiPath, MOVEFILE_REPLACE_EXISTING)) {
		LogWarn("AutoUpdater: MoveFileEx(new -> asi) failed (err=%lu), rolling back", static_cast<unsigned long>(GetLastError()));
		MoveFileExA(oldPath.c_str(), asiPath, MOVEFILE_REPLACE_EXISTING);
		DeleteFileA(newPath.c_str());
		if (manual) SetPendingChat("-> ModernCore: update failed (rolled back)");
		return;
	}

	g_updatedThisSession.store(true, std::memory_order_release);
	LogInfo("AutoUpdater: successfully updated to %s (%zu B). Restart game to apply.",
	        remoteVer.c_str(), newBytes.size());

	char msg[224];
	if (!notes.empty()) {
		if (notes.size() > 64u) notes.resize(64u);
		_snprintf_s(msg, sizeof(msg), _TRUNCATE,
		            "{FF6EC7}<ModernCore> {FFFFFF}Updated to {A8FFB0}%s {CCCCCC}(%s) - restart game to apply!",
		            remoteVer.c_str(), notes.c_str());
	} else {
		_snprintf_s(msg, sizeof(msg), _TRUNCATE,
		            "{FF6EC7}<ModernCore> {FFFFFF}Updated to {A8FFB0}%s {CCCCCC}- restart game to apply!",
		            remoteVer.c_str());
	}
	SetPendingChat(msg);
}

DWORD WINAPI ManualCheckWorkerProc(LPVOID)
{
	std::string verJson;
	uint64_t minGen = 0;
	DWORD status    = 0;
	const GateCheckStatus res = FetchRemoteGate(verJson, minGen, status, 4000u);
	if (res == GateCheckStatus::kDeniedByServer) {
		SentinelSetRemoteDisabled(true);
		LogWarn("RemoteGate: disabled by developer during manual check (gen=%u, min_gen=%llu)",
		        kBuildGateGen, static_cast<unsigned long long>(minGen));
		SetPendingChat("{FF6EC7}<ModernCore> {FF6666}Build disabled by developer. Official release: t.me/softik_inquisitor");
	} else if (res == GateCheckStatus::kNetworkError) {
		char msg[128];
		_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> ModernCore: server unreachable (HTTP %lu)",
		            static_cast<unsigned long>(status));
		SetPendingChat(msg);
	} else {
		RunOptionalAutoUpdate(verJson, true);
	}
	g_busy.store(false, std::memory_order_release);
	return 0;
}

DWORD WINAPI HeartbeatWorkerProc(LPVOID)
{
	if (g_stopEv && WaitForSingleObject(g_stopEv, 2000u) == WAIT_OBJECT_0)
		return 0;

	uint32_t netFailStreak = 0u;
	bool firstPass         = true;
	while (!g_shutdownReq.load(std::memory_order_acquire)) {
		std::string verJson;
		uint64_t minGen = 0;
		DWORD status    = 0;
		const GateCheckStatus res = FetchRemoteGate(verJson, minGen, status, 3500u);
		if (g_shutdownReq.load(std::memory_order_acquire))
			break;

		if (res == GateCheckStatus::kDeniedByServer) {
			SentinelSetRemoteDisabled(true);
			LogWarn("RemoteGate: live kill-switch ENGAGED (gen=%u, min_gen=%llu) -> plugin disabled",
			        kBuildGateGen, static_cast<unsigned long long>(minGen));
			SetPendingChat("{FF6EC7}<ModernCore> {FF6666}Build disabled by developer. Official release: t.me/softik_inquisitor");
			break;
		}
		if (res == GateCheckStatus::kNetworkError) {
			if (kFailClosedBetaGate && ++netFailStreak >= 2u) {
				SentinelSetRemoteDisabled(true);
				LogWarn("RemoteGate: lost server connection (%u checks, HTTP %lu) -> plugin disabled",
				        netFailStreak, static_cast<unsigned long>(status));
				SetPendingChat("{FF6EC7}<ModernCore> {FF6666}Online verification lost. Official release: t.me/softik_inquisitor");
				break;
			}
		} else {
			netFailStreak = 0u;
			if (firstPass)
				RunOptionalAutoUpdate(verJson, false);
		}
		firstPass = false;

		if (!g_stopEv || WaitForSingleObject(g_stopEv, kGateHeartbeatMs) == WAIT_OBJECT_0)
			break;
	}
	return 0;
}
#elif defined(MC_HWID_LOCK_HASH)
std::string NormalizeHwidPart(const char *raw)
{
	if (!raw) return {};
	size_t n = strlen(raw);
	size_t s = 0;
	while (s < n && static_cast<unsigned char>(raw[s]) <= ' ') ++s;
	while (n > s && static_cast<unsigned char>(raw[n - 1]) <= ' ') --n;
	std::string out;
	out.reserve(n - s);
	for (size_t i = s; i < n; ++i) {
		char c = raw[i];
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		out.push_back(c);
	}
	return out;
}

uint64_t ComputeLocalHwidHash()
{
	char mg[128] = {};
	HKEY hk = nullptr;
	if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ | KEY_WOW64_64KEY, &hk) != ERROR_SUCCESS)
		RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Cryptography", 0, KEY_READ, &hk);
	if (hk) {
		DWORD typ = 0, sz = static_cast<DWORD>(sizeof(mg) - 1);
		if (RegQueryValueExA(hk, "MachineGuid", nullptr, &typ, reinterpret_cast<LPBYTE>(mg), &sz) != ERROR_SUCCESS)
			mg[0] = '\0';
		mg[sizeof(mg) - 1] = '\0';
		RegCloseKey(hk);
	}
	char cpu[49] = {};
	int regs[4] = {};
	__cpuid(regs, static_cast<int>(0x80000000u));
	if (static_cast<unsigned>(regs[0]) >= 0x80000004u) {
		for (int i = 0; i < 3; ++i) {
			__cpuid(regs, static_cast<int>(0x80000002u + static_cast<unsigned>(i)));
			memcpy(cpu + i * 16, regs, 16);
		}
	}
	const std::string key = NormalizeHwidPart(mg) + "|" + NormalizeHwidPart(cpu);
	uint64_t h = 14695981039346656037ULL;
	for (unsigned char b : key) {
		h ^= static_cast<uint64_t>(b);
		h *= 1099511628211ULL;
	}
	return h;
}
#endif

} // namespace

void RemoteGatePrefetchAsync()
{
#if defined(MC_HWID_LOCK_HASH) || defined(MC_OFFLINE_BUILD)
	return;
#else
	if (!kFailClosedBetaGate || g_bootGateState.load(std::memory_order_acquire) != 0)
		return;
	EnsureGateSyncObjects();
	if (g_prefetchStarted.exchange(true, std::memory_order_acq_rel))
		return;
	g_prefetchThread = CreateThread(nullptr, 0, BootGatePrefetchProc, nullptr, 0, nullptr);
	if (!g_prefetchThread) {
		g_prefetchStarted.store(false, std::memory_order_release);
	}
#endif
}

bool RemoteGateVerifyOnBoot()
{
#ifdef MC_OFFLINE_BUILD
	if (SentinelIsRemoteDisabled()) SentinelSetRemoteDisabled(false);
	if (g_bootGateState.exchange(1, std::memory_order_acq_rel) == 0)
		LogInfo("RemoteGate: offline build (server check disabled)");
	return true;
#elif defined(MC_HWID_LOCK_HASH)
	const int cur = g_bootGateState.load(std::memory_order_acquire);
	if (cur != 0) return cur > 0;
	const uint64_t h = ComputeLocalHwidHash();
	if (h == static_cast<uint64_t>(MC_HWID_LOCK_HASH)) {
		if (SentinelIsRemoteDisabled()) SentinelSetRemoteDisabled(false);
		g_bootGateState.store(1, std::memory_order_release);
		LogInfo("RemoteGate: offline HWID lock verified OK");
		return true;
	}
	SentinelSetRemoteDisabled(true);
	g_bootGateState.store(-1, std::memory_order_release);
	LogWarn("RemoteGate: HWID mismatch -> staying passive (L1)");
	return false;
#else
	if (!kFailClosedBetaGate)
		return true;
	const int cur = g_bootGateState.load(std::memory_order_acquire);
	if (cur != 0)
		return cur > 0;

	EnsureGateSyncObjects();
	RemoteGatePrefetchAsync();
	if (g_gateDoneEv) {
		if (WaitForSingleObject(g_gateDoneEv, kBootGateTimeoutMs * 2u + 500u) == WAIT_OBJECT_0)
			return g_bootGateState.load(std::memory_order_acquire) > 0;
	} else {
		EvaluateBootGateOnce();
		return g_bootGateState.load(std::memory_order_acquire) > 0;
	}
	// Timed out waiting for server -> fail-closed.
	SentinelSetRemoteDisabled(true);
	g_bootGateState.store(-1, std::memory_order_release);
	LogWarn("RemoteGate: boot verification timed out -> staying passive (L1)");
	return false;
#endif
}

void AutoUpdaterStart()
{
#if defined(MC_HWID_LOCK_HASH) || defined(MC_OFFLINE_BUILD)
	return;
#else
	if (g_started.exchange(true, std::memory_order_acq_rel))
		return;

	const char *asiPath = PluginModulePath();
	if (asiPath && asiPath[0] != '\0') {
		const std::string oldPath = std::string(asiPath) + ".old";
		if (DeleteFileA(oldPath.c_str()))
			LogInfo("AutoUpdater: cleaned up previous '%s'", oldPath.c_str());
		const std::string newPath = std::string(asiPath) + ".new";
		DeleteFileA(newPath.c_str());
	}

	EnsureGateSyncObjects();
	g_bgThread = CreateThread(nullptr, 0, HeartbeatWorkerProc, nullptr, 0, nullptr);
	if (g_bgThread)
		LogInfo("RemoteGate: live heartbeat started (gen=%u, interval=%lus)",
		        kBuildGateGen, static_cast<unsigned long>(kGateHeartbeatMs / 1000u));
#endif
}

void AutoUpdaterCheckNow()
{
#ifdef MC_OFFLINE_BUILD
	SendSampChatInfo("-> ModernCore: offline build");
	return;
#elif defined(MC_HWID_LOCK_HASH)
	SendSampChatInfo("-> ModernCore: offline personal build");
	return;
#else
	if (g_busy.exchange(true, std::memory_order_acq_rel)) {
		SendSampChatInfo("-> ModernCore: check already in progress...");
		return;
	}
	HANDLE ht = CreateThread(nullptr, 0, ManualCheckWorkerProc, nullptr, 0, nullptr);
	if (ht) {
		CloseHandle(ht);
	} else {
		g_busy.store(false, std::memory_order_release);
	}
#endif
}

void AutoUpdaterShutdown(bool processTerminating)
{
	g_shutdownReq.store(true, std::memory_order_release);
	if (g_stopEv)
		SetEvent(g_stopEv);
	if (g_bgThread) {
		if (!processTerminating)
			WaitForSingleObject(g_bgThread, 1000u);
		CloseHandle(g_bgThread);
		g_bgThread = nullptr;
	}
	if (g_prefetchThread) {
		if (!processTerminating)
			WaitForSingleObject(g_prefetchThread, 500u);
		CloseHandle(g_prefetchThread);
		g_prefetchThread = nullptr;
	}
	if (g_stopEv)     { CloseHandle(g_stopEv);     g_stopEv     = nullptr; }
	if (g_gateDoneEv) { CloseHandle(g_gateDoneEv); g_gateDoneEv = nullptr; }
}

void AutoUpdaterPollChatStatus()
{
	if (!g_hasPendingChat.load(std::memory_order_acquire))
		return;
	std::string msg;
	AcquireSRWLockExclusive(&g_chatLock);
	msg.swap(g_pendingChat);
	g_hasPendingChat.store(false, std::memory_order_release);
	ReleaseSRWLockExclusive(&g_chatLock);
	if (!msg.empty())
		SendSampChatInfo(msg.c_str());
}

} // namespace mc
