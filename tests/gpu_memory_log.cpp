// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/gpu_memory_log.h"
#include <cstdio>

int main()
{
	int failures = 0;
	const auto check = [&](bool ok, const char *name) {
		std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
		failures += !ok;
	};
	mc::GpuMemoryLog log;
	check(!log.Take({}), "no answer from the adapter");
	check(log.Take({ 500u, 1800u, 40u, 8000u }), "the first sample");
	check(!log.Take({ 600u, 1800u, 40u, 8000u }), "a small move is quiet");
	check(log.Take({ 628u, 1800u, 40u, 8000u }), "small moves add up against the logged value");
	check(log.Take({ 400u, 1800u, 40u, 8000u }), "freed memory counts too");
	check(log.Take({ 400u, 900u, 40u, 8000u }), "a smaller budget");
	check(log.Take({ 890u, 900u, 40u, 8000u }), "close to the budget");
	check(log.Take({ 910u, 900u, 40u, 8000u }), "crossing it is logged at any step");
	check(!log.Take({ 912u, 900u, 40u, 8000u }), "once");
	check(log.Take({ 912u, 900u, 300u, 8000u }), "a spill into shared memory");
	return failures != 0;
}
