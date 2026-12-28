// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #34 (Amazing Online /mc fse report #76964, #75630, #79512):
//   (A) Amazing Online (amazing.exe / aggmain.asi) strips WS_POPUP and WS_MINIMIZEBOX via
//       SetWindowLong(GWL_STYLE, 0x14000000) (frameless WS_OVERLAPPED), which bypassed the old
//       WM_STYLECHANGING guard (which only matched styles with WS_POPUP already set) and left
//       both Borderless Flip and FSE entry/exit with a stripped window style.
//   (B) Explicit user /mc fse / F12 menu toggles were dropped or stalled up to 500 ms by
//       m_fseRetryAfterMs (focus-loss bounce cooldown), visible in #76964 at 00:35:29-00:35:32.
//   (C) Preserves framed windowed mode (-old_window / WS_CAPTION), active DXGI FSE style control,
//       Issue #24 hybrid cross-adapter policy, and Issue #25 Alt+Tab focus bounce cooldown.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <windows.h>

#pragma comment(lib, "user32.lib")

#include "gfx/presenter_pace_policy.h"
#include "gfx/window_focus_policy.h"

namespace {

static_assert(mc::gfx::kWinStylePopup       == static_cast<uint32_t>(WS_POPUP),       "WS_POPUP mismatch");
static_assert(mc::gfx::kWinStyleMinimize    == static_cast<uint32_t>(WS_MINIMIZE),    "WS_MINIMIZE mismatch");
static_assert(mc::gfx::kWinStyleVisible     == static_cast<uint32_t>(WS_VISIBLE),     "WS_VISIBLE mismatch");
static_assert(mc::gfx::kWinStyleCaption     == static_cast<uint32_t>(WS_CAPTION),     "WS_CAPTION mismatch");
static_assert(mc::gfx::kWinStyleSysMenu     == static_cast<uint32_t>(WS_SYSMENU),     "WS_SYSMENU mismatch");
static_assert(mc::gfx::kWinStyleMinimizeBox == static_cast<uint32_t>(WS_MINIMIZEBOX), "WS_MINIMIZEBOX mismatch");
static_assert(mc::gfx::kWinExStyleTopMost   == static_cast<uint32_t>(WS_EX_TOPMOST),  "WS_EX_TOPMOST mismatch");
static_assert(mc::gfx::kWinExStyleToolWin   == static_cast<uint32_t>(WS_EX_TOOLWINDOW), "WS_EX_TOOLWINDOW mismatch");
static_assert(mc::gfx::kWinExStyleAppWin    == static_cast<uint32_t>(WS_EX_APPWINDOW),  "WS_EX_APPWINDOW mismatch");

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "[FAIL] ");
		vfprintf(stderr, fmt, ap);
		fprintf(stderr, "\n");
		va_end(ap);
	}
}

