// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/debug_activity.h"
#include "core/background_ticks.h"
#include "core/config.h"
#include "core/cef_host_cap.h"
#include "core/config_log.h"
#include "core/build_identity.h"
#include "core/frame_spikes.h"
#include "core/full_log.h"
#include "core/debug_diag.h"
#include "core/sim_phase_average.h"
#include "core/sim_tick_diagnostics.h"
#include "core/stall_progress.h"
#include "core/debug_session.h"
#include "core/gta_addrs.h"
#include "core/issue_reporter.h"
#include "core/job_system.h"
#include "core/log.h"
#include "core/patch.h"
#include "core/recent_load.h"
#include "core/samp_detect.h"
#include "core/sentinel.h"
#include "core/stat_format.h"
#include "core/telemetry.h"
#include "gfx/d3d11_device9.h"
#include "gfx/d3d9_bridge.h"
#include "gfx/font_atlas.h"
#include "input/camera_1000hz.h"
#include "input/raw_input_thread.h"
#include "retained/im3d_shadow_motion.h"
#include "retained/leaf_capture.h"
#include "retained/local_live_pose.h"
#include "retained/motion_tracker.h"
#include "retained/ped_attach_lock.h"
#include "retained/ped_skin_batch.h"
#include "retained/world2d_anchors.h"
#include "retained/world_text_bridge.h"
#include "sim/arizona_api_cache.h"
#include "sim/arizona_sjlj_fast.h"
#include "sim/cpu_opt_gta.h"
#include "sim/decoupled_loop.h"
#include "sim/glass_pane_timing.h"
#include "sim/math_sse2.h"
#include "sim/ref_pool_fix.h"
#include "sim/renderer_opt.h"
#include "sim/rw_math_opt.h"
#include "sim/fx_parent_lifetime.h"
#include "sim/sign_text_order.h"
#include "sim/subtick_engine.h"
#include "sim/world_priority_budget.h"
#include "ui/overlay_controller.h"
#include "ui/overlay_renderer.h"

#include <limits.h>
#include <stdio.h>
#include <windows.h>


extern "C" __declspec(thread) int _Init_thread_epoch;

