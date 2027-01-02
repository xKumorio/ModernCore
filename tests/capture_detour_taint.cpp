// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Standalone x86 test. Verifies per-entry D3D9 capture taint retention when a plugin hooks
// on top of an active capture DLL (e.g. Bandicam + SAMPFUNCS/MoonLoader, #533).
#include "gfx/capture_detour_policy.h"

#include <cstdio>

using mc::gfx::CaptureDetourTaint;

namespace {

int g_fail = 0;

void Check(bool ok, const char *msg)
{
	if (!ok) {
		++g_fail;
		std::printf("  FAIL: %s\n", msg);
	}
}

} // namespace

int main()
{
	std::puts("[capture_detour_taint]");
	CaptureDetourTaint taint{};

	constexpr uintptr_t kPresent  = 0x6A001000u;
	constexpr uintptr_t kReset    = 0x6A002000u;
	constexpr uintptr_t kEndScene = 0x6A003000u;
	constexpr uintptr_t kPlugin   = 0x71005000u;
	constexpr uintptr_t kBdcam    = 0x707E0000u;
	constexpr uintptr_t kObs      = 0x72000000u;

	Check(taint.Find(kPresent) == 0u, "fresh Present entry is untainted");

	// Bandicam hooks Present and Reset, leaving EndScene untouched for ImGui/SAMPFUNCS.
	taint.Record(kPresent, kBdcam);
	taint.Record(kReset, kBdcam);
	Check(taint.Find(kPresent) == kBdcam, "Present remembers bdcam32.dll taint");
	Check(taint.Find(kReset) == kBdcam, "Reset remembers bdcam32.dll taint");
	Check(taint.Find(kEndScene) == 0u, "untouched EndScene stays untainted");
	Check(taint.Find(kPlugin) == 0u, "pre-capture plugin entrypoint is not tainted");

	// Re-recording the same entry updates its owner in place instead of consuming a new slot.
	taint.Record(kPresent, kObs);
	Check(taint.Find(kPresent) == kObs, "re-recording entry updates capture owner");
	Check(taint.Find(kReset) == kBdcam, "other entries keep their owner");

	// Unloading bdcam clears only bdcam-tainted entries, preserving OBS taint on Present.
	taint.ClearModule(kBdcam);
	Check(taint.Find(kReset) == 0u, "unloading capture module clears its tainted entry");
	Check(taint.Find(kPresent) == kObs, "other capture module taint remains intact");

	// ClearAll wipes every slot cleanly.
	taint.ClearAll();
	Check(taint.Find(kPresent) == 0u, "ClearAll resets remaining slots");

	if (g_fail) {
		std::printf("[capture_detour_taint] %d failure(s)\n", g_fail);
		return 1;
	}
	std::puts("[capture_detour_taint] OK");
	return 0;
}
