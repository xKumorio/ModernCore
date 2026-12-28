// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#include "core/config.cpp"
#include "core/debug_session.cpp"
#include <fstream>
#include <iterator>

namespace {
HANDLE finished;
std::string attached;
int failures;

void Check(bool ok, const char *what)
{
	if (!ok) { ++failures; printf("FAIL %s\n", what); }
}

bool EndSession()
{
	mc::DebugSessionStopNow();
	if (WaitForSingleObject(finished, 5000) != WAIT_OBJECT_0) return false;
	const ULONGLONG start = GetTickCount64();
	while (mc::g_finalizing.load(std::memory_order_acquire)) {
		if (GetTickCount64() - start > 5000) return false;
		Sleep(1);
	}
	return ResetEvent(finished) != 0;
}

void Capture(uint32_t seq, const char *text)
{
	mc::DebugDumpOnSimFrameStart(seq, seq, false, true, false, 640, 480);
	mc::DebugDumpLine("%s", text);
	mc::DebugDumpOnSimFrameEnd(seq);
	Check(mc::DebugDumpBeginRenderExec(seq, false), "owner frame record missing");
	mc::DebugDumpEndRenderExec();
}
}

namespace mc {

void IssueReportRecordGpuInfo(const char *, uint32_t, uint32_t, uint32_t) {}
void IssueReportRecordFrameTiming(const HitchFrameSample &, bool) {}
void IssueReportNotifyDeviceReset() {}
void IssueReportPollChatStatus() {}
void IssueReportNotifyCrashImmediate(const char *) {}
void IssueReportUploadPendingCrashAsync() {}
void IssueReportNotifyBootOrDegradeAsync(const char *, const char *) {}
void IssueReportSubmitWithDumpAsync(const char *, const char *path, bool silent)
{
	attached.clear();
	if (path) {
		std::ifstream file(path, std::ios::binary);
		attached.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		file.close();
		if (silent) DeleteFileA(path);
	}
	SetEvent(finished);
}
}

void RecordIntervals()
{
	using namespace mc;
	g_sess.lastSecMs = GetTickCount64() - 1001;
	DebugSessionPollTick();
	static uint32_t previous = 0;
	const uint32_t id = g_debugCaptureId.load();
	const double costs[5] = {0.2, 0.3, 2.7, 0.05, 0.0};
	DebugSessionRecordGpu(previous, 9, costs, false);
	DebugSessionRecordGpu(id, 801, costs, false);
	DebugSessionRecordGpu(id, 802, costs, true);
	DebugSessionRecordGpu(id, 803, nullptr, false);
	previous = id;
	DebugSessionRecordRenderFrame(false, 900, 1, 2, 3, false, 0, {3, 100, false});
	for (uint32_t i = 0; i < 1000; ++i) {
		const float dt = i == 99 ? 8.0f : i < 991 ? 4.0f : i < 999 ? 20.0f : 100.0f;
		DebugSessionRecordRenderFrame(i % 2 != 0, dt, 1, 2, 3, false, 0, {i, i == 99 ? 2.25f : 0.0f, true});
		DebugSessionRecordSimTick(i == 403 ? 13.f : 10.f, 0, 0, 1, 0, 0, 0, 100, 2);
	}
	DebugSessionRecordRenderFrame(true, 401, 0, 0, 0, true, 0);
}

void CheckIntervals(bool silent)
{
	Check(attached.find("[MC_MEMORY n=1 ") != attached.npos, "Missing process memory trend");
	Check(attached.find("[MC_GPU samples=1 invalid=1 saturated=1") != attached.npos, "Invalid or foreign GPU timings");
	Check(attached.find("pass=custom meanMs=2.7000 peakMs=2.7000 peakSeq=801") != attached.npos, "Query origin lost");
	Check(attached.find("peakGpuPaceMs=2.250 peakFrame=99") != attached.npos, "Unfocused wait included");
	Check(attached.find("[MC_LATENCY stream=render n=1000") != attached.npos, "Missing accepted frame distribution");
	Check(attached.find("p99Us=4000 p999Us=20000") != attached.npos, "Bad percentile rank or WSD counted");
	Check(attached.find("low1=250.00 low01=50.00") != attached.npos, "Missing session lows");
	Check(attached.find("[MC_LATENCY stream=sim n=1000") != attached.npos, "Missing SIM distribution");
	Check(attached.find("[MC_JITTER stream=render frame=99 dtUs=8000 baseUs=4000 prevUs=4000 nextUs=4000") != attached.npos,
	      "Sub-12ms render stutter is absent from the report");
	Check(attached.find("[MC_JITTER stream=sim frame=0 dtUs=13000 baseUs=10000 prevUs=10000 nextUs=10000") != attached.npos,
	      "Sub-15ms simulation stutter is absent from the report");
	Check((attached.find("[MC_ACTIVITY_V1") == attached.npos) == silent, "Wrong attachment mode");
	Check(attached.find(silent ? "mode=auto" : "mode=manual") != attached.npos, "Missing session mode");
}

