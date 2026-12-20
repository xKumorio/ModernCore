// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: a staging counter whose only reset point is the game's End hook must recover
// from a pass that never reached End instead of staying pinned at the capacity and dropping every
// later draw for the rest of the session.
#include "retained/stage_counter.h"

#include <stdio.h>

using namespace mc::retained;

namespace {

int g_failures = 0;

void Check(bool cond, const char *what)
{
	if (!cond) { ++g_failures; printf("  FAIL: %s\n", what); }
}

} // namespace

int main()
{
	puts("[stage_counter]");

	// Normal pass: slots are handed out in order, nothing is dropped.
	StageCounter c{ 0u, 4u, 0u };
	Check(c.Acquire() == 0, "first slot is 0");
	Check(c.Acquire() == 1, "second slot is 1");
	c.Reset(); // End hook
	Check(c.count == 0u, "End resets the batch");
	Check(c.overflows == 0u, "a completed pass never counts an overflow");
	Check(c.Acquire() == 0, "slots restart after End");

	// A pass that never reached End: the counter must hand the slot back, not go silent.
	StageCounter pinned{ 0u, 3u, 0u };
	Check(pinned.Acquire() == 0, "0");
	Check(pinned.Acquire() == 1, "1");
	Check(pinned.Acquire() == 2, "2");
	Check(pinned.Acquire() == 0, "pinned counter reuses slot 0");
	Check(pinned.overflows == 1u, "the stale batch is counted");
	Check(pinned.Acquire() == 1, "the stream keeps flowing afterwards");
	Check(pinned.Acquire() == 2, "and keeps filling in order");

	// Degenerate capacity must not produce a writeable slot.
	StageCounter empty{ 0u, 0u, 0u };
	Check(empty.Acquire() < 0, "zero capacity never yields a slot");

	// A long-running stream with periodic missed Ends stays bounded and keeps producing slots.
	StageCounter soak{ 0u, 256u, 0u };
	bool sawOverflow = false;
	int32_t lastSlot = -1;
	for (uint32_t i = 0; i < 100000u; ++i) {
		const int32_t s = soak.Acquire();
		if (s < 0) { Check(false, "soak never fails to hand out a slot"); break; }
		lastSlot = s;
		if ((i % 1000u) == 999u) { /* End runs most frames */ soak.Reset(); }
		if (soak.overflows > 0u) sawOverflow = true;
	}
	Check(lastSlot >= 0, "soak keeps producing slots");
	Check(soak.count <= soak.capacity, "soak stays inside capacity");
	Check(sawOverflow, "soak exercised the recovery path");

	if (g_failures) { printf("[stage_counter] %d failure(s)\n", g_failures); return 1; }
	puts("[stage_counter] OK");
	return 0;
}
