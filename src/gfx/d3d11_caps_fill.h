// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <windows.h>

namespace mc::gfx {

// The D3DCAPS9 the bridge reports to the game: what a D3D9 device with SM3.0 promises, regardless of what
// the D3D11 adapter says. Kept out of d3d11_device_core.cpp, which sits right at the 1500-line CI limit.
void FillFallbackD3D9Caps(D3DCAPS9 &out, DWORD scanLineCap) noexcept;

// Patches the adapter's own caps into the bridge's claim (shader model, stream/RT limits, scan line).
void ApplyBridgeCapsOverrides(D3DCAPS9 &out, DWORD scanLineCap) noexcept;

} // namespace mc::gfx
