// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdarg.h>
#include <stdint.h>

namespace mc {

using FullLogSink = void (*)(const char *fmt, va_list args);

// [Atomic: SimThread->Any] Null unless FullLog=1. Inline, so code that only logs does not need the writer.
inline std::atomic<FullLogSink> g_fullLogSink{ nullptr };
inline std::atomic<FullLogSink> g_fullLogTrySink{ nullptr };
inline std::atomic<void (*)(bool)> g_fullLogFlush{ nullptr };
inline std::atomic<bool>        g_fullLogAppendsMain{ false };

inline bool FullLogOn() { return g_fullLogSink.load(std::memory_order_relaxed) != nullptr; }

// Copies the line into memory, a background thread writes it. Check FullLogOn() first when the arguments cost something.
// Never pass chat, typed text or window key messages: players publish these files.
inline void FullLog(const char *fmt, ...)
{
	const FullLogSink sink = g_fullLogSink.load(std::memory_order_acquire);
	if (!sink) return;
	va_list args;
	va_start(args, fmt);
	sink(fmt, args);
	va_end(args);
}

// Non-blocking variant for lock-free paths (e.g. RecordLifecycle): drops the line if the fill lock is busy.
inline void FullLogTry(const char *fmt, ...)
{
	const FullLogSink sink = g_fullLogTrySink.load(std::memory_order_acquire);
	if (!sink) return;
	va_list args;
	va_start(args, fmt);
	sink(fmt, args);
	va_end(args);
}

// Crash and exit paths, where the writer thread may never run again.
inline void FullLogFlushNow(bool allowWait = true)
{
	if (const auto flush = g_fullLogFlush.load(std::memory_order_acquire)) flush(allowWait);
}

// DLL_PROCESS_DETACH: never Sleep under OS Loader Lock; stop taking lines and try a single non-blocking flush.
inline void FullLogProcessExit()
{
	g_fullLogSink.store(nullptr, std::memory_order_release);
	g_fullLogTrySink.store(nullptr, std::memory_order_release);
	FullLogFlushNow(false);
}

// Names the window messages worth a line, null for the rest. Key and character messages must stay out.
constexpr const char *LoggedWindowMessage(uint32_t msg)
{
	switch (msg) {
	case 0x0002u: return "DESTROY";
	case 0x0003u: return "MOVE";
	case 0x0005u: return "SIZE";
	case 0x0006u: return "ACTIVATE";
	case 0x0007u: return "SETFOCUS";
	case 0x0008u: return "KILLFOCUS";
	case 0x0010u: return "CLOSE";
	case 0x0011u: return "QUERYENDSESSION";
	case 0x0018u: return "SHOWWINDOW";
	case 0x001Cu: return "ACTIVATEAPP";
	case 0x0047u: return "WINDOWPOSCHANGED";
	case 0x007Du: return "STYLECHANGED";
	case 0x007Eu: return "DISPLAYCHANGE";
	case 0x0112u: return "SYSCOMMAND";
	case 0x0218u: return "POWERBROADCAST";
	case 0x0219u: return "DEVICECHANGE";
	case 0x02E0u: return "DPICHANGED";
	default:      return nullptr;
	}
}

inline void FullLogWindowMessage(uint32_t msg, uintptr_t wParam, intptr_t lParam)
{
	if (const char *name = LoggedWindowMessage(msg))
		FullLog("WINDOW %s w=0x%zX l=0x%zX", name, static_cast<size_t>(wParam), static_cast<size_t>(lParam));
}

inline constexpr uint64_t kFullLogMaxBytes = 256ull * 1024ull * 1024ull;

// Single-file append mode (appendOnly=true) appends directly to ModernCore.log without creating extra files;
// rotating mode (appendOnly=false) keeps at most two files (*_old.log).
bool StartFullLog(const wchar_t *path, uint64_t maxBytes = kFullLogMaxBytes, bool appendOnly = false);
void StopFullLog(bool wait);
// [SimThread] Follows g_cfg.fullLog, so the INI, the chat command and a settings reset all work.
void SyncFullLog();

} // namespace mc
