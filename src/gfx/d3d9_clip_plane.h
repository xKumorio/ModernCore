// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DMAXUSERCLIPPLANES; duplicated as a number so this header stays usable without d3d9types.h
// (the regression test builds on Linux, where the Windows SDK headers do not exist).
inline constexpr uint32_t kD3D9MaxUserClipPlanes = 32u;

// D3D9 keeps one float[4] per user clip plane and rejects an index past the limit with
// D3DERR_INVALIDCALL. GetClipPlane used to answer D3D_OK with four zeros for every index, so a caller
// could not tell "no plane was ever set" from "this bridge dropped the plane you set a frame ago".
inline bool IsValidClipPlaneIndex(uint32_t index) noexcept
{
	return index < kD3D9MaxUserClipPlanes;
}

} // namespace mc::gfx
