// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d9_shader_const_range.h"
#include <cstdio>

using mc::gfx::IsValidShaderConstBoolStart;
using mc::gfx::IsValidShaderConstStart;
using mc::gfx::kShaderConstBoolSlots;
using mc::gfx::kShaderConstVec4Slots;
using mc::gfx::ShaderConstRangeFits;
using mc::gfx::ShaderConstSpan;

int main()
{
	bool ok = true;

	// A request that fits is copied in full.
	if (!ShaderConstRangeFits(0u, 4u)) ok = false;
	if (!ShaderConstRangeFits(252u, 4u)) ok = false;
	if (!ShaderConstRangeFits(255u, 1u)) ok = false;
	if (ShaderConstSpan(252u, 4u) != 4u) ok = false;

	// A request that runs past the last register is not a success.
	if (ShaderConstRangeFits(253u, 4u)) ok = false;
	if (ShaderConstRangeFits(256u, 1u)) ok = false;
	if (ShaderConstRangeFits(0u, 0u)) ok = false;
	if (ShaderConstRangeFits(0u, kShaderConstVec4Slots + 1u)) ok = false;

	// The span is what a recording Set* call stores: trimmed to the file, zero past the end.
	if (ShaderConstSpan(0u, kShaderConstVec4Slots) != kShaderConstVec4Slots) ok = false;
	if (ShaderConstSpan(254u, 8u) != 2u) ok = false;
	if (ShaderConstSpan(256u, 8u) != 0u) ok = false;
	if (ShaderConstSpan(0u, 0u) != 0u) ok = false;

	// Every accepted range has the same span as the request.
	for (uint32_t start = 0u; start < kShaderConstVec4Slots; ++start) {
		const uint32_t count = 4u;
		if (ShaderConstRangeFits(start, count)) {
			if (ShaderConstSpan(start, count) != count) { ok = false; break; }
		} else if (start + count <= kShaderConstVec4Slots) {
			ok = false; break;
		}
	}

	// Setters must reject a start register past the files as well, not silently succeed.
	if (!IsValidShaderConstStart(0u) || !IsValidShaderConstStart(kShaderConstVec4Slots - 1u)) ok = false;
	if (IsValidShaderConstStart(kShaderConstVec4Slots)) ok = false;
	if (!IsValidShaderConstBoolStart(0u) || !IsValidShaderConstBoolStart(kShaderConstBoolSlots - 1u)) ok = false;
	if (IsValidShaderConstBoolStart(kShaderConstBoolSlots)) ok = false;
	// A start that fits but a count that does not is still a caller error for reads (see ShaderConstRangeFits).
	if (!IsValidShaderConstStart(253u) || ShaderConstRangeFits(253u, 4u)) ok = false;

	if (!ok) { std::printf("d3d9_shader_const_range: FAIL\n"); return 1; }
	std::printf("d3d9_shader_const_range: OK\n");
	return 0;
}
