// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdint.h>
#include <windows.h>

namespace mc {

struct ModelInfoTable {
	void   **ptrs  = nullptr;
	int32_t  count = 0;
	bool     uint16Index = false;
};

// Computes the effective upper bound of ms_modelInfoPtrs from probed instruction immediates.
// Stock GTA SA (0x00A9B0C8) holds 20000 entries. When a limit adjuster or multiplayer client
// (SA-MP 0.3.DL-R1, CodsMP, Open Limit Adjuster, FLA) relocates ms_modelInfoPtrs without
// patching the cmp ecx, 20000 immediates at 0x4C5956/0x4C59D1, signed int16_t indices reach
// 32767 (count=32768, covering 0.3.DL custom skins 20001..30000) and uint16_t indices reach
// 65534 (count=65535).
inline int32_t ComputeModelInfoCount(uintptr_t ptrsAddr, bool uint16Index,
                                     bool hasGetLimit, int32_t getLimit,
                                     bool hasHashLimit, int32_t hashLimit) noexcept
{
	int32_t count = 20000;
	if (hasGetLimit || hasHashLimit) {
		const int32_t a = hasGetLimit ? getLimit : 0;
		const int32_t b = hasHashLimit ? hashLimit : 0;
		count = (a >= b) ? a : b;
	}
	if (ptrsAddr != 0x00A9B0C8u && count <= 20000)
		count = uint16Index ? 65535 : 32768;
	return count;
}

struct GtaPoolLayout {
	uintptr_t poolPtrAddr = 0u;
	int32_t   stride      = 0;
	bool      verified    = false;
};

GtaPoolLayout ProbePedPoolLayout();
GtaPoolLayout ProbeObjectPoolLayout();
GtaPoolLayout ProbeVehiclePoolLayout();

bool IsReadableRange(const void *addr, size_t size);
bool IsExecutableCodeAddr(uintptr_t addr);
bool ValidateJumpChainExecutable(void *entry, uintptr_t *outBadAddr = nullptr);
bool SafeReadBytes(const void *src, void *dst, size_t size);
// Fast SEH-guarded read for verified GTA 1.0 US addresses on hot per-tick/per-emitter paths (zero VirtualQuery).
bool FastReadGtaBytes(const void *src, void *dst, size_t size);
bool PatchBytes(uintptr_t addr, const void *expect, const void *data, size_t n);
using PatchProtRestoreCallbackFn = void (*)(uintptr_t addr, size_t size);
inline std::atomic<PatchProtRestoreCallbackFn> g_patchProtRestoreCb{ nullptr };
inline void SetPatchProtRestoreCallback(PatchProtRestoreCallbackFn fn)
{
	g_patchProtRestoreCb.store(fn, std::memory_order_release);
}
bool PatchIat(HMODULE mod, const char *dll, const char *fn, void *hook, void **orig);
bool PatchDelayIat(HMODULE mod, const char *dll, const char *fn, void *hook, void **orig);
bool InstallAmazingDxgiWindowLongGuard();
bool PatchInlineJump5(void *target, void *hook, void **origTrampoline);
bool PatchBottomInlineJump(void *target, void *hook, void **origTrampoline);
// `feature` is what the caller loses when the hook is refused: without it the log names the address and the
// module that owns it, but not the feature that stayed off (see the two "refused" lines in a 1.4 bug report).
bool PatchTrampoline(uintptr_t addr, size_t copyLen, const uint8_t *expect, void *hook, void **origTrampoline,
                     const char *feature = nullptr);
bool PatchOffsetTrampoline(uintptr_t fnAddr, const uint8_t *prefix, size_t prefixLen,
                           const uint8_t *midExpect, size_t midLen, void *hook, void **origTrampoline);
bool PatchExportJump5(HMODULE mod, const char *exportName, void *hook, void **origTrampoline);
void *ResolveExportRaw(HMODULE mod, const char *exportName);
bool GetModuleImageRange(HMODULE mod, uintptr_t &startOut, uintptr_t &endOut);

bool IsGta10US();
bool IsProcessLAA();
bool HasLocalD3D9Dll();
bool IsSystemModulePath(HMODULE mod);
HMODULE FindLoadedSystemModule(const wchar_t *dllName);
ModelInfoTable ProbeModelInfoTable();

// Prevents modloader.asi VEH from misclassifying D3D11/DXGI worker SetThreadName (0x406D1388) as fatal,
// and isolates ModLoader's non-PID "GTA_PLUGIN_SDK" file mapping per process (#modloader+0xA34E).
void InstallModloaderExceptionGuard();
LPCSTR FormatModloaderSdkMappingName(LPCSTR lpName, DWORD pid, char out[32]) noexcept;

// Guards RxPipelineCreate (0x008057B0) against early third-party thread calls before RwEngineInit.
void InstallRxPipelineInitGuard();
void ShutdownRxPipelineInitGuard();

// Guards RwD3D9DynamicVertexBufferCreate (0x007F5A36) against NULL node->vb->Release() after TDR/OOM.
bool InstallRwDynVbNullGuardAt(uintptr_t site);
void InstallRwDynVbNullGuard();
void ShutdownRwDynVbNullGuard();

// Cleanly skips superseded standalone plugins (ModernFpsBoost, ModernDisplay, ModernTick) already built into ModernCore.
void InstallSupersededPluginGuard();
void ShutdownSupersededPluginGuard();

// Process-wide kernelbase!LoadLibraryExW hooks registered by D3D9Bridge outside the core->gfx DAG:
// preloads system d3d9.dll/dxgi.dll on the first LoadLibrary outside DllMain and redirects bare/local d3d9.dll loads.
using PreLoadLibraryFn      = void (*)();
using LoadLibraryRedirectFn = bool (*)(LPCWSTR path, wchar_t *outPath, size_t outCap);
void SetLoadLibraryBridgeHooks(PreLoadLibraryFn preLoad, LoadLibraryRedirectFn redirect);
void SetDllMainAttachActive(bool active);

// Invalidates RenderWare's CPU-side LastVertexDeclaration (and optionally LastFVF) cache on GTA:SA 1.0 US.
void InvalidateRwVertexCache(bool includeFvf, uintptr_t boundDecl = UINTPTR_MAX, uint32_t boundFvf = UINT32_MAX);

// Returns true when Radmir clientside.dll's broken JMP patch at 0x00747FAA is present on GTA:SA 1.0 US.
bool HasRadmirBadActivatePatch();

inline void UpdateRwVertexCacheValues(uint32_t &lastDecl, uint32_t &lastFvf, bool includeFvf,
                                     uintptr_t boundDecl, uint32_t boundFvf)
{
	// Native RenderWare paths can publish their new value before calling the device.
	if (lastDecl != boundDecl) lastDecl = UINT32_MAX;
	if (includeFvf && lastFvf != boundFvf) lastFvf = UINT32_MAX;
}

} // namespace mc
