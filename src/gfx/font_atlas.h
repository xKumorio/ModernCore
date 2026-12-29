// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>
#include <windows.h>

namespace mc::gfx {

struct SampWorldFontSpec {
	int32_t  lfHeight       = 0;
	uint32_t weight         = FW_BOLD;
	uint8_t  italic         = 0u;
	uint8_t  charSet        = DEFAULT_CHARSET;
	uint8_t  quality        = ANTIALIASED_QUALITY;
	uint8_t  pitchAndFamily = DEFAULT_PITCH;
	uint32_t generation     = 0u;
	wchar_t  faceName[32]   = L"Arial";
};

// Tier-0 version-agnostic text cache: wraps ID3DXFont in d3dx9_25..43.dll with a GDI glyph atlas.
void HookD3DX9FontExports(HMODULE hD3DX);

// Optional callback injected from composition root (src/main.cpp) to record D3DXVec3Project world anchors.
using FontAtlasScreenAnchorFn = void (*)(float wx, float wy, float wz, float sx, float sy, float clipW);
void SetFontAtlasScreenAnchorCallback(FontAtlasScreenAnchorFn fn);

// Thread-safe snapshot of SA-MP CFonts::m_pLittleFont (used by nametags & 3D labels, obeys /fontsize & sa-mp.cfg).
bool GetSampWorldFontSpec(SampWorldFontSpec &out);

// Private IID used by FontAtlas to unwrap third-party IDirect3DDevice9 proxies (SAMPFUNCS, vorbisfile, etc.)
// back to the canonical registered ProxyD3D11Device9 without relying on raw pointer equality (#258/#459727).
inline constexpr GUID kIidMcFontAtlasDevice =
	{ 0x8F4C2A19u, 0x6B7Eu, 0x4D31u, { 0x9Au, 0x52u, 0xE1u, 0x0Cu, 0x73u, 0x84u, 0xB5u, 0xF2u } };

// Thread-local fallback probe invoked by ProxyD3D11Device9::GetDeviceCaps for proxies that do not forward unknown IIDs.
void ObserveFontAtlasDeviceProbe(const void *devPtr) noexcept;

// Shared font-atlas cache lifecycle hooks (void* keys stay agnostic to test/proxy device types).
void RegisterFontAtlasCacheDevice(const void *devPtr);
void UnregisterFontAtlasCacheDevice(const void *devPtr);
void InvalidateFontAtlasCache(const void *devPtr);
void TrimIdleFontAtlasCache(const void *devPtr);
void ReleaseFontAtlasCacheIfOnlyRefs(const void *devPtr, uint32_t remainingRefs);

} // namespace mc::gfx
