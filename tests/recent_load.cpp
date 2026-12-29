// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/recent_load.h"
#include <cstdio>

int main()
{
	int failures = 0;
	const auto check = [&](bool ok, const char *name) {
		std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
		failures += !ok;
	};
	mc::RecentLoad load;
	check(load.Sum(500000u, 5u).creates == 0u, "empty");
	load.Add(100100u, 10u, 1000u, 1u, 20u);
	load.Add(100900u, 5u, 500u, 2u, 90u);
	load.Add(103000u, 600u, 60000u, 10u, 235u);
	const auto last = load.Sum(103400u, 1u), all = load.Sum(103400u, 5u);
	check(last.creates == 600u && last.createUs == 60000u && last.readbacks == 10u && last.worstTickMs == 235u, "last second only");
	check(all.creates == 615u && all.createUs == 61500u && all.readbacks == 13u && all.worstTickMs == 235u, "whole window");
	check(load.Sum(105900u, 5u).creates == 600u, "old seconds leave the window");
	check(load.Sum(200000u, 5u).creates == 0u, "a long pause leaves nothing");
	load.Add(108000u, 7u, 0u, 0u, 5u); // The same slot as second 100.
	check(load.Sum(108000u, 8u).creates == 607u, "a reused slot starts from zero");
	return failures != 0;
}
