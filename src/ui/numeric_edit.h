// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::ui {

// Whole-number parsing for the drawer's editable value boxes. strtoul alone silently accepted a
// valid prefix ("120abc" -> 120) and wrapped negatives ("-5" -> 4294967291, clamped to the
// descriptor maximum), so a typo applied a value the user never typed.
inline bool ParseSettingNumber(const char *text, uint32_t &out)
{
	if (!text) return false;
	while (*text == ' ' || *text == '\t') ++text;
	if (*text < '0' || *text > '9') return false;
	uint64_t value = 0;
	while (*text >= '0' && *text <= '9') {
		if (value <= 1000000ull) value = value * 10ull + static_cast<uint64_t>(*text - '0');
		++text;
	}
	while (*text == ' ' || *text == '\t') ++text;
	if (*text) return false;
	out = static_cast<uint32_t>((value > 1000000ull) ? 1000000ull : value);
	return true;
}

} // namespace mc::ui
