// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/static_texture_work.h"

#include <atomic>
#include <cstdio>

namespace {
struct Blocker {
	HANDLE started;
	HANDLE resume;
};

void Block(void *arg)
{
	auto &state = *static_cast<Blocker *>(arg);
	SetEvent(state.started);
	WaitForSingleObject(state.resume, INFINITE);
}

struct Conversion {
	unsigned runs = 0;
	DWORD thread = 0;
	unsigned pixel = 0;
};

void Convert(void *arg)
{
	auto &state = *static_cast<Conversion *>(arg);
	++state.runs;
	state.thread = GetCurrentThreadId();
	state.pixel = 0xff123456u;
}
}

int main()
{
	using mc::gfx::StaticTextureWork;
	auto pool = CreateThreadpool(nullptr);
	if (!pool) return 1;
	SetThreadpoolThreadMaximum(pool, 1u);
	TP_CALLBACK_ENVIRON env{};
	InitializeThreadpoolEnvironment(&env);
	SetThreadpoolCallbackPool(&env, pool);
	Blocker blocker{ CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr) };
	if (!blocker.started || !blocker.resume) return 1;
	StaticTextureWork occupied, pending, background;
	if (!occupied.Start(&env, Block, &blocker) ||
	    WaitForSingleObject(blocker.started, 5000) != WAIT_OBJECT_0) {
		SetEvent(blocker.resume);
		return 1;
	}
	Conversion immediate{}, prepared{};
	const bool enqueued = pending.Start(&env, Convert, &immediate);
	const bool wasPending = enqueued && !pending.Ready();
	if (enqueued) pending.Finish();
	const bool ranInline = immediate.runs == 1u && immediate.thread == GetCurrentThreadId() && immediate.pixel == 0xff123456u;
	SetEvent(blocker.resume);
	occupied.Finish();
	const bool scheduled = background.Start(&env, Convert, &prepared);
	const ULONGLONG deadline = GetTickCount64() + 5000u;
	while (scheduled && !background.Ready() && GetTickCount64() < deadline) Sleep(1);
	const bool wasReady = scheduled && background.Ready();
	if (scheduled) background.Finish();
	DestroyThreadpoolEnvironment(&env);
	CloseThreadpool(pool);
	CloseHandle(blocker.started);
	CloseHandle(blocker.resume);
	if (!wasPending || !ranInline || !wasReady || prepared.runs != 1u ||
	    prepared.thread == GetCurrentThreadId() || prepared.pixel != 0xff123456u) return 1;
	std::puts("static_texture_conversion: background publication and inline fallback PASS");
}
