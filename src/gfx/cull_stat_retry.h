// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {

// The Hi-Z cull-statistics readback is polled with D3D11_MAP_FLAG_DO_NOT_WAIT while a snapshot is
// pending, and snapshotting is blocked until that pending sample is consumed. A readback that keeps
// answering DXGI_ERROR_WAS_STILL_DRAWING therefore has to be given up after a bounded number of
// consecutive failures, otherwise the adaptive two-phase Hi-Z heuristic never sees new occlusion
// numbers again for the rest of the session.
inline constexpr uint32_t kCullStatMapFailLimit = 8u;

inline bool ShouldParkCullStats(uint32_t consecutiveFailures)
{
	return consecutiveFailures >= kCullStatMapFailLimit;
}

} // namespace mc::gfx
