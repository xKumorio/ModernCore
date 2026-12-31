// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace mc {

struct ModelInfoTable {
	void   **ptrs  = nullptr;
	int32_t  count = 0;
	int32_t  minId = 0;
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

// Measures committed writable bytes immediately before `p` within the same allocation (cold path).
// Used to bound center-biased tables such as SA-MP 0.3.DL-R1 ms_modelInfoPtrs (negative object IDs -1000..-30000).
inline size_t WritableBytesBeforePtr(const void *p, size_t maxBytes = 32768u * sizeof(void *)) noexcept
{
	const uintptr_t start = reinterpret_cast<uintptr_t>(p);
	if (start < 0x10000u || maxBytes == 0u) return 0u;
	auto isWritable = [](DWORD protect) -> bool {
		if ((protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0u) return false;
		const DWORD base = protect & 0xFFu;
		return base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
		       base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
	};
	MEMORY_BASIC_INFORMATION mbi{};
	if (!VirtualQuery(p, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT || !isWritable(mbi.Protect))
		return 0u;
	const void *const allocBase = mbi.AllocationBase;
	uintptr_t cur = start;
	size_t total = 0u;
	for (int guard = 0; guard < 64 && total < maxBytes; ++guard) {
		const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
		if (cur <= base) break;
		const size_t chunk = static_cast<size_t>(cur - base);
		const size_t rem = maxBytes - total;
		if (chunk >= rem) return maxBytes;
		total += chunk;
		if (base <= 0x10000u) break;
		cur = base;
		if (!VirtualQuery(reinterpret_cast<const void *>(base - 1u), &mbi, sizeof(mbi))) break;
		if (mbi.AllocationBase != allocBase || mbi.State != MEM_COMMIT || !isWritable(mbi.Protect)) break;
	}
	return total;
}

// Lower bound for signed int16_t model IDs on center-biased relocated ms_modelInfoPtrs (e.g. SA-MP 0.3.DL -1000..-30000).
inline int32_t ComputeModelInfoMinId(uintptr_t ptrsAddr, bool uint16Index, size_t writableBytesBefore) noexcept
{
	if (ptrsAddr == 0x00A9B0C8u || uint16Index) return 0;
	const size_t entries = writableBytesBefore / sizeof(void *);
	const size_t clamped = (entries > 32768u) ? 32768u : entries;
	return -static_cast<int32_t>(clamped);
}

inline bool IsValidModelInfoId(int32_t id, int32_t minId, int32_t count, bool uint16Index) noexcept
{
	if (uint16Index)
		return id >= 0 && id != 0xFFFF && id < count;
	if (id == -1) return false;
	return id >= minId && id < count;
}

// Reads the active ms_modelInfoPtrs base address across both unhooked core GTA 1.0 US sites
// (SetupEntityVisibility, PreRender, CPed::SetModelIndex, CPed::PreRender, AddPedModel, RequestModel)
// and hooked sites so late relocations by SA-MP 0.3.DL, CodsMP, OLA, or FLA are always detected.
inline uintptr_t ScanLiveModelInfoPtrs() noexcept
{
	static constexpr struct { uintptr_t addr; uint8_t b0, b1, b2; } kSites[] = {
		{ 0x00403DA4u, 0x8Bu, 0x04u, 0x85u }, // CModelInfo::GetModelInfo
		{ 0x0055423Du, 0x8Bu, 0x3Cu, 0x85u }, // CRenderer::SetupEntityVisibility (unhooked)
		{ 0x00535FB0u, 0x8Bu, 0x3Cu, 0x85u }, // CEntity::PreRender (unhooked)
		{ 0x005E48B2u, 0x8Bu, 0x3Cu, 0x8Du }, // CPed::SetModelIndex (unhooked)
		{ 0x005E8EF9u, 0x8Bu, 0x0Cu, 0x95u }, // CPed::PreRender (unhooked)
		{ 0x004C67C2u, 0x89u, 0x34u, 0x8Du }, // CModelInfo::AddPedModel (unhooked)
		{ 0x00408894u, 0x8Bu, 0x0Cu, 0xADu }, // CStreaming::RequestModel (unhooked)
		{ 0x00533162u, 0x8Bu, 0x04u, 0x8Du }, // CEntity::SetModelIndex (unhooked)
		{ 0x0053454Au, 0x8Bu, 0x0Cu, 0x85u }, // CEntity::GetIsOnScreen
		{ 0x005343FAu, 0x8Bu, 0x0Cu, 0x85u }, // CEntity::GetIsTouching
		{ 0x004C5A40u, 0x8Bu, 0x04u, 0x8Du }, // CModelInfo::GetModelInfo(range)
	};
	uintptr_t fallback = 0u;
	for (const auto &s : kSites) {
		const auto *p = reinterpret_cast<const uint8_t *>(s.addr);
		if (p[0] == s.b0 && p[1] == s.b1 && p[2] == s.b2) {
			uintptr_t arr = 0u;
			memcpy(&arr, p + 3, 4);
			if (arr >= 0x10000u) {
				if (arr != 0x00A9B0C8u) return arr;
				if (fallback == 0u) fallback = arr;
			}
		}
	}
	return fallback;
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
