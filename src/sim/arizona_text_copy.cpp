// ModernCore by Softik Inquisitor (https://github.com/xKumorio/ModernCore), modified in the xinitkey/ModernCore fork.
// SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "arizona_text_copy.h"
#include "arizona_text_copy_policy.h"
#include "module_code.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/rw_types.h"
#include "../gfx/d3d11_device9.h"

#include <windows.h>

namespace mc::sim {

namespace {

constexpr uint8_t kRwRasterLockHead[8] = { 0x8B, 0x44, 0x24, 0x08, 0x8B, 0x54, 0x24, 0x0C };

// [SimThread] only.
uintptr_t      g_readReturn = 0u, g_done = 0u;
void          *g_origLock   = nullptr;
bool           g_finished   = false;
uint32_t       g_tries      = 0u;
ULONGLONG      g_nextMs     = 0u;
TextCopyCounts g_counts;

gfx::D11Texture9 *RasterTexture(const rw::RwRaster *raster)
{
	int32_t extOff = 0;
	if (!raster || !SafeReadBytes(reinterpret_cast<const void *>(gta::kRwD3D9RasterExtOffset), &extOff, 4) || extOff <= 0)
		return nullptr;
	const auto *ext = reinterpret_cast<const rw::RwD3D9RasterExt *>(reinterpret_cast<const uint8_t *>(raster) + extOff);
	const void *vtbl = gfx::D11Texture9::StaticVtbl();
	if (!ext->texture || !vtbl || *static_cast<const void *const *>(ext->texture) != vtbl) return nullptr;
	return static_cast<gfx::D11Texture9 *>(static_cast<IDirect3DTexture9 *>(ext->texture));
}

bool __cdecl CopyTextRaster(const rw::RwRaster *dst, const rw::RwRaster *src)
{
	gfx::D11Texture9 *const to = RasterTexture(dst), *const from = RasterTexture(src);
	const bool copied = to && from && to->OwnerDevice() && to->OwnerDevice()->CopyTargetToTexture(from, to);
	++(copied ? g_counts.gpu : g_counts.cpu);
	return copied;
}

// Replaces RwRasterLock. Only the client's read of its text target is answered here: at that moment edi holds the
// final raster, and after a copy on the graphics card the client goes straight to its own exit.
__declspec(naked) void HkRwRasterLock()
{
	__asm {
		mov  eax, dword ptr [esp]
		cmp  eax, g_readReturn
		jne  pass
		push dword ptr [esp + 4]
		push edi
		call CopyTextRaster
		add  esp, 8
		test al, al
		jz   pass
		add  esp, 16 // the return address and three arguments
		mov  al, 1
		jmp  dword ptr [g_done]
	pass:
		jmp  dword ptr [g_origLock]
	}
}

bool Install(HMODULE mod)
{
	const uint8_t *code = nullptr;
	size_t    codeSize = 0u;
	uintptr_t end = 0u;
	if (!FindModuleCode(mod, code, codeSize, end)) return false;
	const TextCopySite site = FindTextCopySite(code, codeSize);
	if (site.readReturn == 0u) return false;
	int32_t rel = 0;
	memcpy(&rel, code + site.lockCall + 1u, 4);
	const uint8_t *const stub = code + site.readReturn + rel;
	if (stub < code || stub >= code + codeSize || !IsRasterLockStub(stub, static_cast<size_t>(code + codeSize - stub))) return false;
	g_done       = reinterpret_cast<uintptr_t>(code + site.done);
	g_readReturn = reinterpret_cast<uintptr_t>(code + site.readReturn);
	if (PatchTrampoline(gta::kRwRasterLock, sizeof(kRwRasterLockHead), kRwRasterLockHead,
	                    reinterpret_cast<void *>(&HkRwRasterLock), &g_origLock) && g_origLock) return true;
	g_readReturn = 0u;
	return false;
}

} // namespace

void TickArizonaTextCopy()
{
	if (g_finished) return;
	const ULONGLONG now = GetTickCount64();
	if (now < g_nextMs) return;
	g_nextMs = now + 500u;
	const HMODULE mod = GetModuleHandleW(L"core.asi");
	if (!mod) {
		g_finished = ++g_tries >= 60u; // not Arizona
		return;
	}
	g_finished = true;
	bool found = false;
	__try {
		found = IsGta10US() && Install(mod);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		found = false;
	}
	LogInfo("ArizonaText: %s", found ? "drawn texts stay on the graphics card" : "unknown client version, texts go through memory as before");
}

TextCopyCounts TakeArizonaTextCopyCounts()
{
	const TextCopyCounts taken = g_counts;
	g_counts = {};
	return taken;
}

} // namespace mc::sim
