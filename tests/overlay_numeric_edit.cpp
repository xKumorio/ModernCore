// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: the drawer's numeric value box must reject input it cannot represent instead
// of applying a silently different value (strtoul prefix parse / unsigned wrap of negatives).
#include "ui/numeric_edit.h"

#include <stdio.h>

using namespace mc::ui;

namespace {

int g_failures = 0;

void Expect(const char *text, bool ok, uint32_t want)
{
	const char *label = text ? text : "(null)";
	uint32_t got = 0xDEADBEEFu;
	const bool accepted = ParseSettingNumber(text, got);
	if (accepted != ok) {
		++g_failures;
		printf("  FAIL: \"%s\" accepted=%d, want %d\n", label, accepted ? 1 : 0, ok ? 1 : 0);
		return;
	}
	if (!ok) return;
	if (got != want) {
		++g_failures;
		printf("  FAIL: \"%s\" -> %u, want %u\n", label, got, want);
	}
}

} // namespace

int main()
{
	puts("[overlay_numeric_edit]");

	Expect("0", true, 0u);
	Expect("60", true, 60u);
	Expect("10000", true, 10000u);
	Expect("  144 ", true, 144u);
	Expect("\t75", true, 75u);

	// Typos must not apply a value the user never typed.
	Expect("120abc", false, 0u);
	Expect("12.5", false, 0u);
	Expect("-5", false, 0u);
	Expect("1e3", false, 0u);
	Expect("0x10", false, 0u);
	Expect("", false, 0u);
	Expect("abc", false, 0u);
	Expect("  ", false, 0u);
	Expect(nullptr, false, 0u);

	// Saturation: the descriptor clamp trims the value afterwards, but the parser must not wrap.
	Expect("99999999999999999999", true, 1000000u);
	Expect("1000001", true, 1000000u);

	if (g_failures) {
		printf("[overlay_numeric_edit] %d failure(s)\n", g_failures);
		return 1;
	}
	puts("[overlay_numeric_edit] OK");
	return 0;
}
