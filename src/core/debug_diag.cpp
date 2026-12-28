// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "debug_diag.h"
#include "config.h"
#include "log.h"
#include "sentinel.h"
#include "telemetry.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

namespace mc {

namespace {

DiagCounters g_diag;
std::atomic<bool>     g_dumpRequested{ false };
std::atomic<bool>     g_simDumpActive{ false };
std::atomic<bool>     g_renderDumpActive{ false };
std::atomic<uint32_t> g_dumpTargetSeq{ 0 };
std::atomic<uint64_t> g_dumpSimFrameId{ 0 };

SRWLOCK g_dumpLock   = SRWLOCK_INIT;
HANDLE  g_dumpDoneEv = nullptr;
FILE   *g_dumpFile   = nullptr;
char    g_dumpPath[MAX_PATH] = {};

uint32_t g_nextDumpTicket = 0;
uint32_t g_reportDumpTicket = 0;
// [SimThread/RenderThread under g_dumpLock] Keeps the first 32 KiB of RenderThread
// execution (Clear + sky + early 3D passes) plus the last 64 KiB tail (PostFX + HUD).
struct ReportTail {
	char renderHead[kReportRenderHeadBytes]{};
	size_t renderHeadSize = 0;
	size_t renderTotal = 0;
	bool inRender = false;
	char data[kReportTailBytes]{};
	size_t cursor = 0, size = 0;
	bool recording = false;

	void Reset()
	{
		renderHeadSize = 0;
		renderTotal = 0;
		inRender = false;
		cursor = 0;
		size = 0;
	}

	void BeginRender()
	{
		renderHeadSize = 0;
		renderTotal = 0;
		inRender = true;
	}

	void Append(const char *src, size_t n)
	{
		if (!src || !n) return;
		if (inRender) {
			if (renderHeadSize < sizeof(renderHead)) {
				const size_t avail = sizeof(renderHead) - renderHeadSize;
				const size_t take = n < avail ? n : avail;
				memcpy(renderHead + renderHeadSize, src, take);
				renderHeadSize += take;
			}
			renderTotal += n;
		}
		if (n >= sizeof(data)) {
			memcpy(data, src + (n - sizeof(data)), sizeof(data));
			cursor = 0;
			size = sizeof(data);
			return;
		}
		const size_t first = n < sizeof(data) - cursor ? n : sizeof(data) - cursor;
		memcpy(data + cursor, src, first);
		if (n > first) memcpy(data, src + first, n - first);
		cursor = (cursor + n) % sizeof(data);
		size = size + n < sizeof(data) ? size + n : sizeof(data);
	}

	size_t CopyTail(char *dst) const
	{
		const size_t start = (cursor + sizeof(data) - size) % sizeof(data);
		const size_t first = size < sizeof(data) - start ? size : sizeof(data) - start;
		memcpy(dst, data + start, first);
		if (size > first) memcpy(dst + first, data, size - first);
		return size;
	}

