// ModernCore by Softik Inquisitor (https://github.com/xKumorio/ModernCore), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// On Amazing Online the game gets the author's patches only. Every call that starts one of the fork's own patches has to stand
// behind ForkPatchesAllowed, so this reads the two sources that start them.
#include "sim/fork_patches_policy.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

static int g_failures = 0;
static void Check(bool ok, const std::string &what)
{
	if (ok) return;
	++g_failures;
	std::printf("FAIL %s\n", what.c_str());
}

static std::string ReadSource(const char *path)
{
	std::ifstream in(path, std::ios::binary);
	return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

// True when the text stands inside the braces of an "if" that opens with the given condition.
static bool StandsBehind(const std::string &source, const std::string &text, const std::string &condition)
{
	const size_t at = source.find(text);
	if (at == std::string::npos || source.find(text, at + 1u) != std::string::npos) return false;
	int depth = 0;
	for (size_t i = at; i-- > 0u;) {
		if (source[i] == '}') ++depth;
		if (source[i] != '{') continue;
		if (depth > 0) { --depth; continue; }
		const size_t line = source.rfind('\n', i) + 1u;
		return source.substr(line, i - line).find("if (" + condition + ")") != std::string::npos;
	}
	return false;
}

int main()
{
	using mc::sim::ForkPatchesAllowed;
	Check(!ForkPatchesAllowed(true), "none of them on Amazing Online");
	Check(ForkPatchesAllowed(false), "all of them elsewhere");

	const std::string start = ReadSource("src/main.cpp");
	Check(!start.empty(), "src/main.cpp is readable");
	for (const char *call : { "InstallPngChecksum();", "InstallStreamCopy();", "InstallCodeCopies();", "InstallExactScriptSoundBank();" })
		Check(StandsBehind(start, std::string("mc::sim::") + call, "forkPatches"), std::string(call) + " is left out on Amazing");
	for (const char *call : { "InstallModelRemovalWatch();", "InstallSyncLoad();", "TickHookStubs();" })
		Check(StandsBehind(start, std::string("mc::sim::") + call, "mc::sim::ForkPatchesAllowed(mc::SentinelEnv().hasAmazing)"),
		      std::string(call) + " is left out on Amazing");
	const std::string models = ReadSource("src/sim/cpu_opt_gta.cpp");
	Check(models.find("if (ForkPatchesAllowed(SentinelEnv().hasAmazing) && IsReadableRange(pLoad, 8u)") != std::string::npos,
	      "the collision file patch is left out on Amazing");
	std::printf("fork_patches_policy failures=%d\n", g_failures);
	return g_failures ? 1 : 0;
}
