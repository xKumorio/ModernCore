// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "cef_host_cap.h"

#include "log.h"
#include "patch.h"

#include <atomic>
#include <string.h>

namespace mc {

namespace {

constexpr size_t kCefImageHeaderBytes = 0x1000u;
constexpr const char *kCefSection = "UPX0";

// 0 = nothing started, 1 = worker running, 2 = finished (patched or refused). OnMainDeviceReady can fire
// again after a device loss, and a second scan of the same image would race the first one's writes.
std::atomic<uint32_t> g_cefCapState{ 0u };

struct LocalReader
{
	bool operator()(uint64_t addr, uint8_t *dst, size_t len) const
	{
		if (!dst || len == 0u)
			return false;
		const void *src = reinterpret_cast<const void *>(static_cast<uintptr_t>(addr));
		return IsReadableRange(src, len) && SafeReadBytes(src, dst, len);
	}
};

// Goes through PatchBytes so the write uses the same protection/write/flush path as every other patch in
// the plugin, and then reads the bytes back: PatchBytes reports that it wrote, not that the memory holds
// what it wrote.
SiteResult WriteSite(uintptr_t at, const void *expect, const void *bytes, size_t len)
{
	const LocalReader read{};
	uint8_t check[kCefCapMaxPatch]{};
	if (!read(at, check, len))
		return SiteResult::kWrite;
	if (memcmp(check, bytes, len) == 0)
		return SiteResult::kOk; // nothing to do: the site already holds these bytes
	if (!PatchBytes(at, expect, bytes, len))
		return SiteResult::kWrite;
	if (!read(at, check, len) || memcmp(check, bytes, len) != 0)
		return SiteResult::kVerify;
	return SiteResult::kOk;
}

void Finish() { g_cefCapState.store(2u, std::memory_order_release); }

DWORD WINAPI CefCapWorker(LPVOID)
{
	const HMODULE loader = GetModuleHandleA("loader.dll");
	if (!loader) {
		LogInfo("CefHostCap: headers: loader.dll is not loaded, nothing patched");
		Finish();
		return 0u;
	}
	const uintptr_t base = reinterpret_cast<uintptr_t>(loader);
	const LocalReader read{};
	uint8_t headers[kCefImageHeaderBytes]{};
	if (!read(base, headers, sizeof(headers))) {
		LogWarn("CefHostCap: headers: loader.dll at 0x%08X is unreadable, nothing patched",
		        static_cast<unsigned>(base));
		Finish();
		return 0u;
	}
	PeImageInfo info{};
	uint32_t va = 0u, vsize = 0u;
	const PeVerdict verdict = ReadPeSection(headers, sizeof(headers), kCefSection, va, vsize, info);
	if (verdict != PeVerdict::kOk) {
		LogWarn("CefHostCap: headers: loader.dll section %s rejected (%s), nothing patched",
		        kCefSection, PeVerdictName(verdict));
		Finish();
		return 0u;
	}
	const uintptr_t start = base + va;
	LogInfo("CefHostCap: headers: loader.dll %s at 0x%08X size %u, image %u bytes, stamp %08X",
	        kCefSection, static_cast<unsigned>(start), vsize, info.sizeOfImage, info.timeDateStamp);

	// Every site is located before the first write: a half-applied cap is harder to notice than a refused
	// one, and the sites have to agree on the same limit.
	uintptr_t sites[kCefCapSiteCount]{};
	bool alreadyPatched[kCefCapSiteCount]{};
	for (size_t i = 0; i < kCefCapSiteCount; ++i) {
		ScanHit hit{};
		const ScanVerdict found = FindUniquePatch(start, vsize, kCefCapPatches[i], read, hit);
		if (found == ScanVerdict::kAmbiguous) {
			LogWarn("CefHostCap: scan: loader.dll %s has two matches of the clamp (bytes=%u), refusing to"
			        " guess which site to patch", kCefSection, static_cast<unsigned>(kCefCapPatches[i].len));
			Finish();
			return 0u;
		}
		if (found == ScanVerdict::kNotFound) {
			LogInfo("CefHostCap: scan: loader.dll %s has no match of the %u-byte clamp #%u (launcher build"
			        " differs?)", kCefSection, static_cast<unsigned>(kCefCapPatches[i].len),
			        static_cast<unsigned>(i));
			Finish();
			return 0u;
		}
		sites[i] = static_cast<uintptr_t>(hit.at);
		alreadyPatched[i] = hit.alreadyPatched;
	}

	const auto already = [&](size_t i) { return alreadyPatched[i]; };
	const auto apply = [&](size_t i, bool revert) {
		const CodePatch &p = kCefCapPatches[i];
		const SiteResult r = WriteSite(sites[i], revert ? p.to : p.from, revert ? p.from : p.to, p.len);
		if (r != SiteResult::kOk)
			LogWarn("CefHostCap: %s: loader.dll at 0x%08X (%s)", revert ? "rollback" : "write",
			        static_cast<unsigned>(sites[i]), SiteResultName(r));
		return r;
	};
	const ApplyStats stats = ApplySites(kCefCapSiteCount, already, apply);

	if (!stats.complete) {
		if (stats.revertFailures > 0u)
			LogWarn("CefHostCap: rollback: %u of %u sites did not return to their original bytes - restart"
			        " the game before the next attempt", static_cast<unsigned>(stats.revertFailures),
			        static_cast<unsigned>(stats.reverted + stats.revertFailures));
		else
			LogWarn("CefHostCap: write: loader.dll at 0x%08X (%s), %u sites reverted cleanly, cap unchanged",
			        static_cast<unsigned>(sites[stats.failedAt]), SiteResultName(stats.failReason),
			        static_cast<unsigned>(stats.reverted));
		Finish();
		return 0u;
	}

	LogInfo("CefHostCap: done: loader.dll cap 144 -> 1000, %u sites written, %u already patched",
	        static_cast<unsigned>(stats.patched), static_cast<unsigned>(stats.skipped));
	Finish();
	return 0u;
}

} // namespace

void InstallCefHostCap()
{
	if (g_cefCapState.exchange(1u, std::memory_order_acq_rel) != 0u) {
		LogInfo("CefHostCap: worker already started, ignoring the repeated request");
		return;
	}
	// Not from DllMain: no thread may be started under the loader lock, and the loader has to be fully
	// mapped before its UPX0 section is worth reading.
	HANDLE worker = CreateThread(nullptr, 0u, &CefCapWorker, nullptr, 0u, nullptr);
	if (worker) {
		CloseHandle(worker);
		return;
	}
	LogWarn("CefHostCap: cannot start the worker, error %lu", GetLastError());
	g_cefCapState.store(0u, std::memory_order_release);
}

} // namespace mc