int main()
{
	using namespace mc;
	char tmp[MAX_PATH]{}, dir[MAX_PATH]{};
	if (!GetTempPathA(MAX_PATH, tmp) || !GetTempFileNameA(tmp, "mcd", 0, dir) ||
	    !DeleteFileA(dir) || !CreateDirectoryA(dir, nullptr) || !SetEnvironmentVariableA("TMP", dir)) return 2;
	const std::string base = std::string(dir) + "\\";
	const std::string stale = base + "ModernCore_dump.tmp";
	std::ofstream(stale) << "STALE_CAPTURE_FROM_ANOTHER_PROCESS";
	strcpy_s(g_logPath, (base + "ModernCore.log").c_str());
	finished = CreateEventA(nullptr, TRUE, FALSE, nullptr);
	if (!finished) return 2;

	DebugSessionStart(3, "auto", true);
	RecordIntervals();
	if (!EndSession()) return 3;
	CheckIntervals(true);
	Check(attached.find("STALE_CAPTURE_FROM_ANOTHER_PROCESS") == std::string::npos, "silent session attached stale capture");
	Check(GetFileAttributesA(stale.c_str()) != INVALID_FILE_ATTRIBUTES, "silent session deleted foreign capture");
	DebugSessionStart(3, "auto-interrupted", true);
	DebugSessionStart(3, "manual", false);
	RecordIntervals();
	Capture(9, "OWNED_CAPTURE");
	WIN32_FIND_DATAA found{};
	const HANDLE dump = FindFirstFileA((base + "mcd*.tmp").c_str(), &found);
	Check(dump == INVALID_HANDLE_VALUE, "manual debug wrote a frame file on the game/render thread");
	if (dump != INVALID_HANDLE_VALUE) FindClose(dump);
	RequestFrameDump();
	DebugDumpOnSimFrameStart(10, 10, false, true, false, 640, 480);
	DebugDumpLine("UNRELATED_CAPTURE");
	DebugDumpOnSimFrameEnd(10);
	if (DebugDumpBeginRenderExec(10, false)) DebugDumpEndRenderExec();
	if (!EndSession()) return 3;
	CheckIntervals(false);
	Check(attached.find("OWNED_CAPTURE") != std::string::npos, "manual session lost its capture");
	Check(attached.find("UNRELATED_CAPTURE") == std::string::npos, "manual session uploaded another capture");
	Check(attached.find("MC_RAGE") == attached.npos, "ordinary capture included raw events");
	DeleteFileA(g_logPath);
	DebugSessionCommand("  RaGe\t3  market");
	Check(g_sess.targetSec == 3 && !strcmp(g_sess.noteAnsi, "market"), "rage token or seconds became the note");
	RecordIntervals();
	DebugExecSnapshot snap{};
	snap.frameSeq = 741;
	snap.rtW = 1920;
	snap.rtH = 1080;
	DebugSessionRecordExecInfo(snap);
	const auto rageId = g_rageReadbackCaptureId.load();
	const ReadbackPhaseTicks phases{{2, 20, 3, 10, 4, 5, 6, 8}, true};
	DebugSessionRecordReadbackPhases(rageId, 99, 123, 512, 512, true, phases);
	DebugSessionRecordReadbackPhases(rageId + 1u, 99, 124, 512, 512, true, phases);
	if (!EndSession()) return 3;
	Check(attached.find("[MC_RAGE_V1 ") != attached.npos, "rage mode did not preserve ordinary frames");
	Check(attached.find("mode=rage") != attached.npos, "missing raw event mode");
	Check(attached.find("[MC_RAGE_INDEX total=2003 kept=2003 omitted=0]") != attached.npos,
	      "WSD or missing event in timeline");
	Check(attached.find(",99,123,512,512,1,") != attached.npos, "rage capture lost the timed readback");
	Check(attached.find(",99,8000,1000,2000,2250,3000,0,1,1\n") != attached.npos, "wrong replay microstutter context");
	Check(attached.find(",741,0,1920,1080,") < attached.find("[/MC_RAGE_V1]") &&
	      attached.find("[/MC_RAGE_V1]") < attached.find("[MC_BUILD "), "tail upload would lose capture metadata");
	DeleteFileA(g_logPath);
	DebugSessionCommand("rage NoStack 3 test");
	Check(g_sess.targetSec == 3 && !strcmp(g_sess.noteAnsi, "test"), "nostack was parsed as a note");
	RecordIntervals();
	DebugSimCpuSample slow{};
	slow.frameId = 15329;
	slow.frameSeq = 15332;
	slow.workMs = 346.72f;
	slow.activity.calls[TickActivity::GameEvent] = 1;
	slow.activity.us[TickActivity::GameEvent] = 337680;
	slow.readbacks.submitTimed = 15;
	slow.readbacks.submitUs = {450, 18000, 5400, 22000, 3500, 650, 9100, 500};
	DebugSessionRecordSimCpu(slow);
	if (!EndSession()) return 3;
	Check(attached.find("[MC_CPU sampler=off ") != attached.npos, "nostack still sampling");
	Check(attached.find("[MC_RAGE_V1 ") != attached.npos && attached.find("[MC_INCIDENT frame=15329 ") != attached.npos,
	      "nostack lost manual details");
	Check(attached.find("[MC_GAME_EVENT frame=15329 seq=15332 entries=1 ") != attached.npos,
	      "manual report cannot separate client time from wrapper time");
	Check(attached.find("[MC_READBACK_PHASES frame=15329 seq=15332 calls=15 enqueueUs=450 queueUs=18000 "
	                    "preExecUs=5400 execUs=22000 prepareUs=3500 copyUs=650 mapUs=9100 finishUs=500]")
	      != attached.npos, "report tail lost the readback phase totals");
	DeleteFileA(g_logPath);
	DebugSessionCommand("rage");
	Check(g_sess.targetSec == 20 && g_sess.rage.Enabled(), "default rage duration");
	for (unsigned i = 0; i < DebugRage::kCapacity + 2; ++i)
		DebugSessionRecordRenderFrame(true, 1.7f, 0.8f, 0.5f, 1.3f, false, 16000, {i, 0.1f, true});
	if (!EndSession()) return 3;
	Check(attached.find("[MC_RAGE_INDEX total=65538 kept=65536 omitted=2]") != attached.npos &&
	      attached.find("\nP,3,") < attached.find("\nP,65538,") && attached.find("\nP,1,") == attached.npos,
	      "raw wrap accounting or order incorrect");
	Check(attached.size() > 2u * 1024u * 1024u &&
	      attached.find("[MC_BUILD ") >= attached.size() - 2u * 1024u * 1024u, "large capture lost standard report");
	DeleteFileA(g_logPath);
	DebugSessionCommand("rager");
	Check(g_sess.targetSec == 15 && !g_sess.rage.Enabled() && !strcmp(g_sess.noteAnsi, "rager"), "note hijacked");
	if (!EndSession()) return 3;
	Check(attached.find("MC_RAGE") == attached.npos, "raw records leaked into next session");

	DeleteFileA(g_logPath);
	DebugSessionStart(3, "stop-before-frame", false);
	if (!EndSession()) return 3;
	DebugSessionStart(3, "after-stop", false);
	Capture(11, "NEXT_SESSION_CAPTURE");
	if (!EndSession()) return 3;
	Check(attached.find("NEXT_SESSION_CAPTURE") != std::string::npos, "abandoned ticket blocked the next session");

	DeleteFileA(g_logPath);
	DebugSessionStart(3, "wrap", false);
	DebugDumpOnSimFrameStart(12, 12, false, true, false, 640, 480);
	DebugDumpLine("EVICT_OLD_BYTES");
	const std::string row(790, 's');
	std::string expected;
	for (unsigned i = 0; i < 193; ++i) {
		DebugDumpLine("%u%s", i, row.c_str());
		expected += std::to_string(i) + row + "\n";
	}
	DebugDumpOnSimFrameEnd(12);
	Check(DebugDumpBeginRenderExec(12, false), "render after wrap");
	DebugDumpLine("LAST_RENDER_BYTES");
	DebugDumpEndRenderExec();
	if (!EndSession()) return 3;
	const std::string header = "[8. EMBEDDED 1-FRAME DUMP]\n";
	const auto marker = attached.find(header);
	Check(marker != attached.npos && attached.find("EVICT_OLD_BYTES") == attached.npos, "capture tail must replace prefix");
	Check(attached.find(expected.substr(expected.size() - 64000)) != attached.npos &&
	      attached.find("LAST_RENDER_BYTES") != attached.npos, "wrapped frame lost or reordered bytes");
	if (marker != attached.npos) {
		const auto tail = attached.substr(marker + header.size());
		Check(tail.size() >= 65536 && tail.substr(65536 - 73, 73) == std::string(72, '=') + "\n", "exact 64 KiB tail");
	}

	// Render-phase HEAD+TAIL preservation: medium render (64..96 KiB) must lose zero bytes,
	// large render (>96 KiB) must keep early sky/Clear draws + omission marker + 64 KiB tail.
	DeleteFileA(g_logPath);
	DebugSessionStart(3, "render-seamless", false);
	DebugDumpOnSimFrameStart(13, 13, false, true, false, 640, 480);
	DebugDumpLine("SIM_NOISE_BEFORE_RENDER");
	DebugDumpOnSimFrameEnd(13);
	Check(DebugDumpBeginRenderExec(13, false), "render-seamless begin");
	DebugDumpLine("RENDER_EARLY_SKY_DRAW");
	const std::string rrow(790, 'r');
	std::string expectedMid;
	for (unsigned i = 0; i < 100; ++i) {
		DebugDumpLine("R%03u%s", i, rrow.c_str());
		char pfx[16];
		_snprintf_s(pfx, sizeof(pfx), _TRUNCATE, "R%03u", i);
		expectedMid += std::string(pfx) + rrow + "\n";
	}
	DebugDumpLine("RENDER_LATE_HUD_DRAW");
	DebugDumpEndRenderExec();
	if (!EndSession()) return 3;
	Check(attached.find("RENDER_EARLY_SKY_DRAW") != attached.npos &&
	      attached.find("RENDER_LATE_HUD_DRAW") != attached.npos &&
	      attached.find("RENDER DUMP MIDDLE OMITTED") == attached.npos &&
	      attached.find(expectedMid) != attached.npos,
	      "64..96 KiB render dump must keep every render byte without duplication or omission");

	DeleteFileA(g_logPath);
	DebugSessionStart(3, "render-head-tail", false);
	DebugDumpOnSimFrameStart(14, 14, false, true, false, 640, 480);
	for (unsigned i = 0; i < 100; ++i) DebugDumpLine("SIM_SPAM_%03u_%s", i, row.c_str());
	DebugDumpOnSimFrameEnd(14);
	Check(DebugDumpBeginRenderExec(14, false), "render-head-tail begin");
	DebugDumpLine("RENDER_FIRST_CLEAR_AND_SKY");
	for (unsigned i = 0; i < 180; ++i) DebugDumpLine("M%03u%s", i, rrow.c_str());
	DebugDumpLine("RENDER_FINAL_POSTFX_HUD");
	DebugDumpEndRenderExec();
	if (!EndSession()) return 3;
	Check(attached.find("SIM_SPAM_000_") == attached.npos, "large render must not waste budget on sim spam");
	const auto headPos = attached.find("RENDER_FIRST_CLEAR_AND_SKY");
	const auto omitPos = attached.find("--- [RENDER DUMP MIDDLE OMITTED:");
	const auto tailPos = attached.find("RENDER_FINAL_POSTFX_HUD");
	Check(headPos != attached.npos && omitPos != attached.npos && tailPos != attached.npos &&
	      headPos < omitPos && omitPos < tailPos,
	      "large render dump must preserve render head, omission marker, and render tail in order");

	// Arizona #181851 switches rates while recording. A complete 20 Hz tick normally takes 50 ms.
	DebugSessionStart(3, "mixed rates", false);
	auto tick = [](float dt, uint32_t hz) { DebugSessionRecordSimTick(dt, 0, 0, 0, 0, 0, 0, hz, 0); };
	tick(50, 20);
	tick(51, 20);
	tick(10, 100);
	tick(65.836f, 20);
	tick(50, 100);
	tick(50, 0);
	if (!EndSession()) return 3;
	Check(attached.find("stalls50=3 stallUs=165836") != attached.npos, "Expected 20 Hz intervals reported as stalls");
	Check(attached.find("[MC_SIM_RATE hz=20 n=3 maxUs=65836 maxExtraUs=15836 intervals50=3 stalls50=1]") != attached.npos,
	      "20 Hz timing or overrun lost");
	Check(attached.find("[MC_SIM_RATE hz=100 n=2 maxUs=50000 maxExtraUs=40000 intervals50=1 stalls50=1]") != attached.npos,
	      "100 Hz timing lost during rate switch");
	Check(attached.find("[MC_SIM_RATE hz=0 n=1 maxUs=50000 maxExtraUs=0 intervals50=1 stalls50=1]") != attached.npos,
	      "Uncapped spike hidden");

	CloseHandle(finished);
	DeleteFileA(stale.c_str());
	DeleteFileA(g_logPath);
	RemoveDirectoryA(dir);
	printf("frame_dump_owner failures=%d\n", failures);
	return failures != 0;
}
