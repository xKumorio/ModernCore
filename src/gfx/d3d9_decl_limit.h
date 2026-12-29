// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// D3DVERTEXELEMENT9 declarations are terminated by D3DDECL_END(), whose Stream byte is 0xFF. The
// constructor scans for it and gives up after this many elements; a declaration without the terminator
// used to be accepted with whatever garbage followed it, so the input layout described memory the caller
// never wrote. D3D9 answers D3DERR_INVALIDCALL for a declaration it cannot terminate.
inline constexpr uint32_t kMaxVertexDeclElements = 64u;
inline constexpr uint8_t  kVertexDeclEndStream  = 0xFFu;

// Returns the number of elements up to and including the terminator, or 0 when there is none.
template <class Element>
inline uint32_t VertexDeclElementCount(const Element *elems, uint32_t maxElements) noexcept
{
	if (!elems) return 0u;
	for (uint32_t i = 0; i < maxElements; ++i)
		if (elems[i].Stream == kVertexDeclEndStream) return i + 1u;
	return 0u;
}

} // namespace mc::gfx
