// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdint.h>

namespace mc::gfx {

enum class FseSyncAction : uint8_t {
	kNone = 0,
	kEnterFse,
	kExitFse,
	kCleanupImplicitExit,
	kYieldExternalOverlay,
};

// Tracks authoritative WM_ACTIVATEAPP focus transitions alongside Win32 foreground state so
// Anti-AFK plugins hooking GetForegroundWindow() cannot break Alt+Tab or re-hijack FSE (#25).
struct WindowFocusState {
	std::atomic<bool>     appActive{ true };   // [Atomic: Main->Render/Main]
	std::atomic<uint32_t> transitionSeq{ 0u }; // [Atomic: Main->Main, Render]

	uint32_t OnActivateApp(bool active) {
		appActive.store(active, std::memory_order_release);
		return transitionSeq.fetch_add(1u, std::memory_order_acq_rel) + 1u;
	}

	bool IsAppActive() const {
		return appActive.load(std::memory_order_acquire);
	}

	bool IsEffectiveFocused(bool windowVisible, bool isIconic, bool fgMatchesHwnd) const {
		return appActive.load(std::memory_order_acquire) && windowVisible && !isIconic && fgMatchesHwnd;
	}

	bool IsCurrentDeactivation(uint32_t postedSeq) const {
		if (appActive.load(std::memory_order_acquire))
			return false;
		const uint32_t cur = transitionSeq.load(std::memory_order_acquire);
		return postedSeq == 0u || postedSeq == cur;
	}

	bool ShouldExecuteDeferredMinimize(uint32_t postedSeq, bool windowVisible) const {
		return windowVisible && IsCurrentDeactivation(postedSeq);
	}

	bool ShouldExecuteDeferredRestore(uint32_t postedSeq) const {
		if (!appActive.load(std::memory_order_acquire))
			return false;
		const uint32_t cur = transitionSeq.load(std::memory_order_acquire);
		return postedSeq == 0u || postedSeq == cur;
	}

