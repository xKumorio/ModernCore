// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "tex_create_burst.h"

#include <atomic>
#include <stdint.h>

namespace mc {

enum class MapReserveResult : uint8_t { Ready, Unavailable, Unsupported, Contended, NoSlot, Budget, Empty, Count };

struct TextureCreationPeak {
	uint64_t qpc = 0;
	uint32_t width = 0, height = 0, format = 0, mips = 0;
};

// Lock-free zero-overhead diagnostic counters across SimThread and RenderThread.
struct DiagCounters {
	std::atomic<uint32_t> ilFail{ 0 };
	std::atomic<uint32_t> shaderFail{ 0 };
	std::atomic<uint32_t> texCreateFail{ 0 };
	std::atomic<uint32_t> rtvSrvHazard{ 0 };
	std::atomic<uint32_t> readbackCnt{ 0 };
	std::atomic<uint32_t> arenaFail{ 0 };
	std::atomic<uint32_t> dxgiErr{ 0 };
	std::atomic<uint32_t> fontFast{ 0 };
	std::atomic<uint32_t> fontReal{ 0 };
	std::atomic<uint32_t> fontGdiErr{ 0 };
	std::atomic<uint32_t> fanExpand{ 0 };
	std::atomic<uint32_t> clippedClear{ 0 };
	std::atomic<uint32_t> scaledStretch{ 0 };
	std::atomic<uint32_t> camApplied{ 0 };
	std::atomic<uint32_t> camSnaps{ 0 };
	std::atomic<uint32_t> camMismatch{ 0 };
	std::atomic<uint32_t> dynFullUploads{ 0 };
	std::atomic<uint32_t> dynNoOverwrite{ 0 };
	std::atomic<uint32_t> arenaPeakKB{ 0 };
	std::atomic<uint32_t> retainedDraws{ 0 };
	// Per-SimTick QPC accumulators (written/reset strictly on SimThread for SIM_SPIKE breakdown).
	uint64_t              simTexCrQpc = 0;
	uint64_t              simTexUpQpc = 0;
	uint64_t              simPresQpc  = 0;
	uint32_t              simTexCrCnt = 0;
	TextureCreationPeak   simPeakCreation{};
	TexCreateBurst        simBurst{};

	void RecordTextureCreation(uint64_t qpc, uint32_t w, uint32_t h, uint32_t fmt, uint32_t mips)
	{
		simTexCrQpc += qpc;
		++simTexCrCnt;
		if (qpc > simPeakCreation.qpc)
			simPeakCreation = {qpc, w, h, fmt, mips};
		simBurst.Add(w, h, fmt, mips);
	}
};

DiagCounters &Diag();

// On-demand 1-frame full trace dumper (/mc dump) -> ModernCore.log.
// Zero cost when idle (single relaxed atomic check).
void RequestFrameDump();
uint32_t RequestReportFrameDump(uint32_t replaceTicket = 0);
inline constexpr size_t kReportRenderHeadBytes = 32u * 1024u;
inline constexpr size_t kReportTailBytes       = 64u * 1024u;
inline constexpr size_t kReportDumpBytes       = kReportRenderHeadBytes + 128u + kReportTailBytes;
size_t TakeReportFrameDump(uint32_t ticket, char *tail, size_t capacity);
bool IsSimDumpActive();
bool IsRenderDumpActive();
void DebugDumpWaitComplete(uint32_t timeoutMs);

// Called at start/end of Sim frame (PresentInternal) and RenderThread execution (Execute).
void DebugDumpOnSimFrameStart(uint64_t frameId, uint32_t cmdSeq, bool menuActive, bool focused,
                              bool d3dCursor, uint32_t rtW, uint32_t rtH);
void DebugDumpOnSimFrameEnd(uint64_t frameId);
bool DebugDumpBeginRenderExec(uint32_t cmdSeq, bool isReplay);
void DebugDumpEndRenderExec();

void DebugDumpLine(const char *fmt, ...);
void DebugDumpFormatSummary(char *outBuf, size_t outCap);

// Rate-limited anomaly logger (logs first N occurrences to ModernCore.log so logs never flood).
bool ShouldLogAnomaly(std::atomic<uint32_t> &counter, uint32_t maxLogs = 8u);

} // namespace mc
