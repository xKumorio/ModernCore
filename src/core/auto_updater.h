// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

namespace mc {

// Starts an early async remote-gate check (call outside DllMain, e.g. Direct3DCreate9)
// so online verification overlaps GTA startup with ~0 ms added launch latency.
void RemoteGatePrefetchAsync();

// Fail-closed online gate check invoked before creating ProxyD3D11Device9.
// Returns true ONLY if the release server confirms gate_enabled=true and kBuildGateGen >= min_gen.
bool RemoteGateVerifyOnBoot();

// Cleans up any leftover ModernCore.asi.old and starts the background gate heartbeat + optional auto-updater.
void AutoUpdaterStart();

// Manual update/gate check triggered by /mc update (always reports result to SA-MP chat).
void AutoUpdaterCheckNow();

// Polls and delivers completed status messages to SA-MP chat on the game thread.
void AutoUpdaterPollChatStatus();

// Cleanly stops background gate/update threads during DLL_PROCESS_DETACH.
void AutoUpdaterShutdown(bool processTerminating);

} // namespace mc
