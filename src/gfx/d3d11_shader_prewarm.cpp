// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0.
#include "d3d11_shaders.h"
#include "../core/log.h"
#include "../core/patch.h"

#include <atomic>
#include <tlhelp32.h>
#include <wchar.h>
#include "../core/thread_name.h"

namespace mc::gfx {

namespace {

constexpr DWORD kMaxShaderBytes = 65536u * sizeof(DWORD);
std::atomic<bool> g_prewarmStarted{false};

bool IsEmbeddedShaderVersion(DWORD version)
{
	return version == 0xFFFE0200u || version == 0xFFFE0300u ||
	       version == 0xFFFF0200u || version == 0xFFFF0300u;
}

bool IsCompleteEmbeddedShader(const std::vector<DWORD> &bytecode)
{
	size_t cursor = 1;
	while (cursor < bytecode.size()) {
		const DWORD token = bytecode[cursor++];
		if (token == D3DSIO_END) return cursor == bytecode.size();
		if (token & 0x80000000u) return false;
		const DWORD opcode = token & 0xFFFFu;
		const DWORD length = opcode == D3DSIO_COMMENT ? (token >> 16u) & 0x7FFFu : (token >> 24u) & 0xFu;
		cursor += length;
	}
	return false;
}

struct PrewarmStats {
	unsigned candidates = 0;
	unsigned prepared = 0;
};

BOOL CALLBACK PrewarmResource(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR context)
{
	const HRSRC resource = FindResourceW(module, name, type);
	if (!resource) return TRUE;
	const DWORD bytes = SizeofResource(module, resource);
	if (bytes < sizeof(DWORD) * 3u || bytes > kMaxShaderBytes || bytes % sizeof(DWORD)) return TRUE;

	const HGLOBAL loaded = LoadResource(module, resource);
	if (!loaded) return TRUE;
	const void *data = LockResource(loaded);
	DWORD version = 0;
	if (!SafeReadBytes(data, &version, sizeof(version)) || !IsEmbeddedShaderVersion(version)) return TRUE;

	std::vector<DWORD> bytecode(bytes / sizeof(DWORD));
	if (!SafeReadBytes(data, bytecode.data(), bytes) || !IsCompleteEmbeddedShader(bytecode)) return TRUE;

	auto &stats = *reinterpret_cast<PrewarmStats *>(context);
	++stats.candidates;
	TranspiledShader shader{};
	if (TranspileD3D9Shader(nullptr, bytecode.data(), bytecode.size(), shader))
		++stats.prepared;
	return TRUE;
}

BOOL CALLBACK PrewarmResourceType(HMODULE module, LPWSTR type, LONG_PTR context)
{
	EnumResourceNamesW(module, type, PrewarmResource, context);
	return TRUE;
}

void PrewarmModuleResources(HMODULE module, PrewarmStats &stats)
{
	EnumResourceTypesW(module, PrewarmResourceType, reinterpret_cast<LONG_PTR>(&stats));
}

void PrewarmGameModules()
{
	wchar_t executable[MAX_PATH]{};
	const DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));
	if (!length || length >= _countof(executable)) return;
	const wchar_t *slash = wcsrchr(executable, L'\\');
	if (!slash) return;
	const int directoryLength = static_cast<int>(slash - executable + 1);

	HANDLE snapshot = INVALID_HANDLE_VALUE;
	for (unsigned attempt = 0; attempt < 3u; ++attempt) {
		snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
		if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) break;
	}
	if (snapshot == INVALID_HANDLE_VALUE) {
		LogWarn("Shader prewarm: could not enumerate game modules (error %lu)", GetLastError());
		return;
	}

	MODULEENTRY32W module{};
	module.dwSize = sizeof(module);
	PrewarmStats stats{};
	for (BOOL ok = Module32FirstW(snapshot, &module); ok; ok = Module32NextW(snapshot, &module)) {
		if (wcslen(module.szExePath) <= static_cast<size_t>(directoryLength) ||
		    CompareStringOrdinal(executable, directoryLength, module.szExePath, directoryLength, TRUE) != CSTR_EQUAL)
			continue;
		HMODULE pinned = nullptr;
		if (!GetModuleHandleExW(0, module.szExePath, &pinned)) continue;
		PrewarmModuleResources(pinned, stats);
		FreeLibrary(pinned);
	}
	CloseHandle(snapshot);
	LogInfo("Shader prewarm: %u/%u embedded D3D9 shaders ready", stats.prepared, stats.candidates);
}

DWORD WINAPI ShaderPrewarmProc(void *context)
{
	mc::NameThread("ModernCore:Shader");
	PrewarmGameModules();
	FreeLibraryAndExitThread(static_cast<HMODULE>(context), 0);
}

} // namespace

void StartD3D9ShaderPrewarm()
{
	if (g_prewarmStarted.exchange(true, std::memory_order_relaxed)) return;
	HMODULE self = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
	                       reinterpret_cast<LPCWSTR>(&ShaderPrewarmProc), &self))
		return;
	HANDLE thread = CreateThread(nullptr, 0, ShaderPrewarmProc, self, 0, nullptr);
	if (thread) {
		CloseHandle(thread);
	} else {
		LogWarn("Shader prewarm: could not start worker (error %lu)", GetLastError());
		FreeLibrary(self);
		g_prewarmStarted.store(false, std::memory_order_relaxed);
	}
}

} // namespace mc::gfx
