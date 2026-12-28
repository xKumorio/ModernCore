// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "core/patch.h"
#include <windows.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include "core/log.h"

namespace {

unsigned warnings = 0;
char lastWarning[512]{};

void CaptureWarning(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	vsnprintf(lastWarning, sizeof(lastWarning), fmt, args);
	va_end(args);
	++warnings;
}

unsigned idleCalls[8]{};
unsigned eventCalls[8]{};

template <int N> void __cdecl IdleDelegate(void *) { ++idleCalls[N]; }
template <int N> void __cdecl EventDelegate() { ++eventCalls[N]; }

BOOL ProtectTestSite(void *, size_t, DWORD, DWORD *old)
{
	*old = PAGE_READWRITE;
	return TRUE;
}

} // namespace

#define LogWarn CaptureWarning
#define VirtualProtect ProtectTestSite
#include "sim/subtick_engine.cpp"
#undef VirtualProtect
#undef LogWarn

int main()
{
	using namespace mc::sim;
	bool ok = true;
	auto check = [&](bool condition, const char *msg) {
		if (!condition) { puts(msg); ok = false; }
	};

	// A stock Arizona/Amazing client stack installs eight distinct per-frame hooks around the two
	// call sites (MoonLoader, SAMPFUNCS, two plugin-sdk addons, core.asi, two overlays, a server
	// wrapper). The bridge has to remember every one of them: a refused delegate stays loaded but is
	// never ticked, so the user sees a broken plugin, not a full chain.
	constexpr int kClientHooks = 8;
	const IdleFn idleDelegates[kClientHooks] = {
		&IdleDelegate<0>, &IdleDelegate<1>, &IdleDelegate<2>, &IdleDelegate<3>,
		&IdleDelegate<4>, &IdleDelegate<5>, &IdleDelegate<6>, &IdleDelegate<7>,
	};
	const VoidFn eventDelegates[kClientHooks] = {
		&EventDelegate<0>, &EventDelegate<1>, &EventDelegate<2>, &EventDelegate<3>,
		&EventDelegate<4>, &EventDelegate<5>, &EventDelegate<6>, &EventDelegate<7>,
	};

	uint8_t idleSites[kClientHooks][5]{};
	uint8_t eventSites[kClientHooks][5]{};

	auto pointAt = [](uint8_t (&site)[5], const void *target) {
		site[0] = 0xE8u;
		const uint32_t rel = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(target) -
		                                           (reinterpret_cast<uintptr_t>(site) + 5u));
		memcpy(site + 1, &rel, sizeof(rel));
	};

	for (int i = 0; i < kClientHooks; ++i) {
		pointAt(idleSites[i], reinterpret_cast<const void *>(idleDelegates[i]));
		pointAt(eventSites[i], reinterpret_cast<const void *>(eventDelegates[i]));
	}

	int idleInstalled = 0;
	int eventInstalled = 0;
	for (int i = 0; i < kClientHooks; ++i) {
		if (InstallIdleHook(reinterpret_cast<uintptr_t>(idleSites[i]))) ++idleInstalled;
		if (InstallGpEventGuard(reinterpret_cast<uintptr_t>(eventSites[i]))) ++eventInstalled;
	}

	check(idleInstalled == kClientHooks, "FAIL: idle chain dropped a distinct client delegate");
	check(eventInstalled == kClientHooks, "FAIL: gameProcessEvent chain dropped a distinct client delegate");
	check(g_idleChainLen == kClientHooks, "FAIL: idle chain length does not match the installed delegates");
	check(g_gpEventChainLen == kClientHooks, "FAIL: gameProcessEvent chain length does not match the installed delegates");

	// The newest delegate sits at the head and the install order is preserved behind it.
	bool orderKept = true;
	for (int i = 0; i < kClientHooks; ++i) {
		const int index = kClientHooks - 1 - i;
		if (g_idleChain[i] != idleDelegates[index] || g_gpEventChain[i] != eventDelegates[index])
			orderKept = false;
	}
	check(orderKept, "FAIL: chain order no longer mirrors the install order");

	// No refusal diagnostic: nothing was dropped, so nothing has to be reported.
	check(warnings == 0, "FAIL: a chain with enough room still reported a refusal");

	if (ok) puts("PASS: chain retains a full eight-delegate client stack");
	return ok ? 0 : 1;
}
