// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::retained {

// Staging counter for a draw stream whose only reset point is the game's End hook (health bars have
// no Begin hook). If a pass never reaches End — sentinel step-down, the bridge detaching mid-pass, a
// variant that calls Draw without End — the counter stays pinned at the capacity and every later
// draw is silently dropped, so the stream disappears for the rest of the session. Recovering a slot
// by discarding the stale batch bounds that to a single frame.
struct StageCounter {
	uint32_t count     = 0;
	uint32_t capacity  = 0;
	uint32_t overflows = 0; // stale batches dropped because End never ran

	int32_t Acquire()
	{
		if (count < capacity) return static_cast<int32_t>(count++);
		++overflows;
		if (capacity == 0u) { count = 0; return -1; }
		count = 1; // the stale batch is discarded, this slot starts the new one
		return 0;
	}

	void Reset() { count = 0; }
};

} // namespace mc::retained
