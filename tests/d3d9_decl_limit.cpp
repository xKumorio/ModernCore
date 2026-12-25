// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// CreateVertexDeclaration forwarded the array straight to the constructor, which copies up to 64 elements
// until it meets D3DDECL_END(): a declaration that never terminates was built from whatever memory
// followed the caller's array, and the resulting input layout described data that does not exist.

#include "gfx/d3d9_decl_limit.h"

#include <stdio.h>

namespace {

int g_fails = 0;

void Check(bool cond, const char *what, int line)
{
	if (cond) return;
	printf("FAIL line %d: %s\n", line, what);
	++g_fails;
}

struct Elem { uint8_t Stream; };

} // namespace

#define CHECK(expr) Check((expr), #expr, __LINE__)

int main()
{
	using namespace mc::gfx;

	const Elem twoThenEnd[] = { {0u}, {1u}, {kVertexDeclEndStream} };
	CHECK(VertexDeclElementCount(twoThenEnd, kMaxVertexDeclElements) == 3u);

	const Elem onlyEnd[] = { {kVertexDeclEndStream} };
	CHECK(VertexDeclElementCount(onlyEnd, kMaxVertexDeclElements) == 1u);

	// No terminator at all: the declaration is truncated and must be refused.
	const Elem noEnd[] = { {0u}, {0u}, {0u}, {0u} };
	CHECK(VertexDeclElementCount(noEnd, 4u) == 0u);

	// A terminator beyond the scan window is not found either.
	const Elem tooLong[70] = {};
	CHECK(VertexDeclElementCount(tooLong, kMaxVertexDeclElements) == 0u);

	CHECK(VertexDeclElementCount(static_cast<const Elem *>(nullptr), 4u) == 0u);
	CHECK(kMaxVertexDeclElements == 64u);
	CHECK(kVertexDeclEndStream == 0xFFu);

	if (g_fails == 0) printf("d3d9_decl_limit: OK\n");
	return g_fails == 0 ? 0 : 1;
}
