// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <string_view>

namespace mc {

constexpr bool IsPriorBootDiagnostic(std::string_view tag)
{
	return tag == "[AUTO-BOOT-FAIL]" || tag == "[AUTO-BOOT-L1]";
}

// Extracts the original "Build=<date> <time>" line from a persisted crash trace so next-boot
// uploads never misattribute an older build's crash to the newly installed binary (#276448, #340652).
inline std::string_view ExtractBuildFromCrashTrace(std::string_view trace) noexcept
{
	constexpr std::string_view kKey = "Build=";
	size_t pos = 0;
	while (pos < trace.size()) {
		const size_t nl = trace.find_first_of("\r\n", pos);
		const std::string_view line = (nl == trace.npos) ? trace.substr(pos) : trace.substr(pos, nl - pos);
		if (line.starts_with(kKey)) {
			const std::string_view val = line.substr(kKey.size());
			if (val.size() >= 8u && val.size() < 48u) {
				bool ok = true;
				for (char ch : val) {
					if (static_cast<unsigned char>(ch) < 0x20u || static_cast<unsigned char>(ch) >= 0x7Fu) {
						ok = false;
						break;
					}
				}
				if (ok) return val;
			}
		}
		if (nl == trace.npos) break;
		pos = trace.find_first_not_of("\r\n", nl);
	}
	return {};
}

// Returns true when an "[AUTO-CRASH] ... EIP=0x... (<mod>+0x...)" title names a concrete third-party
// module (not ModernCore and not unknown "?") so Boot Sentinel does not falsely demote ModernCore.
inline bool IsThirdPartyCrashTitle(std::string_view title) noexcept
{
	if (!title.starts_with("[AUTO-CRASH] ")) return false;
	const size_t open = title.find(" (");
	if (open == title.npos) return false;
	const size_t close = title.find(')', open + 2u);
	if (close == title.npos || close <= open + 2u) return false;
	const std::string_view inside = title.substr(open + 2u, close - (open + 2u));
	if (inside == "?" || inside.empty()) return false;
	const size_t plus = inside.find('+');
	const std::string_view mod = (plus == inside.npos) ? inside : inside.substr(0, plus);
	if (mod.empty()) return false;
	// Case-insensitive substring check for "moderncore".
	constexpr std::string_view kSelf = "moderncore";
	if (mod.size() >= kSelf.size()) {
		for (size_t i = 0; i + kSelf.size() <= mod.size(); ++i) {
			bool eq = true;
			for (size_t j = 0; j < kSelf.size(); ++j) {
				char c = mod[i + j];
				if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
				if (c != kSelf[j]) { eq = false; break; }
			}
			if (eq) return false;
		}
	}
	return true;
}

// Identifies deterministic Amazing Online process-exit bugs that fire before ExitProcess sets
// RtlDllShutdownInProgress:
//  1) aggmain.asi ESC-menu static UCRT exit(0) destroys std::unordered_set<ModelPreviewManager*>
//     before AmazingCef::Client (mov eax, [edx+4] with EAX=0, Addr in {0x04..0x3C step 8}).
//  2) azmp.dll /q CNetGame::~CNetGame nulls m_pPlayerPool before deleting m_pActorPool while
//     quit flag (azmp+0x26E878) is non-zero (ECX=0, Addr=0).
inline bool IsKnownAmazingExitCrash(uint32_t code, uint32_t faultAddr, uint32_t eax, uint32_t ecx, uint32_t edx,
                                    std::string_view location, const uint8_t *eipBytes3, bool azmpQuitFlagSet) noexcept
{
	if (code != 0xC0000005u) return false;
	if (location.find("aggmain.asi+") != location.npos) {
		if (eax == 0u && faultAddr == edx + 4u && (faultAddr & 7u) == 4u && faultAddr <= 0x3Cu &&
		    eipBytes3 && eipBytes3[0] == 0x8Bu && eipBytes3[1] == 0x42u && eipBytes3[2] == 0x04u)
			return true;
	}
	if (azmpQuitFlagSet && faultAddr == 0u && ecx == 0u && location.find("azmp.dll+") != location.npos)
		return true;
	return false;
}

struct CrashRecord {
	std::string_view title;
	std::string_view trace;
	bool ownsPending = false;
};

inline CrashRecord SelectCrashRecord(std::string_view summary, std::string_view pending, std::string_view log)
{
	constexpr std::string_view prefix = "[AUTO-CRASH] ";
	if (summary.starts_with("[AUTO-HANG] ")) return {summary, log};
	const auto marker = pending.substr(0, pending.find_first_of("\r\n"));
	if (summary.empty()) summary = marker;
	if (!summary.starts_with(prefix) || summary.size() <= prefix.size() || summary.size() >= 256)
		return {};

	// Legacy pending files held only a title. A later boot may have replaced the log with another crash.
	const auto signature = summary.substr(prefix.size());
	const size_t last = log.rfind("Code=0x");
	if (last != log.npos && log.substr(last).starts_with(signature) &&
	    log.substr(last + signature.size()).starts_with(" TID="))
		return {summary, log, marker == summary};
	if (marker == summary && pending.size() > marker.size()) {
		const size_t body = pending.find_first_not_of("\r\n", marker.size());
		if (body != pending.npos && pending.find(signature, body) != pending.npos)
			return {summary, pending.substr(body), true};
	}
	return {summary, summary, marker == summary};
}

} // namespace mc
