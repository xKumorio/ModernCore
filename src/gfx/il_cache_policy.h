// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// The input layout cache is bounded like the sampler / meta-CB / stretch-CB caches, but reaching the
// limit used to drop every entry at once. Every following draw then recreated its layout with
// CreateInputLayout - a pipeline compile per distinct declaration - which is a frame spike exactly when
// the scene already carries an unusual number of declarations. Evicting a batch keeps the hot entries.
inline constexpr uint32_t kInputLayoutCacheLimit = 1024u;
inline constexpr uint32_t kInputLayoutEvictBatch = 64u;

// A cached layout may be evicted only when nothing in the executor still points at it: not the layout
// bound to the context, not the one remembered for the current declaration/VS pair.
inline bool CanEvictInputLayout(const void *candidate, const void *bound, const void *cached) noexcept
{
	return candidate != nullptr && candidate != bound && candidate != cached;
}

} // namespace mc::gfx
