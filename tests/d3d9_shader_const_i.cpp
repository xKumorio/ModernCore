// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_shader_const_i.h"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>

namespace {
int failures = 0;
void Check(bool condition, const char *what)
{
	if (!condition) {
		std::printf("FAIL %s\n", what);
		++failures;
	}
}
}

int main()
{
	int constants[mc::gfx::kShaderConstIntSlots * 4u]{};
	for (uint32_t i = 0u; i < mc::gfx::kShaderConstIntSlots * 4u; ++i)
		constants[i] = static_cast<int>(0x1000u + i);

	// Ordinary reads and a partial tail retain the existing copy/zero-fill convention.
	{
		int out[12];
		std::memset(out, 0x5A, sizeof(out));
		mc::gfx::CopyShaderConstI(constants, out, 15u, 3u);
		Check(std::memcmp(out, &constants[15u * 4u], 16u) == 0, "the last valid register is copied");
		for (uint32_t i = 4u; i < 12u; ++i) Check(out[i] == 0, "the ordinary partial tail is zero-filled");
	}
	{
		int out[68];
		mc::gfx::CopyShaderConstI(constants, out, 0u, 17u);
		Check(std::memcmp(out, constants, sizeof(constants)) == 0, "a full register file is copied");
		for (uint32_t i = 64u; i < 68u; ++i) Check(out[i] == 0, "the tail past a full file is zero-filled");
	}

	// No addition may wrap back into the register file. These starts are already past every register,
	// so every requested entry must follow the established zero-fill path.
	for (const uint32_t start : { std::numeric_limits<uint32_t>::max(), std::numeric_limits<uint32_t>::max() - 1u,
	                              std::numeric_limits<uint32_t>::max() - 15u, 16u }) {
		int out[16];
		std::memset(out, 0x5A, sizeof(out));
		mc::gfx::CopyShaderConstI(constants, out, start, 4u);
		for (const int value : out) Check(value == 0, "an out-of-range start never wraps into register zero");
	}

	// The same wrap is reachable after sixteen iterations when the start is UINT_MAX - 15.
	{
		int out[72];
		std::memset(out, 0x5A, sizeof(out));
		mc::gfx::CopyShaderConstI(constants, out, std::numeric_limits<uint32_t>::max() - 15u, 18u);
		for (const int value : out) Check(value == 0, "a later iteration cannot wrap into the register file");
	}

	// A zero count leaves the output untouched.
	{
		int out[4] = { 1, 2, 3, 4 };
		mc::gfx::CopyShaderConstI(constants, out, 0u, 0u);
		Check(out[0] == 1 && out[1] == 2 && out[2] == 3 && out[3] == 4, "a zero count writes nothing");
	}

	if (failures) std::printf("d3d9_shader_const_i: %d failures\n", failures);
	else std::printf("d3d9_shader_const_i: OK\n");
	return failures != 0;
}
