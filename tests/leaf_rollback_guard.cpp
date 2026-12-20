// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Structural guard: dropping a half-captured atomic (rollback of the retained draw stream plus the
// dirty proxy texture) must stay in exactly one place. Before, seven rejection paths repeated the
// same two statements, and a new path could silently leave a partially pushed atomic behind.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) { ++g_failures; std::printf("  FAIL: %s\n", what); }
}

size_t Count(const std::string &haystack, const char *needle)
{
	size_t n = 0;
	for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + 1u)) ++n;
	return n;
}

} // namespace

int main()
{
	puts("[leaf_rollback_guard]");
	std::ifstream f("src/retained/leaf_capture.cpp", std::ios::binary);
	if (!f) {
		puts("  SKIP: src/retained/leaf_capture.cpp not reachable from the working directory");
		return 0;
	}
	std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

	Check(src.find("struct DrawRollback") != std::string::npos, "the rollback guard exists");
	Check(Count(src, "target.resize(startCount)") == 1u,
	      "the stream rollback happens in exactly one place");
	Check(Count(src, "target->RestoreProxyTex0IfDirty") == 0u, "no direct device rollback shortcuts");
	Check(Count(src, "rollback.armed = false") == 1u, "the guard is disarmed once, on success");
	Check(src.find("rollback{ draws, startCount }") != std::string::npos,
	      "the guard is constructed from the draw stream and the entry size");

	if (g_failures) { std::printf("[leaf_rollback_guard] %d failure(s)\n", g_failures); return 1; }
	puts("[leaf_rollback_guard] OK");
	return 0;
}
