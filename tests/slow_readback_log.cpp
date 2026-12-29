// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/slow_readback_log.h"
#include <cstdio>

int main()
{
	int failures = 0;
	const auto check = [&](bool ok, const char *name) {
		std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
		failures += !ok;
	};
	mc::SlowReadbackLog log;
	check(!log.Take(7.9, 100u) && log.Slow() == 0u, "fast ones are ignored");
	check(log.Take(40.0, 100u), "the first slow one is logged right after boot");
	check(!log.Take(40.0, 2099u) && log.Slow() == 2u, "a burst gives one line but is counted");
	check(log.Take(40.0, 2100u), "the next one after the pause");
	uint32_t lines = 2u, now = 2100u;
	for (int i = 0; i < 100; ++i) lines += log.Take(9.0, now += 5000u);
	check(lines == mc::SlowReadbackLog::kMaxLines && log.Slow() == 103u, "the session limit holds");
	return failures != 0;
}
