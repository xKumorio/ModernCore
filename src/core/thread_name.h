// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc {

// SetThreadDescription() arrived in Windows 10 1607, so it is resolved through GetProcAddress: a Win7
// or Win8 client still starts, it just gets unnamed threads. The names are what Process Explorer, WPA
// and the profiler's per-thread list show, which is where a reporter's log is read next to a hang dump.
void NameThread(const char *name);

} // namespace mc
