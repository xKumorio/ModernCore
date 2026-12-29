// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc {

// Names the module that jumps to `target` when the target itself belongs to no module, which is the
// usual shape of a trampoline allocated by MinHook and friends. Writes
// "0x03D10685 (called from MoonLoader.asi+0x351E7)" and returns true, or leaves the buffer untouched
// and returns false. Callers treat it as a last resort before printing "(?)".
bool NameTrampolineOwner(uintptr_t target, char *out, size_t cap);

} // namespace mc
