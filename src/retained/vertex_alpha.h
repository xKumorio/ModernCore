// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

namespace mc::retained {

// RenderWare applies the alpha byte of prelit vertex colours only while
// rwRENDERSTATEVERTEXALPHAENABLE is set, and the SA D3D9 driver implements that state as
// D3DRS_ALPHABLENDENABLE. Honouring the byte without the blend state turns an opaque model that
// merely carries stale alpha in its prelit colours into a translucent one.
inline bool VertAlphaBlends(bool hasVertexAlpha, bool blendEnabled)
{
	return hasVertexAlpha && blendEnabled;
}

} // namespace mc::retained