void TestAmazingStrippedPopupStyleGuard()
{
	using mc::gfx::SanitizeBorderlessExStyle;
	using mc::gfx::SanitizeBorderlessWindowStyle;

	// Case 1 (#76964 / #75630): Amazing Online strips WS_POPUP & WS_MINIMIZEBOX -> 0x14000000.
	const uint32_t amazingActive = static_cast<uint32_t>(WS_VISIBLE | WS_CLIPSIBLINGS);
	const uint32_t fixedActive   = SanitizeBorderlessWindowStyle(amazingActive, /*isUserWindowed=*/false, /*keepDxgiFse=*/false);
	Check(fixedActive == static_cast<uint32_t>(WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS | WS_MINIMIZEBOX),
	      "#76964 Amazing stripped style 0x%08X must restore WS_POPUP|WS_MINIMIZEBOX (got 0x%08X)",
	      amazingActive, fixedActive);

	// Case 2 (#76964 / #79512 / #74420): Minimized stripped style 0x34000000 -> must preserve WS_MINIMIZE & restore WS_POPUP|WS_MINIMIZEBOX.
	const uint32_t amazingMin = static_cast<uint32_t>(WS_MINIMIZE | WS_VISIBLE | WS_CLIPSIBLINGS);
	const uint32_t fixedMin   = SanitizeBorderlessWindowStyle(amazingMin, false, false);
	Check(fixedMin == static_cast<uint32_t>(WS_POPUP | WS_MINIMIZE | WS_VISIBLE | WS_CLIPSIBLINGS | WS_MINIMIZEBOX),
	      "#76964/#79512 minimized stripped style 0x%08X must restore WS_POPUP|WS_MINIMIZEBOX (got 0x%08X)",
	      amazingMin, fixedMin);

	// Case 3: GTA:SA osw.cpp raw WS_POPUP|WS_SYSMENU -> must keep WS_POPUP|WS_MINIMIZEBOX and drop WS_SYSMENU (Alt+key beep).
	const uint32_t gtaPopup = static_cast<uint32_t>(WS_POPUP | WS_SYSMENU | WS_VISIBLE);
	const uint32_t fixedGta = SanitizeBorderlessWindowStyle(gtaPopup, false, false);
	Check((fixedGta & WS_POPUP) != 0 && (fixedGta & WS_MINIMIZEBOX) != 0 && (fixedGta & WS_SYSMENU) == 0,
	      "GTA raw WS_POPUP|WS_SYSMENU must drop WS_SYSMENU and keep WS_POPUP|WS_MINIMIZEBOX (got 0x%08X)", fixedGta);

	// Case 4: Active DXGI FSE (keepDxgiFse=true) -> MUST NOT interfere with DXGI's own style/TOPMOST transitions.
	const uint32_t dxgiStyle = SanitizeBorderlessWindowStyle(amazingActive, false, /*keepDxgiFse=*/true);
	Check(dxgiStyle == amazingActive, "keepDxgiFse=true must leave GWL_STYLE untouched (got 0x%08X)", dxgiStyle);
	const uint32_t dxgiEx = SanitizeBorderlessExStyle(static_cast<uint32_t>(WS_EX_APPWINDOW | WS_EX_TOPMOST), /*keepDxgiFse=*/true);
	Check((dxgiEx & WS_EX_TOPMOST) != 0, "keepDxgiFse=true must leave WS_EX_TOPMOST untouched (got 0x%08X)", dxgiEx);

	// Case 5: Framed windowed mode (-old_window / Alt+Enter / WS_CAPTION) -> MUST remain untouched.
	const uint32_t framedStyle = static_cast<uint32_t>(WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE);
	Check(SanitizeBorderlessWindowStyle(framedStyle, false, false) == framedStyle,
	      "Framed WS_CAPTION window must never receive WS_POPUP");
	Check(SanitizeBorderlessWindowStyle(amazingActive, /*isUserWindowed=*/true, false) == amazingActive,
	      "isUserWindowed=true must leave custom windowed style untouched");

	// Case 6: Non-FSE extended style drops TOPMOST/TOOLWINDOW and ensures APPWINDOW for taskbar tab.
	const uint32_t badEx   = static_cast<uint32_t>(WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
	const uint32_t fixedEx = SanitizeBorderlessExStyle(badEx, /*keepDxgiFse=*/false);
	Check(fixedEx == static_cast<uint32_t>(WS_EX_APPWINDOW),
	      "Borderless GWL_EXSTYLE must drop TOPMOST|TOOLWINDOW and set APPWINDOW (got 0x%08X)", fixedEx);
}

void TestExplicitFseToggleBypassesBounceCooldown()
{
	using mc::gfx::ComputeFseExitCooldownMs;
	using mc::gfx::ShouldClearFseCooldownOnUnfocused;
	using mc::gfx::ShouldThrottleFseEnter;

	// Case 1 (#76964 00:35:29-00:35:32): User explicitly disables FSE (cfgFseStillEnabled=false) then re-enables 150 ms later.
	// Explicit disable MUST NOT arm a 500 ms cooldown, and explicit toggle ON MUST NOT be throttled!
	const uint64_t tExit = 10000ull;
	const uint64_t cdUserOff = ComputeFseExitCooldownMs(/*forceExit=*/false, /*cfgFseStillEnabled=*/false, tExit);
	Check(cdUserOff == 0ull,
	      "#76964 explicit user FSE OFF must not arm 500ms retry cooldown (got %llu)",
	      static_cast<unsigned long long>(cdUserOff));
	Check(!ShouldThrottleFseEnter(/*want=*/true, /*curFs=*/false, /*forceCheck=*/false,
	                              /*cfgToggledOn=*/true, tExit + 150ull, tExit + 500ull),
	      "#76964 explicit user FSE ON toggle must engage immediately without 500ms cooldown delay");

	// Case 2 (#25 & Amazing Alt+Tab bounce protection): BOTH focus-loss exit (forceExit=false) AND
	// OnFullscreenDeactivated(forceExit=true) while cfgFseStillEnabled=true MUST arm the 500 ms settle cooldown,
	// and unfocused ticks MUST NOT wipe it before it expires.
	const uint64_t cdFocusLoss = ComputeFseExitCooldownMs(/*forceExit=*/false, /*cfgFseStillEnabled=*/true, tExit);
	const uint64_t cdForceExit = ComputeFseExitCooldownMs(/*forceExit=*/true, /*cfgFseStillEnabled=*/true, tExit);
	Check(cdFocusLoss == tExit + 500ull,
	      "Focus-loss FSE exit must keep 500ms bounce cooldown (got %llu)",
	      static_cast<unsigned long long>(cdFocusLoss));
	Check(cdForceExit == tExit + 500ull,
	      "OnFullscreenDeactivated(forceExit=true) with FSE still enabled must arm 500ms cooldown (got %llu)",
	      static_cast<unsigned long long>(cdForceExit));
	Check(!ShouldClearFseCooldownOnUnfocused(/*cfgFseStillEnabled=*/true, /*userWindowed=*/false, cdForceExit),
	      "Unfocused frame must not wipe an active 500ms FSE exit cooldown");
	Check(ShouldClearFseCooldownOnUnfocused(/*cfgFseStillEnabled=*/true, /*userWindowed=*/false, UINT64_MAX),
	      "Unfocused Alt+Tab must still clear permanent external-overlay yield (UINT64_MAX)");
	Check(ShouldClearFseCooldownOnUnfocused(/*cfgFseStillEnabled=*/false, /*userWindowed=*/false, cdForceExit),
	      "Disabling FSE in config must clear any pending exit cooldown");
	Check(ShouldClearFseCooldownOnUnfocused(/*cfgFseStillEnabled=*/true, /*userWindowed=*/true, cdForceExit),
	      "Switching to user-windowed mode must clear any pending exit cooldown");
	Check(ShouldThrottleFseEnter(/*want=*/true, /*curFs=*/false, /*forceCheck=*/false,
	                             /*cfgToggledOn=*/false, tExit + 150ull, cdForceExit),
	      "Deferred restore (forceCheck=false) inside 500ms exit cooldown must remain throttled");
	Check(!ShouldThrottleFseEnter(/*want=*/true, /*curFs=*/false, /*forceCheck=*/false,
	                              /*cfgToggledOn=*/false, tExit + 500ull, cdForceExit),
	      "Automatic FSE re-entry must resume once cooldown expires");

	// Case 3: forceCheck=true (e.g. VSync recovery) still bypasses cooldown cleanly.
	Check(!ShouldThrottleFseEnter(/*want=*/true, /*curFs=*/false, /*forceCheck=*/true,
	                              /*cfgToggledOn=*/false, tExit + 50ull, cdFocusLoss),
	      "Explicit forceCheck=true must bypass cooldown");
}

void TestLiveHiddenHwndStyleRepairSmoke()
{
	// Headless-CI-safe live Win32 HWND smoke test (never shown, zero desktop disturbance).
	// Start as canonical borderless WS_POPUP|WS_MINIMIZEBOX, then simulate Amazing Online stripping both bits.
	HWND hwnd = CreateWindowExA(WS_EX_APPWINDOW, "STATIC", "mc_fse_style_test",
	                            WS_POPUP | WS_MINIMIZEBOX | WS_CLIPSIBLINGS, 0, 0, 320, 240,
	                            nullptr, nullptr, nullptr, nullptr);
	Check(hwnd != nullptr, "Live Win32 HWND creation for style repair smoke test must succeed");
	if (!hwnd) return;
	SetWindowLongA(hwnd, GWL_STYLE, static_cast<LONG>(WS_CLIPSIBLINGS));
	const uint32_t curSt = static_cast<uint32_t>(GetWindowLongA(hwnd, GWL_STYLE));
	Check((curSt & (WS_POPUP | WS_CAPTION)) == 0u,
	      "Simulated Amazing stripped HWND must lack WS_POPUP and WS_CAPTION (got 0x%08X)", curSt);
	const uint32_t fixSt = mc::gfx::SanitizeBorderlessWindowStyle(curSt, false, false);
	SetWindowLongA(hwnd, GWL_STYLE, static_cast<LONG>(fixSt));
	const uint32_t afterSt = static_cast<uint32_t>(GetWindowLongA(hwnd, GWL_STYLE));
	Check((afterSt & (WS_POPUP | WS_MINIMIZEBOX)) == static_cast<uint32_t>(WS_POPUP | WS_MINIMIZEBOX),
	      "Live Win32 HWND must retain WS_POPUP|WS_MINIMIZEBOX after style repair (got 0x%08X)", afterSt);
	DestroyWindow(hwnd);
}

void TestIssue24And25InvariantsIntact()
{
	// Verify Issue #24 cross-adapter hybrid policy still keeps Borderless Flip + Tearing on Optimus laptops.
	mc::gfx::ExclusiveFullscreenPolicyInput hybridIn{};
	hybridIn.wantConfigFse       = true;
	hybridIn.focused             = true;
	hybridIn.userWindowed        = false;
	hybridIn.crossAdapterDisplay = true;
	hybridIn.swapChainHasTearing = true;
	hybridIn.allowTearing        = true;
	Check(mc::gfx::EvaluateExclusiveFullscreenPolicy(hybridIn) == mc::gfx::FseModeAction::kKeepBorderlessFlipTearing,
	      "Issue #24 invariant: hybrid cross-adapter display must still keep Borderless Flip + Tearing");

	// Direct-wired desktop GPU (GTX 1060 in #76964) must still request kEnterExclusiveFullscreen.
	hybridIn.crossAdapterDisplay = false;
	Check(mc::gfx::EvaluateExclusiveFullscreenPolicy(hybridIn) == mc::gfx::FseModeAction::kEnterExclusiveFullscreen,
	      "Direct-wired GPU (#76964 GTX 1060) must request kEnterExclusiveFullscreen");
}

} // namespace

int main()
{
	TestAmazingStrippedPopupStyleGuard();
	TestExplicitFseToggleBypassesBounceCooldown();
	TestLiveHiddenHwndStyleRepairSmoke();
	TestIssue24And25InvariantsIntact();

	if (g_fails != 0) {
		fprintf(stderr, "fse_amazing_style_regression: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("[PASS] fse_amazing_style_regression: Issue #34 Amazing Online WS_POPUP guard & FSE toggle responsiveness verified\n");
	return 0;
}
