// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/config_log.h"
#include <cstring>
#include <cstdio>

int main()
{
	int failures = 0;
	const auto check = [&](bool ok, const char *name) {
		std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
		failures += !ok;
	};
	char buf[256];
	mc::Config a{}, b{};
	check(!mc::FormatConfigChanges(a, b, buf, sizeof(buf)) && buf[0] == '\0', "nothing changed");
	b.serverFps = 60;
	check(!mc::FormatConfigChanges(a, b, buf, sizeof(buf)), "a value that is not logged");
	b.simHz = 240u;
	b.cameraInterp = false;
	check(mc::FormatConfigChanges(a, b, buf, sizeof(buf)) && std::strcmp(buf, "SimHz 100->240 CamInterp 1->0") == 0, "rates and flags");
	check(mc::FormatConfigCustom(b, buf, sizeof(buf)) && std::strcmp(buf, "SimHz 100->240 CamInterp 1->0") == 0, "against the defaults");

	for (const auto &f : mc::kLoggedFlags) b.*f.field = !(a.*f.field);
	for (const auto &r : mc::kLoggedRates) b.*r.field = 4000000000u;
	char small[24];
	std::memset(small, 'x', sizeof(small));
	check(mc::FormatConfigChanges(a, b, small, sizeof(small)) && std::strlen(small) == sizeof(small) - 1u, "a long line is cut inside the buffer");
	char full[768];
	check(mc::FormatConfigChanges(a, b, full, sizeof(full)) && std::strlen(full) < sizeof(full) - 1u && std::strstr(full, "Hud"), "every value fits the log buffer");
	return failures != 0;
}
