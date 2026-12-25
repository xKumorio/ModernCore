// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/il_cache_policy.h"
#include <cstdio>

using mc::gfx::CanEvictInputLayout;
using mc::gfx::kInputLayoutCacheLimit;
using mc::gfx::kInputLayoutEvictBatch;

int main()
{
	bool ok = true;
	int a = 0, b = 0, c = 0;

	// A plain entry can go.
	if (!CanEvictInputLayout(&a, &b, &c)) ok = false;
	// The bound layout and the remembered one must stay.
	if (CanEvictInputLayout(&a, &a, &c)) ok = false;
	if (CanEvictInputLayout(&a, &b, &a)) ok = false;
	// A null entry has nothing to release.
	if (CanEvictInputLayout(nullptr, &b, &c)) ok = false;
	// Nothing bound and nothing remembered: any entry qualifies.
	if (!CanEvictInputLayout(&a, nullptr, nullptr)) ok = false;

	// The batch must be smaller than the limit, otherwise eviction is the old full wipe again.
	static_assert(kInputLayoutEvictBatch > 0u && kInputLayoutEvictBatch < kInputLayoutCacheLimit,
	              "evict batch must stay strictly between 0 and cache limit");

	if (!ok) { std::printf("il_cache_policy: FAIL\n"); return 1; }
	std::printf("il_cache_policy: OK\n");
	return 0;
}