	size_t Copy(char *dst, size_t capacity) const
	{
		if (!dst || !size) return 0;
		if (renderTotal <= sizeof(data)) {
			if (size > capacity) return 0;
			return CopyTail(dst);
		}
		const size_t evicted = renderTotal - sizeof(data);
		const size_t headBytes = evicted < renderHeadSize ? evicted : renderHeadSize;
		char sep[96]{};
		size_t sepLen = 0;
		if (evicted > renderHeadSize) {
			const int n = _snprintf_s(sep, sizeof(sep), _TRUNCATE,
			                          "\n--- [RENDER DUMP MIDDLE OMITTED: %zu bytes] ---\n",
			                          evicted - renderHeadSize);
			if (n > 0) sepLen = static_cast<size_t>(n);
		}
		const size_t total = headBytes + sepLen + size;
		if (total > capacity) return 0;
		size_t pos = 0;
		if (headBytes) { memcpy(dst + pos, renderHead, headBytes); pos += headBytes; }
		if (sepLen)    { memcpy(dst + pos, sep, sepLen);           pos += sepLen; }
		pos += CopyTail(dst + pos);
		return pos;
	}
} g_reportTail;

uint32_t ArmFrameDump(bool owned, uint32_t replaceTicket)
{
	AcquireSRWLockExclusive(&g_dumpLock);
	const bool active = g_dumpRequested.load(std::memory_order_relaxed) || g_dumpFile || g_reportTail.recording;
	const bool occupied = g_reportDumpTicket && g_reportDumpTicket != replaceTicket;
	if (active || occupied) {
		ReleaseSRWLockExclusive(&g_dumpLock);
		return 0;
	}
	if (!owned && g_dumpPath[0]) {
		DeleteFileA(g_dumpPath);
		g_dumpPath[0] = 0;
	}
	if (owned && ++g_nextDumpTicket == 0) ++g_nextDumpTicket;
	const uint32_t ticket = owned ? g_nextDumpTicket : 0;
	g_reportDumpTicket = ticket;
	g_reportTail.Reset();
	if (!g_dumpDoneEv) g_dumpDoneEv = CreateEventW(nullptr, TRUE, TRUE, nullptr);
	if (g_dumpDoneEv) ResetEvent(g_dumpDoneEv);
	g_dumpRequested.store(true, std::memory_order_release);
	ReleaseSRWLockExclusive(&g_dumpLock);
	return ticket;
}

void WriteDumpRaw(const char *line)
{
	AcquireSRWLockExclusive(&g_dumpLock);
	if (g_reportTail.recording) {
		g_reportTail.Append(line, strlen(line));
		g_reportTail.Append("\n", 1);
	} else if (g_dumpFile) {
		fputs(line, g_dumpFile);
		fputc('\n', g_dumpFile);
	}
	ReleaseSRWLockExclusive(&g_dumpLock);
}

} // namespace

DiagCounters &Diag()
{
	return g_diag;
}

void RequestFrameDump()
{
	ArmFrameDump(false, 0);
}

uint32_t RequestReportFrameDump(uint32_t replaceTicket)
{
	return ArmFrameDump(true, replaceTicket);
}

size_t TakeReportFrameDump(uint32_t ticket, char *tail, size_t capacity)
{
	if (!ticket) return 0;
	AcquireSRWLockExclusive(&g_dumpLock);
	size_t bytes = 0;
	if (g_reportDumpTicket == ticket) {
		if (!g_reportTail.recording)
			bytes = g_reportTail.Copy(tail, capacity);
		g_dumpRequested.store(false, std::memory_order_release);
		g_reportDumpTicket = 0;
	}
	ReleaseSRWLockExclusive(&g_dumpLock);
	return bytes;
}

bool IsSimDumpActive()
{
	return g_simDumpActive.load(std::memory_order_relaxed);
}

bool IsRenderDumpActive()
{
	return g_renderDumpActive.load(std::memory_order_relaxed);
}

void DebugDumpOnSimFrameStart(uint64_t frameId, uint32_t cmdSeq, bool menuActive, bool focused,
                              bool d3dCursor, uint32_t rtW, uint32_t rtH)
{
	if (!g_dumpRequested.load(std::memory_order_acquire)) return;
	AcquireSRWLockExclusive(&g_dumpLock);
	if (!g_dumpRequested.exchange(false, std::memory_order_acq_rel)) {
		ReleaseSRWLockExclusive(&g_dumpLock);
		return;
	}
	g_reportTail.recording = g_reportDumpTicket != 0;
	if (!g_reportTail.recording) {
		char dir[MAX_PATH]{};
		const DWORD length = GetTempPathA(MAX_PATH, dir);
		if (length && length < MAX_PATH && GetTempFileNameA(dir, "mcd", 0, g_dumpPath)) {
			if (fopen_s(&g_dumpFile, g_dumpPath, "wb") != 0) {
				DeleteFileA(g_dumpPath);
				g_dumpPath[0] = 0;
			}
		}
	}
	const bool opened = g_reportTail.recording || g_dumpFile != nullptr;
	ReleaseSRWLockExclusive(&g_dumpLock);
	if (!opened) {
		LogWarn("DebugDump: failed to create temporary capture");
		return;
	}

	g_dumpSimFrameId.store(frameId, std::memory_order_release);
	g_dumpTargetSeq.store(cmdSeq, std::memory_order_release);
	g_simDumpActive.store(true, std::memory_order_release);

	TelemetrySnapshot ts{};
	TelemetryRead(ts);
	char summary[512]{};
	DebugDumpFormatSummary(summary, sizeof(summary));

	DebugDumpLine("========================================================================");
	DebugDumpLine("ModernCore by Softik Inquisitor | tg: @softik_inquisitor — Frame Dump (SimFrame=%llu CmdSeq=%u)",
	              static_cast<unsigned long long>(frameId), cmdSeq);
	DebugDumpLine("Config: L=L%u Tear=%d Async=%d Bdl=%d Font=%d D3dxCopy=%d Ret=%d/%d/%d HiZ=%d Decoupled=%d Raw1000=%d WT=%d SimHz=%u Cap=%u",
	              static_cast<unsigned>(SentinelLevel()),
	              g_cfg.allowTearing ? 1 : 0, g_cfg.asyncPresent ? 1 : 0, g_cfg.borderless ? 1 : 0,
	              g_cfg.fontAtlas ? 1 : 0, g_cfg.d3dxGpuCopy ? 1 : 0,
	              g_cfg.retainedStatic ? 1 : 0, g_cfg.retainedDynamic ? 1 : 0, g_cfg.retainedIm3D ? 1 : 0,
	              g_cfg.hiZCulling ? 1 : 0, g_cfg.decoupledTick ? 1 : 0, g_cfg.rawInput1000Hz ? 1 : 0,
	              g_cfg.worldTextGpu ? 1 : 0, g_cfg.simHz, GetMaxFps());
	DebugDumpLine("State: RT=%ux%u MenuActive=%d Focused=%d D3DCursor=%d FreeVA=%uMB RenderFPS=%.1f(1%%=%.1f) SimHz=%.1f(%.2fms) GpuMs=%.2f",
	              rtW, rtH, menuActive ? 1 : 0, focused ? 1 : 0, d3dCursor ? 1 : 0,
	              ts.freeVaMB, ts.renderFps, ts.fps1PctLow, ts.simHz, ts.simMs, ts.gpuMs);
	DebugDumpLine("Counters: %s", summary);
	DebugDumpLine("--- [SIM THREAD EVENTS: ProxyID3DXFont / Clears / Readbacks / Draws] ---");
}

void DebugDumpOnSimFrameEnd(uint64_t frameId)
{
	if (!g_simDumpActive.load(std::memory_order_relaxed))
		return;
	if (g_dumpSimFrameId.load(std::memory_order_acquire) != frameId)
		return;
	g_simDumpActive.store(false, std::memory_order_release);
	DebugDumpLine("--- [END SIM THREAD CAPTURE -> waiting RenderThread CmdSeq=%u] ---",
	              g_dumpTargetSeq.load(std::memory_order_acquire));
}

bool DebugDumpBeginRenderExec(uint32_t cmdSeq, bool isReplay)
{
	const uint32_t target = g_dumpTargetSeq.load(std::memory_order_acquire);
	if (target == 0u || cmdSeq != target || isReplay)
		return false;
	AcquireSRWLockExclusive(&g_dumpLock);
	if (g_reportTail.recording)
		g_reportTail.BeginRender();
	ReleaseSRWLockExclusive(&g_dumpLock);
	g_renderDumpActive.store(true, std::memory_order_release);
	DebugDumpLine("--- [RENDER THREAD EXECUTE: CmdSeq=%u isReplay=%d] ---", cmdSeq, isReplay ? 1 : 0);
	return true;
}

void DebugDumpEndRenderExec()
{
	if (!g_renderDumpActive.exchange(false, std::memory_order_acq_rel))
		return;
	char completed[MAX_PATH]{};
	AcquireSRWLockExclusive(&g_dumpLock);
	static constexpr char kEnd[] = "========================================================================\n";
	if (g_reportTail.recording) {
		g_reportTail.Append(kEnd, sizeof(kEnd) - 1u);
		g_reportTail.inRender = false;
		g_reportTail.recording = false;
	} else if (g_dumpFile) {
		fputs(kEnd, g_dumpFile);
		fclose(g_dumpFile);
		g_dumpFile = nullptr;
		strcpy_s(completed, g_dumpPath);
	}
	g_dumpTargetSeq.store(0u, std::memory_order_release);
	HANDLE doneEv = g_dumpDoneEv;
	ReleaseSRWLockExclusive(&g_dumpLock);
	if (doneEv) SetEvent(doneEv);
	if (completed[0]) LogInfo("DebugDump: finished writing %s", completed);
}

void DebugDumpWaitComplete(uint32_t timeoutMs)
{
	AcquireSRWLockShared(&g_dumpLock);
	HANDLE doneEv = g_dumpDoneEv;
	const bool busy = g_dumpRequested.load(std::memory_order_acquire) ||
	                  g_simDumpActive.load(std::memory_order_acquire) ||
	                  g_renderDumpActive.load(std::memory_order_acquire) ||
	                  g_dumpFile != nullptr || g_reportTail.recording;
	ReleaseSRWLockShared(&g_dumpLock);
	if (busy && doneEv)
		WaitForSingleObject(doneEv, timeoutMs);
}

void DebugDumpLine(const char *fmt, ...)
{
	if (!fmt) return;
	if (!g_simDumpActive.load(std::memory_order_relaxed) &&
	    !g_renderDumpActive.load(std::memory_order_relaxed)) {
		return;
	}
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	_vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
	va_end(ap);
	WriteDumpRaw(buf);
}

void DebugDumpFormatSummary(char *outBuf, size_t outCap)
{
	if (!outBuf || outCap == 0) return;
	const auto &d = g_diag;
	_snprintf_s(outBuf, outCap, _TRUNCATE,
	            "Err(IL=%u Shd=%u Tex=%u Haz=%u RB=%u OOM=%u DXGI=%u) "
	            "Font(fast=%u real=%u gdiErr=%u) "
	            "Cam(app=%u snap=%u mis=%u) "
	            "Buf(full=%u noow=%u fan=%u clr=%u str=%u peak=%uKB)",
	            d.ilFail.load(std::memory_order_relaxed),
	            d.shaderFail.load(std::memory_order_relaxed),
	            d.texCreateFail.load(std::memory_order_relaxed),
	            d.rtvSrvHazard.load(std::memory_order_relaxed),
	            d.readbackCnt.load(std::memory_order_relaxed),
	            d.arenaFail.load(std::memory_order_relaxed),
	            d.dxgiErr.load(std::memory_order_relaxed),
	            d.fontFast.load(std::memory_order_relaxed),
	            d.fontReal.load(std::memory_order_relaxed),
	            d.fontGdiErr.load(std::memory_order_relaxed),
	            d.camApplied.load(std::memory_order_relaxed),
	            d.camSnaps.load(std::memory_order_relaxed),
	            d.camMismatch.load(std::memory_order_relaxed),
	            d.dynFullUploads.load(std::memory_order_relaxed),
	            d.dynNoOverwrite.load(std::memory_order_relaxed),
	            d.fanExpand.load(std::memory_order_relaxed),
	            d.clippedClear.load(std::memory_order_relaxed),
	            d.scaledStretch.load(std::memory_order_relaxed),
	            d.arenaPeakKB.load(std::memory_order_relaxed));
}

bool ShouldLogAnomaly(std::atomic<uint32_t> &counter, uint32_t maxLogs)
{
	const uint32_t prev = counter.fetch_add(1u, std::memory_order_relaxed);
	return prev < maxLogs;
}

} // namespace mc
