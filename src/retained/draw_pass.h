// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::retained {

// Pass selection for the retained static-world bridge. Kept free of D3D/Windows types so the
// policy is unit-testable on the host (tests/retained_pass_select.cpp).
//
// RenderWare honours the alpha byte of prelit vertex colours only while
// rwRENDERSTATEVERTEXALPHAENABLE is set, and the SA D3D9 driver implements that state as
// D3DRS_ALPHABLENDENABLE. Two failure modes follow from getting this wrong:
//   - reading vertex alpha without the blend state turns opaque geometry translucent;
//   - ignoring it flattens vertex-alpha gradients (DFF dirt/ice decals) into hard seams.
struct DrawPassInputs {
	bool    texHasAlpha;    // base texture carries an alpha channel
	bool    hasVertexAlpha; // some prelit vertex colour in this submesh has alpha < 255
	bool    blendEnabled;   // D3DRS_ALPHABLENDENABLE captured for this draw
	bool    zWrite;
	bool    alphaRefZero;   // D3DRS_ALPHAREF == 0
	bool    carPipe;        // CVehiclePipe / CCarPipe: GTA keeps material alpha opaque there
	uint8_t matAlpha;
};

enum class DrawPassKind : uint8_t {
	Solid       = 0, // no blending, ZWrite
	Cutout      = 1, // blend ON, ZWrite ON, optional alpha test
	Transparent = 2, // blend ON, back-to-front
};

inline bool BlendsVertexAlpha(const DrawPassInputs &in)
{
	return in.hasVertexAlpha && in.blendEnabled;
}

inline bool IsTranslucentDraw(const DrawPassInputs &in)
{
	return in.texHasAlpha || BlendsVertexAlpha(in) || in.matAlpha < 255u;
}

inline DrawPassKind SelectDrawPass(const DrawPassInputs &in)
{
	if (!in.zWrite || (!in.carPipe && in.matAlpha < 255u && in.alphaRefZero))
		return DrawPassKind::Transparent;
	if (IsTranslucentDraw(in)) return DrawPassKind::Cutout;
	return DrawPassKind::Solid;
}

} // namespace mc::retained
