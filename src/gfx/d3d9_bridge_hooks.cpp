// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d9_bridge.h"
#include "d3d9_bridge_hooks.h"
#include "d3d9_caps_cache.h"
#include "../core/amazing_camera_extent.h"
#include "bringup_diag.h"
#include "d3d11_device9.h"
#include "d3d9_format_query.h"
#include "d3d11_formats.h"
#include "d3d11_shaders.h"
#include "font_atlas.h"
#include "../core/config.h"
#include "../core/debug_session.h"
#include "../core/full_log.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/samp_detect.h"
#include "../core/sentinel.h"
#include "../core/telemetry.h"
#include "../input/camera_1000hz.h"

#include <atomic>
#include <d3d9.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

namespace mc::gfx {

namespace {
size_t MeasurePostFrameLen(const uint8_t *q)
{
	size_t off = 0;
	while (off < 5) {
		const uint8_t b = q[off];
		if (b >= 0x50 && b <= 0x57)                                              off += 1;
		else if (b == 0x83 && (q[off + 1] == 0xE4 || q[off + 1] == 0xEC))       off += 3;
		else if (b == 0x81 && q[off + 1] == 0xEC)                               off += 6;
		else if (b == 0x6A)                                                      off += 2;
		else if (b == 0x68)                                                      off += 5;
		else if (b == 0x8B && (q[off + 1] == 0x75 || q[off + 1] == 0x7D ||
		                       q[off + 1] == 0x5D || q[off + 1] == 0x45))       off += 3;
		else return 0;
		if (off > 12) return 0;
	}
	return off;
}

} // namespace

bool HookBottomAfterE9Frame(void *fnEntry, void *nakedStub, void **origOut)
{
	auto *p = reinterpret_cast<uint8_t *>(fnEntry);
	if (!p || p[0] != 0xE9) return false;
	uint8_t *q = p + 5;
	const size_t copyLen = MeasurePostFrameLen(q);
	if (copyLen < 5) return false;

	constexpr size_t kTrampBytes = 32;
	auto *tramp = reinterpret_cast<uint8_t *>(
		VirtualAlloc(nullptr, kTrampBytes, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	if (!tramp) return false;
	uint8_t code[kTrampBytes];
	memset(code, 0x90, sizeof(code));
	for (size_t i = 0; i < copyLen; ++i)
		code[i] = q[i];
	code[copyLen] = 0xE9;
	const int32_t back = static_cast<int32_t>(
		reinterpret_cast<uintptr_t>(q + copyLen) - reinterpret_cast<uintptr_t>(tramp + copyLen + 5));
	memcpy(code + copyLen + 1, &back, 4);
	memcpy(tramp, code, sizeof(code));
	FlushInstructionCache(GetCurrentProcess(), tramp, sizeof(code));
	*origOut = tramp;

	uint8_t patch[16];
	memset(patch, 0x90, copyLen);
	patch[0] = 0xE9;
	const int32_t rel = static_cast<int32_t>(
		reinterpret_cast<uintptr_t>(nakedStub) - reinterpret_cast<uintptr_t>(q + 5));
	memcpy(patch + 1, &rel, 4);
	if (!PatchBytes(reinterpret_cast<uintptr_t>(q), nullptr, patch, copyLen)) {
		*origOut = nullptr;
		VirtualFree(tramp, 0, MEM_RELEASE);
		return false;
	}
	return true;
}

bool HookBottomAfterE9Seh(void *fnEntry, void *nakedStub, void **origOut)
{
	auto *p = reinterpret_cast<uint8_t *>(fnEntry);
	if (!p || p[0] != 0xE9) return false;
	uint8_t *q = p + 7;
	if (q[0] != 0xE8) return false;

	int32_t origRel = 0;
	memcpy(&origRel, q + 1, 4);
	const uintptr_t callTarget = reinterpret_cast<uintptr_t>(q + 5) + static_cast<intptr_t>(origRel);

	auto *tramp = reinterpret_cast<uint8_t *>(
		VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	if (!tramp) return false;
	tramp[0] = 0xE8;
	const int32_t newRel = static_cast<int32_t>(callTarget - reinterpret_cast<uintptr_t>(tramp + 5));
	memcpy(tramp + 1, &newRel, 4);
	tramp[5] = 0xE9;
	const int32_t back = static_cast<int32_t>(
		reinterpret_cast<uintptr_t>(q + 5) - reinterpret_cast<uintptr_t>(tramp + 10));
	memcpy(tramp + 6, &back, 4);
	FlushInstructionCache(GetCurrentProcess(), tramp, 10);
	*origOut = tramp;

	uint8_t patch[5] = { 0xE9 };
	const int32_t rel = static_cast<int32_t>(
		reinterpret_cast<uintptr_t>(nakedStub) - reinterpret_cast<uintptr_t>(q + 5));
	memcpy(patch + 1, &rel, 4);
	if (!PatchBytes(reinterpret_cast<uintptr_t>(q), nullptr, patch, 5)) {
		*origOut = nullptr;
		VirtualFree(tramp, 0, MEM_RELEASE);
		return false;
	}
	return true;
}

// Module-relative locations remain comparable across runs with ASLR.
void DescribeModuleAt(uintptr_t addr, char *out, size_t cap)
{
	if (!out || !cap) return;
	out[0] = '\0';
	HMODULE hm = nullptr;
	if (addr && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                               reinterpret_cast<LPCSTR>(addr), &hm) && hm) {
		char path[MAX_PATH]{};
		const DWORD len = GetModuleFileNameA(hm, path, MAX_PATH);
		if (len && len < MAX_PATH) {
			const char *base = path;
			for (const char *p = path; *p; ++p)
				if (*p == '\\' || *p == '/') base = p + 1;
			_snprintf_s(out, cap, _TRUNCATE, "%s+0x%X", base, static_cast<unsigned>(addr - reinterpret_cast<uintptr_t>(hm)));
			return;
		}
	}
	_snprintf_s(out, cap, _TRUNCATE, "unknown module");
}

// Target of an E9 jmp at `at`, or 0 when the bytes are not a jmp.
uintptr_t InlineJumpTarget(uintptr_t at)
{
	if (!IsReadableRange(reinterpret_cast<const void *>(at), 5)) return 0;
	const auto *p = reinterpret_cast<const uint8_t *>(at);
	if (p[0] != 0xE9) return 0;
	int32_t rel = 0;
	memcpy(&rel, p + 1, 4);
	return at + 5u + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
}

} // namespace mc::gfx