	static FseSyncAction DecideFseAction(bool wantFse, bool wasFse, bool actualDxgiFse) {
		if (wantFse && !actualDxgiFse)
			return wasFse ? FseSyncAction::kYieldExternalOverlay : FseSyncAction::kEnterFse;
		if (!wantFse && actualDxgiFse) return FseSyncAction::kExitFse;
		if (!wantFse && !actualDxgiFse && wasFse) return FseSyncAction::kCleanupImplicitExit;
		return FseSyncAction::kNone;
	}
};

// Win32 style bits mirrored as constexpr constants so Layer-1 policy stays header-only without <windows.h>.
constexpr uint32_t kWinStylePopup       = 0x80000000u; // WS_POPUP
constexpr uint32_t kWinStyleMinimize    = 0x20000000u; // WS_MINIMIZE
constexpr uint32_t kWinStyleVisible     = 0x10000000u; // WS_VISIBLE
constexpr uint32_t kWinStyleCaption     = 0x00C00000u; // WS_CAPTION
constexpr uint32_t kWinStyleSysMenu     = 0x00080000u; // WS_SYSMENU
constexpr uint32_t kWinStyleMinimizeBox = 0x00020000u; // WS_MINIMIZEBOX
constexpr uint32_t kWinExStyleTopMost   = 0x00000008u; // WS_EX_TOPMOST
constexpr uint32_t kWinExStyleToolWin   = 0x00000080u; // WS_EX_TOOLWINDOW
constexpr uint32_t kWinExStyleAppWin    = 0x00040000u; // WS_EX_APPWINDOW

// Amazing Online (amazing.exe / aggmain.asi, #76964/#75630/#79512) overwrites GWL_STYLE to
// 0x14000000 (WS_VISIBLE|WS_CLIPSIBLINGS, stripping WS_POPUP & WS_MINIMIZEBOX); keep canonical
// WS_POPUP|WS_MINIMIZEBOX on frameless fullscreen/borderless HWNDs while leaving framed windows & DXGI FSE intact.
inline uint32_t SanitizeBorderlessWindowStyle(uint32_t styleNew, bool isUserWindowed, bool keepDxgiFse)
{
	if (keepDxgiFse || isUserWindowed || (styleNew & kWinStyleCaption) != 0u)
		return styleNew;
	return (styleNew & ~kWinStyleSysMenu) | kWinStylePopup | kWinStyleMinimizeBox;
}

inline uint32_t SanitizeBorderlessExStyle(uint32_t exStyleNew, bool keepDxgiFse)
{
	if (keepDxgiFse)
		return exStyleNew;
	return (exStyleNew & ~(kWinExStyleTopMost | kWinExStyleToolWin)) | kWinExStyleAppWin;
}

// Deactivation of a fullscreen window posts one deferred message that releases the display mode and minimizes.
// The taskbar button and Win+D minimize first, so an iconic window must still release a switched mode.
inline bool ShouldPostFullscreenDeactivation(bool fullscreenWindow, bool visible, bool iconic, bool captioned, bool needsDisplayRelease)
{
	return fullscreenWindow && !captioned && (needsDisplayRelease || (visible && !iconic));
}

// Amazing Online (libcef.dll CefRenderWidgetHostViewOSR::GetScreenInfo, #319) calls
// CefRenderHandler::GetViewRect() on a background thread and aborts with CHECK_GT(view_rect.width, 0)
// (0x80000003 at libcef.dll+0x27BB2D) if GetClientRect returns 0x0 while minimized.
// When AmazingClientRectGuard is active (returning the cached non-zero client rect while iconic and
// swallowing WM_SIZE(SIZE_MINIMIZED)), real SW_MINIMIZE works cleanly without crashing CEF; otherwise
// fall back to lowering Amazing's borderless window to HWND_BOTTOM.
inline bool ShouldMinimizeOnFullscreenDeactivation(bool hasAmazing, bool clientRectGuarded = false) noexcept
{
	return !hasAmazing || clientRectGuarded;
}

// Win / Alt+Tab: releasing the emulated display mode before SW_MINIMIZE makes Windows restore the game window
// 20-40 ms later, unfocused and over the desktop. True FSE must still leave DXGI fullscreen before minimizing.
inline bool ShouldMinimizeBeforeDisplayRelease(bool needsDisplayRelease, bool exclusiveFullscreen)
{
	return needsDisplayRelease && !exclusiveFullscreen;
}

// Amazing Online startup (#170): before the first Present (frame<=1), while GTA is still booting
// (gGameState < 8, where SW_MINIMIZE skips rsFRONTENDIDLE and races azmp.dll+0xB1AD6), or when a related
// launcher/CEF process steals focus during early startup (frame<=60), suppress SW_MINIMIZE and display release.
inline bool ShouldSuppressAmazingStartupDeactivation(bool hasAmazing, bool fullscreenWindow,
                                                     bool exclusiveFullscreen, bool beforeFirstPresent,
                                                     uint64_t currentFrameId, bool relatedProcessForeground,
                                                     bool gameBooting = false)
{
	(void)exclusiveFullscreen;
	if (!hasAmazing || !fullscreenWindow)
		return false;
	return beforeFirstPresent || gameBooting || currentFrameId <= 1u ||
	       (currentFrameId <= 60u && relatedProcessForeground);
}

// Explicit user FSE toggles (/mc fse or F12 menu) take effect immediately rather than stalling 500 ms
// behind focus-loss bounce cooldown (#76964), while focus-loss bounces & failed FSE retries stay throttled.
inline bool ShouldThrottleFseEnter(bool want, bool curFs, bool forceCheck, bool cfgToggledOn,
                                   uint64_t nowMs, uint64_t retryAfterMs)
{
	if (!want || curFs || forceCheck || cfgToggledOn)
		return false;
	return nowMs < retryAfterMs;
}

inline uint64_t ComputeFseExitCooldownMs(bool /*forceExit*/, bool cfgFseStillEnabled, uint64_t nowMs)
{
	// Both focus-loss exits and OnFullscreenDeactivated(forceExit=true) must hold a 500 ms settle
	// cooldown whenever FSE remains enabled in config, preventing rapid Alt+Tab FSE bounce loops.
	return cfgFseStillEnabled ? (nowMs + 500ull) : 0ull;
}

// Keep an active focus-loss settle cooldown intact while unfocused; only clear it when FSE is
// disabled, the window becomes user-windowed, or an Alt+Tab resets a permanent overlay yield.
inline bool ShouldClearFseCooldownOnUnfocused(bool cfgFseStillEnabled, bool userWindowed, uint64_t retryAfterMs) noexcept
{
	return !cfgFseStillEnabled || userWindowed || retryAfterMs == UINT64_MAX;
}

} // namespace mc::gfx