namespace {

// MSVC /Zc:threadSafeInit initializes _Init_thread_epoch in .tls to INT_MIN (0x80000000).
// Under Windows XP/98 compatibility shims (AcLayers.DLL / AcGenral.DLL) or custom DLL loaders,
// the main thread's dynamic TLS block can arrive zero-filled (_Init_thread_epoch == 0), causing
// every function-local static guard check (0 > 0) to skip initialization and stay all-zeros (#510924).
bool RepairTlsStaticInitEpoch() noexcept
{
	__try {
		if (_Init_thread_epoch >= 0) {
			_Init_thread_epoch = INT_MIN;
			return true;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	return false;
}

HANDLE                      g_instMutex          = nullptr;
bool                        g_inactive           = false;
mc::gfx::ProxyD3D11Device9 *g_activeDev  = nullptr;
DWORD                       g_lastStatMs = 0;
DWORD                       g_lastTelMs  = 0;
mc::SimTickWindow           g_simWindow{}; // [SimThread]
mc::BackgroundTicks         g_background{}; // [SimThread]
mc::SimPhaseAverage         g_simPhases{}; // [SimThread]

bool ProvideLiveView1000Hz(D3DMATRIX &outView, float &outSubTickAlpha, float &outProjScale, float &outRadarDYaw, int64_t nowQpc, uint64_t frameId)
{
	return mc::input::Camera1000Hz::Instance().BuildLiveView(outView, outSubTickAlpha, outProjScale, outRadarDYaw, nowQpc, frameId);
}

bool IsMenuActiveBridge()
{
	uint8_t m = 0;
	mc::FastReadGtaBytes(reinterpret_cast<const void *>(mc::gta::kFrontEndMenuActive), &m, 1);
	// Only suppress decoupled Replay in GTA's real 2D ESC pause menu; chat/dialogs/TAB/CEF/mimgui keep
	// full RenderFPS while Camera1000Hz freezes mouse-look and World2D skips UI anchors.
	return m != 0;
}

void PublishSimViewToCamera(const D3DMATRIX &simView, const D3DMATRIX &simProj, uint64_t frameId, bool has3DView, int64_t presentStartQpc)
{
	auto &loop = mc::sim::DecoupledLoop::Instance();
	auto &cam  = mc::input::Camera1000Hz::Instance();
	if (has3DView) {
		const auto &motion = mc::retained::MotionTracker::Instance();
		cam.SetFrameHasMovingEntities(motion.HasMovingEntities());
		const int64_t tickQpc = loop.IsActive() && !mc::sim::IsSubtickEngineActive() ? loop.LastSimTickQpc() : 0;
		cam.PublishSimView(simView, simProj, frameId, loop.SimPeriodQpc(), motion.SnappedLocalVehicle(frameId), tickQpc);
		if (g_activeDev) {
			const int64_t simPubQpc = cam.LastSimPublishQpc();
			const int64_t subPerQpc = cam.LastSubPeriodQpc();
			if (mc::sim::ConsumeSubtickExit()) {
				// Atomic Subtick -> origIdle exit handoff (e.g. opening SA-MP chat or exiting PedTick at 250 km/h):
				// seed MotionTracker AND local ped skinned bones with the exact displayed 100+Hz pose BEFORE
				// PatchHandoffUPrev & SubmitSlot, and defer live-pose deactivation until CurrentFrameSeq()!
				mc::retained::LiveRigidDelta exitPedDeltas[mc::retained::kMaxLocalLiveBones]{};
				uint32_t exitPedBoneCnt = 0u;
				const bool hasExitPed = mc::retained::EvalLocalPedExitBoneDeltas(
					simPubQpc, exitPedDeltas, mc::retained::kMaxLocalLiveBones, exitPedBoneCnt);
				mc::retained::HandoffLocalLivePoseOnExit(simPubQpc, g_activeDev->CurrentFrameSeq());
				mc::retained::HandoffWorldTextExitCarry(g_activeDev, simPubQpc);
				mc::retained::PedSkinBatcher::Instance().HandoffLocalPedExitCarry(
					g_activeDev, hasExitPed ? exitPedDeltas : nullptr, exitPedBoneCnt);
				mc::sim::FinishSubtickExit();
			} else {
				mc::retained::SyncLocalLivePoseFrameSeq(g_activeDev->CurrentFrameSeq(), simPubQpc, subPerQpc, cam.LastSimSnapped());
			}
			const float uPrev = cam.LastWorldHandoff().u;
			mc::retained::MotionTracker::Instance().PatchHandoffUPrev(g_activeDev, uPrev);
			mc::retained::PedSkinBatcher::Instance().PatchHandoffUPrev(g_activeDev, uPrev);
			mc::retained::PedAttachLock::Instance().PatchHandoffUPrev(uPrev);
			mc::retained::PatchWorldTextHandoffUPrev(g_activeDev, uPrev);
			if (mc::IsSubTickInterpActive() && !mc::SampIsUiActive() &&
			    !mc::input::RawInputThread::Instance().IsAnyCursorVisible()) {
				mc::retained::World2DAnchorCollector::Instance().FinalizeAndSubmit(
					g_activeDev, simView, simProj,
					g_activeDev->BackBufferWidth(), g_activeDev->BackBufferHeight(), uPrev, cam.LastSimSnapped());
			} else {
				mc::retained::World2DAnchorCollector::Instance().ResetFrame();
			}
		}
	} else {
		mc::retained::World2DAnchorCollector::Instance().ResetFrame();
	}
	loop.InstallSampFpsLimitHook();
	if (!mc::sim::IsSubtickEngineInstalled() && mc::sim::ShouldInstallSubtickEngine())
		mc::sim::InstallSubtickEngine();
	if (g_activeDev) mc::retained::TryActivateWorldTextL5(g_activeDev);
	mc::sim::TickArizonaSjljFast();
	if ((frameId & 0x3Fu) == 1u) {
		mc::SyncFullLog();
		mc::sim::InstallDsoundAplCache();
		mc::sim::InstallVirtualProtectRwxCache();
	}
	mc::SampTickServerFps(g_activeDev ? g_activeDev->MeasuredRenderFps() : 0.0f);
	mc::ui::TickOverlayController();

	static LARGE_INTEGER s_qpcFreq{};
	static double s_qpcToMs = 0.0;
	static double s_qpcToUs = 0.0;
	static float s_maxSimGapMs = 0.0f;
	static DWORD s_lastSimSpikeLogMs = 0;
	if (s_qpcFreq.QuadPart == 0) {
		QueryPerformanceFrequency(&s_qpcFreq);
		if (s_qpcFreq.QuadPart > 0) {
			s_qpcToMs = 1000.0 / static_cast<double>(s_qpcFreq.QuadPart);
			s_qpcToUs = 1000000.0 / static_cast<double>(s_qpcFreq.QuadPart);
		}
	}
	const DWORD now = GetTickCount();
	const bool focused = g_activeDev && g_activeDev->LastFocused();
	const auto prevStartQpc = g_simWindow.lastQpc;
	const auto tick = g_simWindow.Advance(mc::Diag(), presentStartQpc, s_qpcFreq.QuadPart, focused);
	const uint32_t createUs = tick.texCrQpc ? static_cast<uint32_t>(static_cast<double>(tick.texCrQpc) * s_qpcToUs) : 0u;
	mc::g_recentLoad.Add(now, tick.texCrCnt, createUs, tick.readbacks, static_cast<uint32_t>(tick.gapMs));
	if (tick.longGap && (tick.wasFocused || focused)) {
		const auto progress = mc::g_stallProgress.Sample(now);
		mc::LogInfo("SIM_GAP: dt=%.1fms frame=%llu focus=%d->%d has3D=%d rtAgeMs=%d returnAgeMs=%d acceptedAgeMs=%d frameLo31=%u replay=%d",
		            tick.gapMs, static_cast<unsigned long long>(frameId), tick.wasFocused, focused, has3DView,
		            progress.renderAge, progress.attemptAge, progress.acceptedAge, progress.acceptedFrame, progress.replay);
	}
	const auto away = g_background.Advance(focused, tick.gapMs, loop.LastPaceMs());
	if (away.logGap && !away.returned)
		mc::LogInfo("BG_GAP: dt=%.1fms frame=%llu awayFor=%.1fs gaps=%u", tick.gapMs, static_cast<unsigned long long>(frameId),
		            away.awayMs / 1000.0, away.gaps);
	if (away.returned && (away.gaps > 0u || away.awayMs >= 5000.0))
		mc::LogInfo("BG_RETURN: away=%.1fs ticks=%u avg=%.1fHz worstGap=%.1fms gaps500=%u avgTick=%.2fms pace=%.2fms rest=%.2fms",
		            away.awayMs / 1000.0, away.ticks,
		            static_cast<double>(away.ticks) * 1000.0 / away.awayMs, away.worstGapMs, away.gaps,
		            static_cast<double>(away.avgPaceMs + away.avgRestMs), away.avgPaceMs, away.avgRestMs);
	const bool manual = mc::g_manualTrace.load(std::memory_order_relaxed);
	if (manual && (!tick.ShouldProfile(focused) || !g_activeDev)) mc::g_tickTimers = {};
	if (tick.ShouldProfile(focused) && g_activeDev) {
		const float simGapMs = tick.gapMs;
		if (tick.active && simGapMs > s_maxSimGapMs) s_maxSimGapMs = simGapMs;
		const double inv = 1000.0 / static_cast<double>(s_qpcFreq.QuadPart);
		const float simSpikeThresh = (mc::g_cfg.simHz > 0u)
			? ((1500.0f / static_cast<float>(mc::g_cfg.simHz)) > 18.0f ? (1500.0f / static_cast<float>(mc::g_cfg.simHz)) : 18.0f)
			: 18.0f;
		const bool recording = mc::IsDebugSessionActive();
		const bool logSpike = tick.active && mc::IsFrameSpike(simGapMs, simSpikeThresh, loop.FullTickTargetHz()) &&
		                      ((now - s_lastSimSpikeLogMs) >= 250u || simGapMs >= 100.0f);
		if (recording || logSpike || tick.longGap) {
			const float fCr = static_cast<float>(tick.texCrQpc * inv);
			const float fUp = static_cast<float>(tick.texUpQpc * inv);
			const float fPr = static_cast<float>(tick.presQpc * inv);
			const float paceMs = loop.LastPaceMs();
			int64_t qPrevEnd = 0, qBeg = 0, qEnd = 0; float wSlotMs = 0.0f;
			g_activeDev->GetDebugSimPhaseQpc(qPrevEnd, qBeg, qEnd, wSlotMs);
			mc::DebugSimCpuSample cs{};
			cs.frameId    = frameId;
			cs.longGap    = tick.longGap;
			cs.paceMs     = paceMs;
			cs.workMs     = (simGapMs > paceMs) ? (simGapMs - paceMs) : 0.0f;
			cs.waitSlotMs = wSlotMs;
			cs.presentMs  = (fPr > wSlotMs) ? (fPr - wSlotMs) : fPr;
			cs.texCrMs    = fCr;
			cs.texUpMs    = fUp;
			const bool validScene = qPrevEnd >= prevStartQpc && qPrevEnd <= qBeg && qBeg <= qEnd && qEnd <= presentStartQpc;
			if (validScene && qBeg > qPrevEnd) {
				const float rawPre = static_cast<float>(static_cast<double>(qBeg - qPrevEnd) * inv);
				cs.gameMs = (rawPre > paceMs) ? (rawPre - paceMs) : 0.0f;
			}
			if (validScene)
				cs.sceneMs = static_cast<float>(static_cast<double>(qEnd - qBeg) * inv);
			if (validScene)
				cs.endToPreMs = static_cast<float>(static_cast<double>(presentStartQpc - qEnd) * inv);
			const float hookMs = mc::ForeignPresentMs(g_activeDev->DebugPresentHookQpc(), presentStartQpc, inv);
			cs.readbacks = g_activeDev->DebugReadbacks(frameId, inv);
			if (recording) {
				if (tick.active)
					mc::DebugSessionRecordSimTick(simGapMs, fCr, fUp, fPr, tick.texCrCnt,
					                              tick.readbacks, tick.fonts, loop.FullTickTargetHz(), paceMs, frameId);
				const auto &motion = mc::retained::MotionTracker::Instance();
				if (manual) cs.activity = mc::g_tickTimers.Take(s_qpcFreq.QuadPart);
				cs.frameSeq = g_activeDev->CurrentFrameSeq();
				if (has3DView) {
					cs.cameraMode = cam.LastMode();
					cs.vehicleStepCm = motion.LocalVehicleStepCm(frameId);
					if (manual) cs.drive = motion.DriveSample(frameId);
					cs.vehicleCut = motion.SnappedLocalVehicle(frameId) != nullptr;
					cs.cameraCut = cam.LastSimSnapped();
				}
				if (manual) {
					cs.drive.progress = mc::g_stallProgress.Sample(now);
					cs.previousReplayBlock = g_activeDev->DebugReplayBlocks().Previous(frameId);
				}
				if (validScene && qBeg < qEnd) {
					cs.gameBeginQpc = qPrevEnd;
					cs.presentBeginQpc = presentStartQpc;
					cs.sceneBeginQpc = qBeg;
					cs.sceneEndQpc = qEnd;
				}
				const auto ds = g_activeDev->LastFrameDrawStats();
				cs.rigid = ds.rigid;
				cs.skinned = ds.skinned;
				cs.im3d = ds.im3d;
				cs.worldText = ds.worldText;
				cs.skin = ds.skin;
				cs.targetHz = tick.active ? loop.FullTickTargetHz() : 0u;
				cs.pass  = ds.passthrough;
				mc::DebugSessionRecordSimCpu(cs);
			}
			if (tick.longGap) {
				mc::LogInfo("SIM_GAP_PHASE: frame=%llu mode=%d game=%.2f scene=%.2f end2pre=%.2f hook=%.2f pace=%.2f waitSlot=%.2f",
				            static_cast<unsigned long long>(frameId), has3DView ? cam.LastMode() : -1,
				            validScene ? cs.gameMs : -1.0f, validScene ? cs.sceneMs : -1.0f,
				            validScene ? cs.endToPreMs : -1.0f, hookMs, cs.paceMs, cs.waitSlotMs);
			} else if (logSpike) {
				s_lastSimSpikeLogMs = now;
				const auto progress = mc::g_stallProgress.Sample(now);
				const int mode = has3DView ? cam.LastMode() : -1;
				// Present spans the previous submission. The scene can stall while the GPU replays it.
				mc::LogInfo("SIM_SPIKE: simDt=%.1fms [texCr=%.1fms(%u) texUp=%.1fms pres=%.1fms] dRB=%u dFnt=%u "
				            "frame=%llu mode=%d game=%.2f scene=%.2f end2pre=%.2f hook=%.2f pace=%.2f waitSlot=%.2f "
				            "acceptedAgeMs=%d frameLo31=%u replay=%d prevReplayBlock=0x%X currentReplayBlock=0x%X",
				            simGapMs, fCr, tick.texCrCnt, fUp, fPr, tick.readbacks, tick.fonts,
				            static_cast<unsigned long long>(frameId), mode, validScene ? cs.gameMs : -1.0f,
				            validScene ? cs.sceneMs : -1.0f, validScene ? cs.endToPreMs : -1.0f,
				            hookMs, cs.paceMs, cs.waitSlotMs, progress.acceptedAge, progress.acceptedFrame, progress.replay,
				            g_activeDev->DebugReplayBlocks().Previous(frameId), g_activeDev->DebugReplayBlocks().current);
			}
			// These timings overlap game/scene. The remainder of a tick also includes pacing, driver and mod work.
			const auto &rb = cs.readbacks;
			if ((logSpike || tick.longGap) && (tick.readbacks || rb.count || tick.texCrCnt)) {
				const auto &s = rb.surfaces;
				const auto &peak = tick.peakCreation;
				char burstTop[96] = "n/a";
				mc::TexCreateKind topCreate{};
				if (tick.burst.Top(topCreate))
					_snprintf_s(burstTop, _TRUNCATE, "%ux%u fmt=0x%X mips=%u x%u", topCreate.width, topCreate.height,
					            topCreate.format, topCreate.mips, topCreate.count);
				mc::LogInfo("SIM_GPU_IO: frame=%llu texCrMs=%.2f creates=%u peakCrMs=%.2f size=%ux%u fmt=0x%X mips=%u "
				            "rbAll=%u rbSim=%u rbMs=%.2f beforeCopyMs=%.2f mapMs=%.2f worstMs=%.2f failed=%u untimedMap=%u "
				            "front=%u isolated=%u submit=%u direct=%u vb=%u ib=%u peakSurface=%ux%u peakSurfaceMs=%.2f "
				            "burstTop=%s burstKinds=%u burstUntracked=%u",
				            static_cast<unsigned long long>(frameId), fCr, tick.texCrCnt, peak.qpc * inv,
				            peak.width, peak.height, peak.format, peak.mips, tick.readbacks, rb.count, rb.totalMs,
				            rb.beforeCopyMs, rb.mapMs, rb.worstMs, rb.failed, rb.untimedMap,
				            s.front, s.isolated, s.submit, s.direct, rb.vertex, rb.index,
				            s.peakWidth, s.peakHeight, rb.peakSurfaceMs, burstTop, tick.burst.kinds, tick.burst.untracked);
			}
		}
	}
	if (g_activeDev && tick.active && has3DView) {
		int64_t prevEnd = 0, begin = 0, end = 0;
		float waitSlot = 0.0f;
		g_activeDev->GetDebugSimPhaseQpc(prevEnd, begin, end, waitSlot);
		if (prevEnd >= prevStartQpc && prevEnd <= begin && begin <= end && end <= presentStartQpc) {
			const float pace = loop.LastPaceMs(), beforeScene = static_cast<float>(static_cast<double>(begin - prevEnd) * s_qpcToMs);
			g_simPhases.Add({ tick.gapMs, beforeScene > pace ? beforeScene - pace : 0.0f,
			                  static_cast<float>(static_cast<double>(end - begin) * s_qpcToMs),
			                  static_cast<float>(static_cast<double>(presentStartQpc - end) * s_qpcToMs),
			                  static_cast<float>(static_cast<double>(tick.presQpc) * s_qpcToMs), pace, waitSlot },
			                loop.FullTickTargetHz());
		}
	}
	if (g_activeDev && (g_lastTelMs == 0 || (now - g_lastTelMs) >= 1000u)) {
		g_lastTelMs = now;
		// The menu, chat commands and session overrides all end up here. A dragged slider gives one line per second.
		static mc::Config s_loggedConfig = mc::g_bootConfig;
		char changes[768];
		if (mc::FormatConfigChanges(s_loggedConfig, mc::g_cfg, changes, sizeof(changes)))
			mc::LogInfo("Config changed: %s", changes);
		s_loggedConfig = mc::g_cfg;
		const auto ds = g_activeDev->LastFrameDrawStats();
		const uint32_t freeVaMB = mc::SentinelQueryFreeVaMB();
		mc::TelemetrySetDrawsAndVa(ds.rigid, ds.skinned, ds.im3d, ds.passthrough, ds.worldText,
		                           static_cast<uint32_t>(mc::SentinelLevel()), freeVaMB);
	}
	if (g_activeDev && mc::FullLogOn()) {
		int64_t prevEnd = 0, begin = 0, end = 0;
		float waitSlot = 0.0f;
		g_activeDev->GetDebugSimPhaseQpc(prevEnd, begin, end, waitSlot);
		const double msPerTick = 1000.0 / static_cast<double>(s_qpcFreq.QuadPart);
		const bool valid = prevEnd >= prevStartQpc && prevEnd <= begin && begin <= end && end <= presentStartQpc;
		const auto ds = g_activeDev->LastFrameDrawStats();
		// beforeScene includes the pace wait.
		mc::FullLog("TICK frame=%llu dt=%.2f focus=%d 3d=%d mode=%d cam=%d target=%u beforeScene=%.2f scene=%.2f end2pre=%.2f pres=%.2f "
		            "pace=%.2f waitSlot=%.2f texCr=%u/%.2f texUp=%.2f rb=%u fonts=%u rigid=%u skin=%u im3d=%u pass=%u text=%u va=%u",
		            static_cast<unsigned long long>(frameId), tick.gapMs, focused ? 1 : 0, has3DView ? 1 : 0, static_cast<int>(cam.LastMode()),
		            cam.LastSubTickAllowed() ? 1 : 0, loop.FullTickTargetHz(), valid ? static_cast<double>(begin - prevEnd) * msPerTick : -1.0,
		            valid ? static_cast<double>(end - begin) * msPerTick : -1.0, valid ? static_cast<double>(presentStartQpc - end) * msPerTick : -1.0,
		            static_cast<double>(tick.presQpc) * msPerTick, loop.LastPaceMs(), waitSlot, tick.texCrCnt,
		            static_cast<double>(tick.texCrQpc) * msPerTick, static_cast<double>(tick.texUpQpc) * msPerTick, tick.readbacks, tick.fonts,
		            ds.rigid, ds.skinned, ds.im3d, ds.passthrough, ds.worldText, mc::SentinelQueryFreeVaMB());
	}
	if (g_lastStatMs == 0) {
		g_lastStatMs = now;
		return;
	}
	const DWORD dtMs = now - g_lastStatMs;
	if (dtMs >= 5000u && g_activeDev) {
		if (mc::g_cfg.logEnabled) {
			static mc::GpuMemoryLog s_gpuMemory;
			const auto gpuMem = g_activeDev->GpuMemory();
			if (s_gpuMemory.Take(gpuMem))
				mc::LogInfo("GPU_MEM: local=%u/%uMB shared=%u/%uMB over=%d", gpuMem.localUsed, gpuMem.localBudget,
				            gpuMem.sharedUsed, gpuMem.sharedBudget, gpuMem.Over() ? 1 : 0);
		}
		g_lastStatMs = now;
		mc::SimPhaseAverage::Phases avg{};
		float avgHz = 0.0f;
		if (g_simPhases.Take(loop.FullTickTargetHz(), now, avg, avgHz))
			mc::LogInfo("SIM_SLOW: %.1fHz of %u, average tick=%.2fms game=%.2f scene=%.2f end2pre=%.2f pres=%.2f waitSlot=%.2f pace=%.2f pedTick=%u",
			            avgHz, loop.FullTickTargetHz(), avg.tick, avg.game, avg.scene, avg.endToPresent, avg.present, avg.waitSlot, avg.pace,
			            mc::g_cfg.pedTickHz);
		const double secs = static_cast<double>(dtMs) / 1000.0;
		const uint32_t replays  = g_activeDev->TakeReplayCount();
		const uint32_t presents = g_activeDev->TakePresentCount();
		const float    maxRtDt  = g_activeDev->TakeMaxFrameDtMs();
		const float    maxSimDt = s_maxSimGapMs;
		s_maxSimGapMs = 0.0f;
		const uint32_t rawPkts  = mc::input::RawInputThread::Instance().TakePacketCount();
		const auto ds = g_activeDev->LastFrameDrawStats();
		const uint32_t freeVaMB = mc::SentinelQueryFreeVaMB();
		const auto &dg = mc::Diag();
		float simExMs = 0.0f, repExMs = 0.0f, presMs = 0.0f;
		g_activeDev->GetRenderTimingMs(simExMs, repExMs, presMs);
		float gpuBrk[5] = {};
		g_activeDev->GetGpuBreakdownMs(gpuBrk);
		mc::TelemetrySnapshot tel{};
		mc::TelemetryRead(tel);
		// An unfocused window throws the frame-time history away on purpose, and a max dt of 0 ms means no
		// frame was measured at all. Printing 0 for either is a number a reader will believe.
		char low1[12]{}, low01[12]{}, maxDt[16]{};
		mc::FormatStatOrNa(tel.fps1PctLow, low1, sizeof(low1), false);
		mc::FormatStatOrNa(tel.fps01PctLow, low01, sizeof(low01), false);
		mc::FormatStatOrNa(maxRtDt, maxDt, sizeof(maxDt), true);
		mc::gfx::ReplayDiagStats rd{};
		g_activeDev->GetReplayDiagStats(rd);
		mc::LogInfo("STAT L=L%u Sim=%.1fHz(max=%.1fms) Render=%.1fFPS(avg=%.1f,1%%=%s,0.1%%=%s,max=%s,cap=%u) Replay/s=%.0f RTms=%.2f/%.2f/%.2f Gpu=%.2fms(R:%.2f S:%.2f C:%.2f F:%.2f O:%.2f) Focus=%d VA=%uMB | "
		            "Draws/f: Rigid=%u Skin=%u Im3D=%u Pass=%u WT=%u | Cam: ok=%d mode=%d rawPkt/s=%.0f | "
		            "Diag: il=%u shd=%u tex=%u haz=%u rb=%u oom=%u peak=%uKB dxgi=%u fnt=%u/%u/%u cam=%u/%u/%u | "
		            "Rep: gpu=%.2fms dc=%u(map=%u) dBb=%u cf=%u hud=%u(%u) cl=%u wsd=%u wait=%.2fms | "
		            "HiZ: single=%u msaa=%u occPct=%.1f",
		            static_cast<unsigned>(mc::SentinelLevel()),
		            loop.MeasuredSimHz(),
		            maxSimDt,
		            g_activeDev->MeasuredRenderFps(),
		            static_cast<double>(presents) / secs,
		            low1,
		            low01,
		            maxDt,
		            mc::GetMaxFps(),
		            static_cast<double>(replays) / secs,
		            simExMs, repExMs, presMs, tel.gpuMs,
		            gpuBrk[0], gpuBrk[1], gpuBrk[2], gpuBrk[3], gpuBrk[4],
		            g_activeDev->LastFocused() ? 1 : 0,
		            freeVaMB,
		            ds.rigid, ds.skinned, ds.im3d, ds.passthrough, ds.worldText,
		            cam.LastSubTickAllowed() ? 1 : 0,
		            static_cast<int>(cam.LastMode()),
		            static_cast<double>(rawPkts) / secs,
		            dg.ilFail.load(std::memory_order_relaxed),
		            dg.shaderFail.load(std::memory_order_relaxed),
		            dg.texCreateFail.load(std::memory_order_relaxed),
		            dg.rtvSrvHazard.load(std::memory_order_relaxed),
		            dg.readbackCnt.load(std::memory_order_relaxed),
		            dg.arenaFail.load(std::memory_order_relaxed),
		            dg.arenaPeakKB.load(std::memory_order_relaxed),
		            dg.dxgiErr.load(std::memory_order_relaxed),
		            dg.fontFast.load(std::memory_order_relaxed),
		            dg.fontReal.load(std::memory_order_relaxed),
		            dg.fontGdiErr.load(std::memory_order_relaxed),
		            dg.camApplied.load(std::memory_order_relaxed),
		            dg.camSnaps.load(std::memory_order_relaxed),
		            dg.camMismatch.load(std::memory_order_relaxed),
		            static_cast<double>(rd.repGpuMs),
		            rd.repDrawCalls, rd.repMapCalls,
		            static_cast<unsigned>(rd.directToBb),
		            static_cast<unsigned>(rd.cfFolded),
		            static_cast<unsigned>(rd.hudCached),
		            rd.hudSavedDraws,
		            static_cast<unsigned>(rd.clActive),
		            rd.wsdCount,
		            static_cast<double>(rd.avgWaitMs),
		            mc::TelemetryTakeHiZBuilds(false), mc::TelemetryTakeHiZBuilds(true),
		            static_cast<double>(mc::TelemetryTakeHiZOcclusionPct()));
	}
}

bool IsExternalD3DCursorVisibleBridge()
{
	return mc::gfx::IsExternalD3DCursorVisible();
}

bool IsD3DCursorVisibleBridge()
{
	return IsExternalD3DCursorVisibleBridge() || mc::UiIsMenuOpen();
}

bool ReadGtaCamPosBridge(float outPos[3])
{
	if (!mc::SentinelEnv().isGta10US || !outPos) return false;
	__try {
		const float *ccP = reinterpret_cast<const float *>(mc::gta::kTheCamera + 0x9A4u);
		if (!isfinite(ccP[0]) || !isfinite(ccP[1]) || !isfinite(ccP[2])) return false;
		outPos[0] = ccP[0]; outPos[1] = ccP[1]; outPos[2] = ccP[2];
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

void OnMainDeviceShutdown()
{
	mc::ui::ShutdownOverlayOnRenderThread();
	// Join after presentation stops, outside the DLL loader lock.
	mc::JobSystem::Instance().Shutdown();
	mc::input::RawInputThread::Instance().Stop();
	mc::ui::ShutdownOverlayController();
	mc::gfx::InvalidateFontAtlasCache(nullptr);
	g_activeDev = nullptr;
	mc::retained::DetachWorldTextDevice();
	mc::retained::DetachLeafCaptureDevice();
}

void RecordFontAtlasScreenAnchorBridge(float wx, float wy, float wz, float sx, float sy, float clipW)
{
	mc::retained::World2DAnchorCollector::Instance().RecordCalcScreenAnchor(wx, wy, wz, sx, sy, clipW);
}

void OnMainDeviceReady(mc::gfx::ProxyD3D11Device9 *dev)
{
	mc::InstallRwDynVbNullGuard();
	g_activeDev  = dev;
	g_simWindow = {};
	g_background.Reset();
	g_simPhases.Reset();
	g_lastStatMs = GetTickCount();
	g_lastTelMs  = 0;
	mc::IssueReportUploadPendingCrashAsync();
	if (mc::SentinelHadPrevBootFail())
		mc::IssueReportNotifyBootOrDegradeAsync("[AUTO-BOOT-FAIL]", mc::SentinelBootReason());
	mc::JobSystem::Instance().InitLazy();
	if (mc::g_cfg.cefHostCap)
		mc::InstallCefHostCap();
	mc::ui::InitOverlayController();
	mc::ui::SetOverlayCursorContext(dev->GameHwnd(), &IsExternalD3DCursorVisibleBridge);
	dev->SetOverlayCallbacks(&mc::ui::RenderOverlayOnRenderThread, &mc::ui::ShutdownOverlayOnRenderThread);
	dev->SetHostShutdownCallback(&OnMainDeviceShutdown);
	dev->SetGtaHostCallbacks(&ReadGtaCamPosBridge, &mc::retained::ResolveCustomVsVehicleMotionId);
	mc::gfx::SetWndProcFilter(&mc::ui::HandleOverlayWndProc);
	mc::sim::InstallRefPoolFix();
	mc::sim::InstallStaticShadowCache();
	mc::sim::InstallOcclusionOff();
	mc::sim::InstallBuildingDnVertColOpt(dev->IsRetainedReady(), &mc::retained::IsBuildingDnRetainedActive);
	mc::sim::InstallModelInfoHashOpt();
	mc::sim::InstallDsoundAplCache();
	mc::sim::InstallVirtualProtectRwxCache();
	mc::sim::InstallVehEnvMapCoeffCache();
	mc::sim::InstallBeatInfoAndFxOpt();
	mc::sim::InstallPedNoColLightFix();
	mc::sim::InstallMathSse2();
	mc::sim::InstallRendererOpt(dev->IsRetainedReady() && !dev->IsVirtualGpu());
	mc::sim::InstallRwMathOpt();
	mc::sim::InstallFxParentLifetimeFix();
	mc::sim::InstallGlassPaneTiming();
	mc::sim::InstallSignTextOrder();
	mc::sim::InstallArizonaSjljFast();
	mc::sim::InstallArizonaApiCaches();
	mc::sim::DecoupledLoop::Instance().InstallSampFpsLimitHook();
	mc::retained::InstallLeafCapture(dev);
	mc::retained::World2DAnchorCollector::Instance().Install();
	mc::retained::TryActivateWorldTextL5(dev);
	if (mc::g_cfg.decoupledTick && mc::SentinelLevel() >= mc::DegradeLevel::kL4UniversalUltra) {
		// Always publish game HWND & cursor checker so Camera1000Hz and DecoupledLoop menu/CEF boost work even when RawInput1000Hz=0.
		mc::input::RawInputThread::Instance().SetD3DCursorChecker(&IsD3DCursorVisibleBridge);
		mc::input::RawInputThread::Instance().SetGameHwnd(dev->GameHwnd());
		if (mc::g_cfg.rawInput1000Hz)
			mc::input::RawInputThread::Instance().Start(dev->GameHwnd());
		if (mc::WantsCameraHooks(mc::g_cfg))
			mc::input::Camera1000Hz::Instance().Install();
		auto &loop = mc::sim::DecoupledLoop::Instance();
		if (loop.IsActive() || loop.Install())
			dev->SetDecoupledCallbacks(&ProvideLiveView1000Hz, &PublishSimViewToCamera, &IsMenuActiveBridge);
	} else {
		dev->SetDecoupledCallbacks(nullptr, &PublishSimViewToCamera, &IsMenuActiveBridge);
	}
	// Defer SubtickEngine's 29 GTA .text hooks until PedTick or Downsample is enabled (#213).
	mc::sim::InstallWorldPriorityBudget();
	if (mc::sim::ShouldInstallSubtickEngine())
		mc::sim::InstallSubtickEngine();
}

} // namespace

// Windows 11 drops timeBeginPeriod / NtSetTimerResolution for a process whose windows are hidden or minimized,
// unless the process opts out. Our SimThread pacing and FrameClock rely on that resolution, so opt out here.
// Resolved dynamically from kernel32.dll so Windows 7 (which lacks SetProcessInformation) keeps loading cleanly.
static bool OptOutTimerResolutionThrottling()
{
	using SetProcessInformationFn = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
	HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
	auto fn = k32 ? reinterpret_cast<SetProcessInformationFn>(GetProcAddress(k32, "SetProcessInformation")) : nullptr;
	if (!fn)
		return false;
	struct PowerThrottlingState {
		ULONG version;
		ULONG controlMask;
		ULONG stateMask;
	};
	constexpr int   kProcessPowerThrottling              = 4;   // PROCESS_INFORMATION_CLASS::ProcessPowerThrottling
	constexpr ULONG kPowerThrottlingCurrentVersion       = 1u;  // PROCESS_POWER_THROTTLING_CURRENT_VERSION
	constexpr ULONG kPowerThrottlingIgnoreTimerRes       = 0x4u; // PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
	PowerThrottlingState state{ kPowerThrottlingCurrentVersion, kPowerThrottlingIgnoreTimerRes, 0u };
	return fn(GetCurrentProcess(), kProcessPowerThrottling, &state, sizeof(state)) != FALSE;
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(hInst);
		const bool repairedTlsEpoch = RepairTlsStaticInitEpoch();
		struct DllMainAttachScope {
			DllMainAttachScope() { mc::SetDllMainAttachActive(true); }
			~DllMainAttachScope() { mc::SetDllMainAttachActive(false); }
		} attachScope;
		// Single-instance process guard: if a duplicate ModernCore copy (e.g. "ModernCore (2).asi")
		// is sitting in the same game folder, stay completely inert so double-hooking never happens.
		char mtxName[64]{};
		_snprintf_s(mtxName, sizeof(mtxName), _TRUNCATE, "Local\\ModernCore_Inst_%lu",
		            static_cast<unsigned long>(GetCurrentProcessId()));
		g_instMutex = CreateMutexA(nullptr, FALSE, mtxName);
		if (g_instMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
			CloseHandle(g_instMutex);
			g_instMutex       = nullptr;
			g_inactive = true;
			return TRUE;
		}
		mc::InitPaths(hInst);
		mc::LoadConfig();
		if (!mc::g_cfg.enabled) {
			g_inactive = true;
			if (g_instMutex) {
				CloseHandle(g_instMutex);
				g_instMutex = nullptr;
			}
			return TRUE;
		}
		mc::LogInit();
		mc::LogInfo(MC_BUILD_LINE);
		if (repairedTlsEpoch)
			mc::LogWarn("TlsEpoch: repaired zeroed _Init_thread_epoch (compatibility shim / loader TLS bug)");
		mc::LogInfo("TimerRes: power throttling opt-out for timer resolution %s",
		            OptOutTimerResolutionThrottling() ? "on" : "unavailable");
		if (mc::StartupDiagnosticsEnabled())
			mc::LogInfo("DIAG: startup build=%s %s pid=%lu", __DATE__, __TIME__, GetCurrentProcessId());
		mc::LogInfo("Config: En=%d Tear=%d Async=%d Bdl=%d Font=%d D3dxCopy=%d Ret=%d/%d/%d HiZ=%d Decoupled=%d Raw1000=%d SimHz=%u PedTick=%u MaxFps=%u",
		            mc::g_cfg.enabled ? 1 : 0, mc::g_cfg.allowTearing ? 1 : 0, mc::g_cfg.asyncPresent ? 1 : 0,
		            mc::g_cfg.borderless ? 1 : 0, mc::g_cfg.fontAtlas ? 1 : 0, mc::g_cfg.d3dxGpuCopy ? 1 : 0,
		            mc::g_cfg.retainedStatic ? 1 : 0, mc::g_cfg.retainedDynamic ? 1 : 0, mc::g_cfg.retainedIm3D ? 1 : 0,
		            mc::g_cfg.hiZCulling ? 1 : 0, mc::g_cfg.decoupledTick ? 1 : 0, mc::g_cfg.rawInput1000Hz ? 1 : 0,
		            mc::g_cfg.simHz, mc::g_cfg.pedTickHz, mc::g_cfg.maxFps);
		mc::g_bootConfig = mc::g_cfg;
		char custom[768];
		if (mc::FormatConfigCustom(mc::g_cfg, custom, sizeof(custom)))
			mc::LogInfo("Config custom (default->yours): %s", custom);
		mc::InstallModloaderExceptionGuard();
		mc::InstallRxPipelineInitGuard();
		mc::InstallPassiveCrashObserver();
		mc::RecordLifecycle(mc::LifecycleEvent::Boot);
		mc::SentinelBootBegin();

		if (mc::SentinelLevel() == mc::DegradeLevel::kL1PassiveSafe) {
			// Never spawn worker threads from DllMain (OS Loader Lock). Log L1 reason synchronously.
			mc::LogWarn("Sentinel L1 passive-safe active: %s", mc::SentinelBootReason());
		} else {
			mc::InstallSupersededPluginGuard();
			mc::gfx::SetFontAtlasScreenAnchorCallback(&RecordFontAtlasScreenAnchorBridge);
			mc::gfx::SetDeviceReadyCallback(&OnMainDeviceReady);
			mc::gfx::InstallD3D9Bridge();
		}
		if (mc::StartupDiagnosticsEnabled())
			mc::LogInfo("DIAG: DLL_PROCESS_ATTACH complete sentinel=L%u", static_cast<unsigned>(mc::SentinelLevel()));
	} else if (reason == DLL_PROCESS_DETACH) {
		if (g_inactive)
			return TRUE;
		mc::LogMarkShutdown();
		// ExitProcess may have stopped the log lock owner. Clear the boot marker before any logging or joins.
		if (reserved) {
			mc::FullLogProcessExit();
			mc::SentinelShutdown();
			mc::LogDiagnosticProcessExit();
			return TRUE;
		}
		mc::LogInfo("DLL_PROCESS_DETACH: shutting down");
		mc::RecordLifecycle(mc::LifecycleEvent::Shutdown);
		mc::sim::ShutdownSubtickEngine();
		mc::sim::ShutdownWorldPriorityBudget();
		mc::sim::DecoupledLoop::Instance().Shutdown();
		mc::input::Camera1000Hz::Instance().Shutdown();
		mc::input::RawInputThread::Instance().Stop();
		mc::ui::ShutdownOverlayController();
		mc::retained::ShutdownWorldTextL5();
		mc::retained::World2DAnchorCollector::Instance().Shutdown();
		mc::retained::ShutdownLeafCapture();
		mc::gfx::ShutdownD3D9Bridge();
		mc::ShutdownSupersededPluginGuard();
		mc::ShutdownRwDynVbNullGuard();
		mc::ShutdownRxPipelineInitGuard();
		mc::SentinelShutdown();
		mc::LogShutdown();
		if (g_instMutex) {
			CloseHandle(g_instMutex);
			g_instMutex = nullptr;
		}
	}
	return TRUE;
}
