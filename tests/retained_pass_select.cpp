// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: retained pass selection must honour DFF (prelit) vertex alpha exactly when
// RenderWare does — i.e. when rwRENDERSTATEVERTEXALPHAENABLE, tracked as D3DRS_ALPHABLENDENABLE,
// is set — and the lit rigid vertex shaders must keep that alpha byte.
#include "retained/draw_pass.h"

#include <fstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace mc::retained;

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

DrawPassInputs Make(bool texHasAlpha, bool hasVertexAlpha, bool blendEnabled, bool zWrite,
                    bool alphaRefZero, bool carPipe, uint8_t matAlpha)
{
	DrawPassInputs in{};
	in.texHasAlpha    = texHasAlpha;
	in.hasVertexAlpha = hasVertexAlpha;
	in.blendEnabled   = blendEnabled;
	in.zWrite         = zWrite;
	in.alphaRefZero   = alphaRefZero;
	in.carPipe        = carPipe;
	in.matAlpha       = matAlpha;
	return in;
}

const char *Name(DrawPassKind k)
{
	switch (k) {
	case DrawPassKind::Solid:       return "Solid";
	case DrawPassKind::Cutout:      return "Cutout";
	case DrawPassKind::Transparent: return "Transparent";
	}
	return "?";
}

void ExpectPass(DrawPassInputs in, DrawPassKind want, const char *what)
{
	const DrawPassKind got = SelectDrawPass(in);
	if (got != want) {
		++g_failures;
		printf("  FAIL: %s (got %s, want %s)\n", what, Name(got), Name(want));
	}
}

void ExpectTranslucent(DrawPassInputs in, bool want, const char *what)
{
	if (IsTranslucentDraw(in) != want) {
		++g_failures;
		printf("  FAIL: %s\n", what);
	}
}

// Reads a whole source file so the shader half of the fix is guarded too.
// std::ifstream, not fopen: MSVC /W4 /WX rejects the CRT deprecation warning (C4996).
bool ReadFile(const char *path, char *out, size_t cap)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) return false;
	f.read(out, static_cast<std::streamsize>(cap - 1u));
	const auto n = static_cast<size_t>(f.gcount());
	out[n] = '\0';
	return n > 0u;
}

} // namespace

int main()
{
	puts("[retained_pass_select]");

	// Lit prelit geometry with vertex alpha and blending enabled is a DFF gradient decal:
	// it must be blended (Cutout: blend ON, ZWrite ON), never Solid.
	ExpectPass(Make(false, true, true, true, true, false, 255u), DrawPassKind::Cutout,
	           "lit vertex alpha + ALPHABLENDENABLE blends");
	ExpectTranslucent(Make(false, true, true, true, true, false, 255u), true,
	                  "lit vertex alpha + ALPHABLENDENABLE is translucent");

	// Vertex alpha without blending is ignored by RenderWare: the alpha byte must not make the
	// draw translucent on its own, otherwise opaque world geometry starts blending.
	ExpectPass(Make(false, true, false, true, true, false, 255u), DrawPassKind::Solid,
	           "vertex alpha without ALPHABLENDENABLE stays opaque");
	ExpectTranslucent(Make(false, true, false, true, true, false, 255u), false,
	                  "vertex alpha without ALPHABLENDENABLE is not translucent");

	// Regression guards for the states that already worked.
	ExpectPass(Make(true, false, false, true, true, false, 255u), DrawPassKind::Cutout,
	           "texture alpha keeps the cutout pass");
	ExpectPass(Make(false, false, false, true, true, false, 100u), DrawPassKind::Transparent,
	           "material alpha with zero ALPHAREF stays transparent");
	ExpectPass(Make(false, false, true, true, false, false, 100u), DrawPassKind::Cutout,
	           "material alpha with a live ALPHAREF stays cutout");
	ExpectPass(Make(false, false, false, false, true, false, 255u), DrawPassKind::Transparent,
	           "ZWrite off always stays transparent");
	// The car pipe keeps ZWrite for translucent paint, so it never drops into the sorted
	// Transparent pass; material alpha alone still lands in the blended Cutout pass.
	ExpectPass(Make(false, false, false, true, true, true, 100u), DrawPassKind::Cutout,
	           "car pipe keeps ZWrite but still blends material alpha");
	ExpectPass(Make(false, true, false, true, true, true, 255u), DrawPassKind::Solid,
	           "car pipe with vertex alpha and no blend stays solid");
	ExpectPass(Make(false, true, true, true, true, true, 255u), DrawPassKind::Cutout,
	           "car pipe vertex alpha blends when the game asked for it");

	uint8_t minAlpha = 255u;
	for (int blend = 0; blend < 2; ++blend) {
		for (int va = 0; va < 2; ++va) {
			DrawPassInputs in = Make(false, va != 0, blend != 0, true, true, false, minAlpha);
			ExpectTranslucent(in, (va != 0 && blend != 0),
			                  "translucency tracks vertex alpha AND blend only");
		}
	}

	// Shader guard: the lit rigid paths must output prelit alpha (issue #133). The skinned path
	// already did; the rigid and merged-opaque lit paths dropped it.
	static char src[1 << 20];
	if (ReadFile("src/gfx/retained_shaders.cpp", src, sizeof(src))) {
		Check(strstr(src, "saturate(mCol.rgb * lit + extraPrelit), vCol.a * mCol.a") != nullptr,
		      "rigid lit VS keeps prelit vertex alpha");
		Check(strstr(src, "saturate(mCol.rgb * (aCol * aProp + sCol * (dProp * ndotl) + prelitAdd)), vCol.a * mCol.a") != nullptr,
		      "merged-opaque lit VS keeps prelit vertex alpha");
		static char cap[1 << 20];
		if (ReadFile("src/retained/leaf_capture.cpp", cap, sizeof(cap)))
			Check(strstr(cap, "DebugSessionRecordVertexAlphaDraw(BlendsVertexAlpha(passIn) ? 1u : 2u)") != nullptr,
			      "leaf capture reports the vertex-alpha blend split");
	} else {
		printf("  SKIP: retained_shaders.cpp not reachable from the working directory\n");
	}

	if (g_failures) {
		printf("[retained_pass_select] %d failure(s)\n", g_failures);
		return 1;
	}
	puts("[retained_pass_select] OK");
	return 0;
}
