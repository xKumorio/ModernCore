// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/async_upload_queue.h"

#include <cstdio>

int main()
{
	mc::gfx::AsyncUploadQueue<int> queue;
	int failures = 0;
	const auto check = [&](bool ok, const char *label) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", label); }
	};
	for (int i = 0; i < 32; ++i) queue.Push(int{i});
	auto first = queue.Take();
	check(!queue.HasPending() && first.size() == 32 && first.front() == 0 && first.back() == 31,
	      "detached batch keeps FIFO order and clears the pending flag");
	const auto firstCapacity = first.capacity();
	queue.Push(32);
	queue.Push(33);
	queue.Recycle(first);
	check(queue.HasPending(), "recycling preserves arrivals during a drain");
	auto second = queue.Take();
	check(second.size() == 2 && second[0] == 32 && second[1] == 33, "new arrivals stay in FIFO order");
	queue.Recycle(second);
	queue.Push(34);
	auto third = queue.Take();
	check(third.size() == 1 && third.front() == 34, "recycled storage carries only new operations");
	check(third.capacity() >= firstCapacity, "new batches reuse the detached vector's reserved capacity");
	queue.Recycle(third);
	check(queue.Take().empty() && !queue.HasPending(), "empty take produces no operations");
	// VA-scaled arena watermark (#319): shrinks from 32 MB under soft/critical VA pressure.
	check(mc::gfx::ComputeMidFrameArenaWatermarkBytes(1200u, false, 260u, 550u) == mc::gfx::kMidFrameUploadBytes,
	      "normal VA keeps 32 MB mid-frame arena watermark");
	check(mc::gfx::ComputeMidFrameArenaWatermarkBytes(1200u, true, 260u, 550u) == (8u * 1024u * 1024u),
	      "normal VA keeps 8 MB pre-render arena watermark");
	check(mc::gfx::ComputeMidFrameArenaWatermarkBytes(400u, false, 260u, 550u) == (12u * 1024u * 1024u),
	      "soft VA lowers mid-frame watermark to 12 MB");
	check(mc::gfx::ComputeMidFrameArenaWatermarkBytes(196u, false, 260u, 550u) == (4u * 1024u * 1024u),
	      "critical VA lowers mid-frame watermark to 4 MB");
	check(mc::gfx::ComputeMidFrameArenaWatermarkBytes(196u, true, 260u, 550u) == (2u * 1024u * 1024u),
	      "critical VA lowers pre-render watermark to 2 MB");
	return failures != 0;
}
