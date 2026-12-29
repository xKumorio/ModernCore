// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

// Numeric WinNT.h values keep this predicate testable without the Windows SDK.
inline bool IsExecutablePageProtection(uint32_t protect) noexcept
{
	// PAGE_GUARD (0x100) raises STATUS_GUARD_PAGE_VIOLATION on the first access. Masking only the
	// base-protection byte would strip that modifier and incorrectly approve the address as a hook target.
	if ((protect & 0x100u) != 0u) return false;
	const uint32_t base = protect & 0xFFu;
	return base == 0x10u || base == 0x20u || base == 0x40u || base == 0x80u;
}

} // namespace mc
