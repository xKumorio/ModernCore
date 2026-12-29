// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/tex_create_burst.h"

#include <stdio.h>

using mc::TexCreateBurst;
using mc::TexCreateKind;

static int failures = 0;

static void Check(bool ok, const char *what)
{
	if (!ok) {
		printf("FAIL: %s\n", what);
		++failures;
	}
}

int main()
{
	// Nothing created: the caller must omit the field entirely rather than print a zero descriptor.
	{
		TexCreateBurst b;
		TexCreateKind top{};
		Check(!b.Top(top), "empty burst has no top");
		Check(b.total == 0u && b.kinds == 0u, "empty burst has no totals");
		// 0x31545844 = DXT1, the descriptor of the 2041-create frame in the 1.4 log.
		b.Add(256u, 256u, 0x31545844u, 9u);
		Check(b.Top(top), "one add gives a top");
		Check(top.width == 256u && top.height == 256u && top.format == 0x31545844u && top.mips == 9u, "descriptor is kept verbatim");
		Check(top.count == 1u && b.total == 1u && b.kinds == 1u, "first add counted once");
	}

	// The real shape of the load-screen burst: 2041 copies of one descriptor.
	{
		TexCreateBurst b;
		for (int i = 0; i < 2041; ++i) b.Add(256u, 256u, 0x31545844u, 9u);
		TexCreateKind top{};
		Check(b.Top(top), "burst has a top");
		Check(top.count == 2041u, "identical descriptor is counted 2041 times");
		Check(b.kinds == 1u, "identical descriptor occupies one slot");
		Check(b.untracked == 0u, "identical descriptor never overflows");
	}

	// A tail of different textures must not displace the dominant one.
	{
		TexCreateBurst b;
		for (int i = 0; i < 2041; ++i) b.Add(256u, 256u, 0x31545844u, 9u);
		for (int i = 0; i < 7; ++i) b.Add(64u, 64u, 21u, 1u);
		TexCreateKind top{};
		Check(b.Top(top) && top.width == 256u && top.count == 2041u, "dominant descriptor wins over the tail");
		Check(b.total == 2048u && b.kinds == 2u, "totals cover both kinds");
	}

	// More distinct descriptors than slots: overflow is reported, never silently merged into a wrong kind.
	{
		TexCreateBurst b;
		for (unsigned i = 0; i < TexCreateBurst::kSlots; ++i) b.Add(16u + i, 16u, 21u, 1u);
		Check(b.kinds == TexCreateBurst::kSlots, "all slots used");
		Check(b.untracked == 0u, "filling the table is not overflow");
		b.Add(1024u, 1024u, 21u, 1u);
		Check(b.untracked == 1u, "ninth kind overflows");
		Check(b.total == TexCreateBurst::kSlots + 1u, "overflow still counts toward the total");
		Check(b.kinds == TexCreateBurst::kSlots, "overflow does not create a kind");
		TexCreateKind top{};
		Check(b.Top(top) && top.width == 16u, "top is the first of the equal counts");
	}

	// Reset must clear counts as well as descriptors, or the next tick inherits this one's peak.
	{
		TexCreateBurst b;
		for (int i = 0; i < 10; ++i) b.Add(32u, 32u, 21u, 1u);
		b.Reset();
		TexCreateKind top{};
		Check(!b.Top(top) && b.total == 0u && b.kinds == 0u && b.untracked == 0u, "reset clears everything");
	}

	if (failures == 0) printf("tex_create_burst: OK\n");
	return failures == 0 ? 0 : 1;
}
