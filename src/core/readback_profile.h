// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <array>
#include <stdint.h>
#include <stdio.h>

namespace mc {

struct ReadbackPhaseTicks {
	enum Part { Enqueue, Queue, PreExec, Exec, Prepare, Copy, Map, Finish, Count };
	std::array<int64_t, Count> ticks{};
	bool valid = false;

	static uint32_t ToUs(int64_t ticks, double usPerTick)
	{
		const double us = ticks * usPerTick;
		return us >= UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(us);
	}
};

// A slow readback is only actionable when the line telling us about it also says where the time went:
// a 512x512 A8R8G8B8 readback moves 1 MB, so 18.5 ms means waiting for the queue, not copying. The
// phases are already measured for every readback; this prints them into the bug-report line.
// Order is queue submission / queue wait / pre-exec / exec / prepare / copy / map / finish, in microseconds.
inline bool FormatReadbackPhasesUs(const ReadbackPhaseTicks &phases, double usPerTick, char *out, size_t cap)
{
	if (!out || cap == 0u) return false;
	out[0] = '\0';
	if (!phases.valid || !(usPerTick > 0.0)) return false;
	size_t n = 0;
	for (unsigned i = 0; i < ReadbackPhaseTicks::Count; ++i) {
		const uint32_t us = ReadbackPhaseTicks::ToUs(phases.ticks[i], usPerTick);
		const int w = snprintf(out + n, cap - n, i ? "/%u" : "%u", static_cast<unsigned>(us));
		if (w <= 0 || static_cast<size_t>(w) >= cap - n) { out[0] = '\0'; return false; }
		n += static_cast<size_t>(w);
	}
	return true;
}

struct ReadbackSubmitStamps {
	int64_t queued = 0, renderStart = 0, execStart = 0, execEnd = 0, copyStart = 0;
};

// [RenderThread] Returned with the pixels when the synchronous readback finishes.
struct ReadbackTimes {
	int64_t beforeCopy = 0;
	int64_t mapBegin = 0;
	int64_t mapEnd = 0;
	ReadbackSubmitStamps submit{};

	ReadbackPhaseTicks SplitSubmit(int64_t start, int64_t finish) const
	{
		const auto &s = submit;
		if (start <= 0 || s.queued < start || s.renderStart < s.queued || s.execStart < s.renderStart ||
		    s.execEnd < s.execStart || s.copyStart < s.execEnd || mapBegin < s.copyStart ||
		    mapEnd < mapBegin || finish < mapEnd)
			return {};
		return {{s.queued - start, s.renderStart - s.queued, s.execStart - s.renderStart,
		         s.execEnd - s.execStart, s.copyStart - s.execEnd, mapBegin - s.copyStart,
		         mapEnd - mapBegin, finish - mapEnd}, true};
	}
};

enum class ReadbackKind : uint8_t { Surface, Vertex, Index };

enum class SurfaceReadPath : uint8_t { Unknown, Front, Isolated, Submit, Direct };

struct SurfaceReads {
	uint32_t count = 0, front = 0, isolated = 0, submit = 0, direct = 0;
	uint32_t peakWidth = 0, peakHeight = 0;
	SurfaceReadPath peakPath = SurfaceReadPath::Unknown;
};

struct ReadbackProfile {
	uint32_t count = 0;
	float totalMs = 0, beforeCopyMs = 0, mapMs = 0, worstMs = 0;
	uint32_t vertex = 0, index = 0, failed = 0, untimedMap = 0;
	SurfaceReads surfaces{};
	float peakSurfaceMs = 0;
	uint32_t submitTimed = 0;
	std::array<uint32_t, ReadbackPhaseTicks::Count> submitUs{};
};

struct FrameReadbacks {
	uint64_t frame = 0;
	uint32_t count = 0;
	int64_t total = 0, beforeCopy = 0, map = 0, worst = 0;
	uint32_t vertex = 0, index = 0, failed = 0, untimedMap = 0;

	SurfaceReads surfaces{};
	int64_t peakSurface = 0;
	uint32_t submitTimed = 0;
	std::array<int64_t, ReadbackPhaseTicks::Count> submitTicks{};

	void Record(uint64_t id, int64_t start, int64_t finish, const ReadbackTimes &t,
	            ReadbackKind kind = ReadbackKind::Surface, bool ok = true,
	            SurfaceReadPath path = SurfaceReadPath::Unknown, uint32_t width = 0, uint32_t height = 0,
	            const ReadbackPhaseTicks &phases = {})
	{
		if (finish < start) return;
		if (frame != id) {
			*this = {};
			frame = id;
		}
		if (kind == ReadbackKind::Surface) {
			auto &s = surfaces;
			s.front += path == SurfaceReadPath::Front;
			s.isolated += path == SurfaceReadPath::Isolated;
			s.submit += path == SurfaceReadPath::Submit;
			s.direct += path == SurfaceReadPath::Direct;
			if (!s.count || finish - start > peakSurface) {
				peakSurface = finish - start;
				s.peakPath = path;
				s.peakWidth = width;
				s.peakHeight = height;
			}
			++s.count;
		}
		++count;
		vertex += kind == ReadbackKind::Vertex;
		index += kind == ReadbackKind::Index;
		failed += !ok;
		total += finish - start;
		if (finish - start > worst) worst = finish - start;
		if (start <= t.beforeCopy && t.beforeCopy <= t.mapBegin && t.mapBegin <= t.mapEnd && t.mapEnd <= finish) {
			beforeCopy += t.beforeCopy - start;
			map += t.mapEnd - t.mapBegin;
		} else ++untimedMap;
		if (phases.valid) {
			++submitTimed;
			for (unsigned i = 0; i < submitTicks.size(); ++i)
				submitTicks[i] += phases.ticks[i];
		}
	}

	ReadbackProfile Sample(uint64_t id, double msPerTick) const
	{
		if (frame != id) return {};
		ReadbackProfile profile{count, static_cast<float>(total * msPerTick), static_cast<float>(beforeCopy * msPerTick),
		                        static_cast<float>(map * msPerTick), static_cast<float>(worst * msPerTick),
		                        vertex, index, failed, untimedMap, surfaces, static_cast<float>(peakSurface * msPerTick),
		                        submitTimed};
		if (submitTimed)
			for (unsigned i = 0; i < submitTicks.size(); ++i)
				profile.submitUs[i] = ReadbackPhaseTicks::ToUs(submitTicks[i], msPerTick * 1000.0);
		return profile;
	}
};

} // namespace mc
