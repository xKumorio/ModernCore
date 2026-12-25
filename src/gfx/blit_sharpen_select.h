// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

enum class BlitSharpenKind : uint8_t { None, Gamma, Plain };

// Which sharpen shader the final blit may use, if any.
//
// Gamma and Plain are two different shaders of the same source, not a flag: the gamma variants sample the
// 256-entry ramp from t1/s1, and a device whose game never touched the gamma ramp has nothing bound there,
// so using them would return black. An earlier version gated sharpening behind `useGamma` and therefore
// never applied it in the default case - that is the whole reason this rule is a function with a test
// instead of a condition inside the blit.
//
// The MSAA resolve owns the pass when it runs (its own shader already writes the backbuffer); sharpen
// never applies there, same as the gamma ramp.
inline BlitSharpenKind ChooseBlitSharpen(bool resolveMsaa, bool applyGamma, bool hasGammaLut, uint32_t level) noexcept
{
	if (resolveMsaa) return BlitSharpenKind::None;
	if (level < 1u || level > 3u) return BlitSharpenKind::None;
	return (applyGamma && hasGammaLut) ? BlitSharpenKind::Gamma : BlitSharpenKind::Plain;
}

} // namespace mc::gfx
