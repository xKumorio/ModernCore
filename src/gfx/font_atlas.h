// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#pragma once

#include <windows.h>

namespace mc::gfx {

// Tier-0 version-agnostic text cache: wraps ID3DXFont in d3dx9_25..43.dll with a GDI glyph atlas.
void HookD3DX9FontExports(HMODULE hD3DX);

} // namespace mc::gfx
