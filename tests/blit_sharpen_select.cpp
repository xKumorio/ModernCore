// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/blit_sharpen_select.h"

#include <initializer_list>
#include <stdio.h>

using mc::gfx::BlitSharpenKind;
using mc::gfx::ChooseBlitSharpen;

static int failures = 0;

static void Check(BlitSharpenKind got, BlitSharpenKind want, const char *what)
{
	if (got != want) {
		printf("FAIL: %s (got %d, want %d)\n", what, static_cast<int>(got), static_cast<int>(want));
		++failures;
	}
}

int main()
{
	// Off by default, and out-of-range values are off rather than clamped: SharpenBlit is an INI number.
	for (uint32_t level : {0u, 4u, 99u})
		Check(ChooseBlitSharpen(false, true, true, level), BlitSharpenKind::None, "off level stays off at 0 and out of range");

	// The bug the reviewer found: with no gamma ramp the feature must still apply, through the plain shader.
	// applyGamma == false is the normal case (the game did not change the ramp).
	Check(ChooseBlitSharpen(false, false, false, 2u), BlitSharpenKind::Plain, "no gamma ramp uses the plain variant");
	// A ramp that exists but whose LUT was never bound would sample an unbound t1 and return black.
	Check(ChooseBlitSharpen(false, true, false, 2u), BlitSharpenKind::Plain, "applyGamma without a bound LUT uses plain");
	Check(ChooseBlitSharpen(false, false, true, 2u), BlitSharpenKind::Plain, "no applyGamma uses plain even if a LUT is bound");

	// Only a device that really applies its ramp gets the LUT-sampling variant.
	Check(ChooseBlitSharpen(false, true, true, 1u), BlitSharpenKind::Gamma, "gamma on with a LUT uses the gamma variant");
	Check(ChooseBlitSharpen(false, true, true, 3u), BlitSharpenKind::Gamma, "gamma variant at every level");

	// The MSAA resolve shader owns the pass whenever it runs, on every other axis.
	Check(ChooseBlitSharpen(true, true, true, 2u), BlitSharpenKind::None, "resolve owns the pass (gamma)");
	Check(ChooseBlitSharpen(true, false, false, 2u), BlitSharpenKind::None, "resolve owns the pass (plain)");

	if (failures == 0) printf("blit_sharpen_select: OK\n");
	return failures == 0 ? 0 : 1;
}
