// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc::gfx {

// A draw needs the buffers it reads from: stream 0 for every DrawPrimitive, plus an index buffer for the
// DrawIndexedPrimitive family. D3D9 answers D3DERR_INVALIDCALL when one is missing; emitting the draw
// instead handed the runtime a null binding and the geometry vanished without a trace.
inline bool DrawHasRequiredBindings(bool vertexStream0, bool indexBuffer, bool indexed) noexcept
{
	return vertexStream0 && (!indexed || indexBuffer);
}

} // namespace mc::gfx
