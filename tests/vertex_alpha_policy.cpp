// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: prelit vertex alpha is translucency only while RenderWare asked for blending.
// The skinned path used to read the alpha byte unconditionally and forced sd.alphaBlend = 1, which
// made peds whose prelit colours carry stale alpha render see-through.
#include "retained/vertex_alpha.h"

#include <stdio.h>

using namespace mc::retained;

int main()
{
	puts("[vertex_alpha_policy]");
	int failures = 0;
	const auto check = [&failures](bool ok, const char *label) {
		if (!ok) { ++failures; printf("  FAIL: %s\n", label); }
	};
	check(VertAlphaBlends(true, true), "vertex alpha with ALPHABLENDENABLE blends");
	check(!VertAlphaBlends(true, false), "vertex alpha without ALPHABLENDENABLE stays opaque");
	check(!VertAlphaBlends(false, true), "no vertex alpha never blends because of the blend state");
	check(!VertAlphaBlends(false, false), "nothing to blend");
	for (int va = 0; va < 2; ++va)
		for (int blend = 0; blend < 2; ++blend)
			check(VertAlphaBlends(va != 0, blend != 0) == (va != 0 && blend != 0),
			      "the predicate is exactly the conjunction of both inputs");
	if (failures) { printf("[vertex_alpha_policy] %d failure(s)\n", failures); return 1; }
	puts("[vertex_alpha_policy] OK");
	return 0;
}
