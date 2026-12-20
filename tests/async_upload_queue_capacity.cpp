// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: the producer never grows its batch vector without bound. Growth is bounded to
// kMaxPendingOps, after which Push() reports the rejection so callers can degrade instead of the
// queue reallocating (and possibly throwing where /EHs-c- cannot catch) inside the producer lock.
#include "gfx/async_upload_queue.h"

#include <cstdio>

int main()
{
	mc::gfx::AsyncUploadQueue<int> queue;
	int failures = 0;
	const auto check = [&failures](bool ok, const char *label) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", label); }
	};

	for (size_t i = 0; i < mc::gfx::kMaxPendingOps; ++i)
		if (!queue.Push(static_cast<int>(i))) {
			check(false, "queue accepts operations up to the cap");
			break;
		}
	check(!queue.Push(-1), "the operation past the cap is rejected instead of growing the batch");
	check(queue.HasPending(), "rejections leave the pending batch intact");

	auto batch = queue.Take();
	check(batch.size() == mc::gfx::kMaxPendingOps, "the accepted batch is handed over whole");
	check(!batch.empty() && batch.front() == 0 && batch.back() == static_cast<int>(mc::gfx::kMaxPendingOps - 1u),
	      "batch keeps FIFO order");
	check(!queue.HasPending(), "taking clears the pending flag");

	queue.Recycle(batch);
	check(queue.Push(12345), "the queue is usable again after a drain");
	auto after = queue.Take();
	check(after.size() == 1u && after.front() == 12345, "post-drain push arrives intact");

	return failures != 0;
}
