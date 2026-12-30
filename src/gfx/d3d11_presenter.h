// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "d3d11_cmd_stream.h"
#include "device_loss_policy.h"
#include "d3d11_gamma.h"
#include "presenter_pace_policy.h"
#include "present_fps_accounting.h"
#include "frame_percentiles.h"
#include "texture_device_loss.h"
#include "slot_events.h"
#include "readback_staging.h"
#include "readback_burst_holdoff.h"
#include "../core/readback_profile.h"
#include "window_focus_policy.h"
#include "bringup_diag.h"

#include <atomic>
#include <d3d11.h>
#include <dxgi1_5.h>
#include <stdint.h>
#include <vector>
#include <windows.h>

namespace mc::gfx {

HRESULT CreateHighPerfD3D11Device(IDXGIFactory1 *factory, UINT flags, ID3D11Device **outDev,
                                  ID3D11DeviceContext **outCtx, D3D_FEATURE_LEVEL *outFl);

// Dedicated [RenderThread] owning ID3D11DeviceContext, IDXGISwapChain1, and D3D11Executor.
class D3D11Presenter {
public:
	static constexpr int kNumSlots = 8; // Octa-buffered: 1 replay + 1 pending VS/exec + 6 Sim queue cushion (eliminates Async VS waitSlot stalls)
	static constexpr UINT kSwapBufferCount = 8u; // Aligned with dynamic MaxFrameLatency(8): eliminates WAS_STILL_DRAWING
	static constexpr int kGpuQuerySlots = 3;
	static constexpr int kGpuPaceSlots  = 4; // Adaptive 1-4 in-flight GPU pace fence slots (< kSwapBufferCount=8)
	using SyncTaskFn      = void (*)(void *user, ID3D11Device *dev, ID3D11DeviceContext *ctx);
	using LiveViewFn      = bool (*)(D3DMATRIX &outView, float &outSubTickAlpha, float &outProjScale, float &outRadarDYaw, int64_t nowQpc, uint64_t frameId);
	using OverlayRenderFn = void (*)(ID3D11Device *dev, ID3D11DeviceContext *ctx,
	                                 ID3D11RenderTargetView *bbRtv, UINT w, UINT h);
	using OverlayShutFn   = void (*)();

	bool Init(HWND hwnd, UINT width, UINT height);
	void Shutdown();

	void          SetLiveViewProvider(LiveViewFn fn) { m_liveViewFn.store(fn, std::memory_order_release); }
	void          SetOverlayCallbacks(OverlayRenderFn renderFn, OverlayShutFn shutFn) {
		m_overlayFn.store(renderFn, std::memory_order_release);
		m_overlayShutFn.store(shutFn, std::memory_order_release);
	}
	float         MeasuredRenderFps() const { return m_measuredRenderFps.load(std::memory_order_relaxed); }
	float         TakeMaxFrameDtMs() {
		return static_cast<float>(m_maxDtTenthMs.exchange(0u, std::memory_order_relaxed)) * 0.1f;
	}
	uint32_t      TakeReplayCount() { return m_replayCount.exchange(0, std::memory_order_relaxed); }
	uint32_t      TakePresentCount() { return m_presentCount.exchange(0, std::memory_order_relaxed); }
	bool          LastFocused() const { return m_lastFocused.load(std::memory_order_relaxed); }
	void          GetRenderTimingMs(float &outSimMs, float &outRepMs, float &outPresMs) const {
		outSimMs  = m_emaSimExecMs.load(std::memory_order_relaxed);
		outRepMs  = m_emaRepExecMs.load(std::memory_order_relaxed);
		outPresMs = m_emaPresentMs.load(std::memory_order_relaxed);
	}
	ID3D11Device *Device() const { return m_dev; }
	UINT          SwapWidth() const { return m_swapW; }
	UINT          SwapHeight() const { return m_swapH; }
	void          RequestReadbackTrim() { m_trimReadback.store(true, std::memory_order_release); }
	void          RequestDxgiTrim() { m_trimRequested.store(true, std::memory_order_release); if (m_evWake) SetEvent(m_evWake); }

	// VA pressure: release excess arena/command storage from idle slots not held by SimThread.
	size_t        TrimIdleArenaMemory(int activeWriteSlot = -1);
	bool          IsDeviceRemoved() const { return m_deviceRemoved.load(std::memory_order_acquire) || FAILED(m_textureLoss.Reason()); }
	HRESULT       EvaluateCooperativeLevel();
	bool          CanRecoverFromDeviceLoss();
	void          TouchRenderHeartbeat() { m_heartbeatMs.store(GetTickCount64(), std::memory_order_release); }
	bool          RecreateDeviceAfterLoss(UINT width, UINT height,
	                                      void (*beforeInit)(void *) = nullptr, void *beforeInitUser = nullptr);
	bool          NoteDeviceLossIfRemoved(const char *source, HRESULT hr = S_OK);
	ID3D11DeviceContext *ImmediateContext() const { return m_ctx; }
	TextureDeviceLoss &TextureLoss() { return m_textureLoss; }

	FrameCmdBuffer &AcquireWriteSlot(int &outSlot, bool isFrameBoundary = false);
	void            SubmitSlot(int slot, ID3D11ShaderResourceView *colorSrv, ID3D11RenderTargetView *mainRtv,
	                           bool isMinimized, DeferredReleaseQueue *releaseQueue, uint64_t frameId,
	                           bool allowReplay = true, bool preserveReplay = false);
	void            RunSyncOnRenderThread(SyncTaskFn fn, void *user, bool preserveReplay = false, bool drainStaticUploads = true);
	bool            CanSubmitSync() const { return m_thread && !m_inSyncWait; }
	void            BeginSubmitSlotWithSync(int slot, ID3D11RenderTargetView *mainRtv,
	                                        DeferredReleaseQueue *releaseQueue, uint64_t frameId,
	                                        bool preserveReplay, SyncTaskFn fn, void *user, bool traceReadback = false);
	void            WaitSyncDone();
	void            ResizeSwapChain(UINT width, UINT height, bool force = false);
	void            SetGameResolution(UINT width, UINT height) { m_gameW.store(width, std::memory_order_relaxed); m_gameH.store(height, std::memory_order_relaxed); }
	void            SyncExclusiveFullscreenMain(bool forceCheck, bool forceExit = false);
	void            SetUserWindowed(bool windowed) { m_userWindowed.store(windowed, std::memory_order_release); }
	bool            IsUserWindowed() const { return m_userWindowed.load(std::memory_order_acquire); }
	bool            IsExclusiveFullscreen() const { return m_isExclusiveFs.load(std::memory_order_acquire); }
	// [MainThread] False when hybrid policy keeps Borderless Flip, so emulated fullscreen must switch the mode.
	bool            FseOwnsDisplayMode() const;
	bool            IsInMainSwapOp() const { return m_inMainSwapOp.load(std::memory_order_acquire); }
	void            Drain();
	void            DrainAndResetExecutor();
	void            DrainStaticUploadsSync();
	uint32_t        NotifyActivated()   { const uint32_t seq = m_focusState.OnActivateApp(true); m_focusInvalidated.store(true, std::memory_order_release); return seq; }
	uint32_t        NotifyDeactivated() { const uint32_t seq = m_focusState.OnActivateApp(false); RestoreHwFseGamma(); ArmNoTearWindow(); m_focusInvalidated.store(true, std::memory_order_release); m_lastFocused.store(false, std::memory_order_release); m_trimRequested.store(true, std::memory_order_release); if (m_evWake) SetEvent(m_evWake); return seq; }
	void            NotifyRestored()    { ArmNoTearWindow(); m_focusInvalidated.store(true, std::memory_order_release); m_fseSyncDue.store(true, std::memory_order_release); m_vsyncResetReq.store(true, std::memory_order_release); }
	const WindowFocusState &FocusState() const { return m_focusState; }
	bool            IsAppActive() const { return m_focusState.IsAppActive(); }
	bool            HasTearingSwapChain() const { return m_swapChainHasTearing; }
	bool            ReadbackTexToCpu(ID3D11Texture2D *tex, uint32_t subres, uint32_t w, uint32_t h,
	                                 uint8_t *dst, uint32_t dstPitch, bool preserveReplay = false, bool resolveMain = false,
	                                 ReadbackTimes *times = nullptr);
	bool            ReadbackFrontBufferToCpu(ID3D11Texture2D *mainColorTex, uint32_t subres, uint32_t w, uint32_t h,
	                                         uint8_t *dst, uint32_t dstPitch, ReadbackTimes *times = nullptr);
	ID3D11Texture2D *ResolveMainReadbackTex(ID3D11Texture2D *fallbackTex, uint32_t w, uint32_t h) const;
	bool            EnqueueStaticTexUpload(D11Surface9 *owner, ID3D11Texture2D *tex, uint32_t subres,
	                                       uint32_t x, uint32_t y, uint32_t w, uint32_t h,
	                                       const void *data, uint32_t rowPitch, uint32_t bytes, bool isBC);
	bool            EnqueueStaticTexUploadConverted(D11Surface9 *owner, ID3D11Texture2D *tex, uint32_t subres,
	                                                D3DFORMAT srcFmt, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
	                                                const uint8_t *src, int srcPitch);
	bool            ExecuteReadbackNow(ID3D11Device *dev, ID3D11DeviceContext *dctx,
	                                   ID3D11Texture2D *tex, uint32_t subres, uint32_t w, uint32_t h,
	                                   uint8_t *dst, uint32_t dstPitch, ReadbackTimes *times = nullptr,
	                                   bool allowInterleave = true);
	bool            ExecuteBufReadbackNow(ID3D11Device *dev, ID3D11DeviceContext *dctx,
	                                      ID3D11Buffer *buf, uint32_t size, uint8_t *dst,
	                                      ReadbackTimes *times = nullptr);
	bool            CheckHeartbeatStalled() const;
	void            ExecuteOffscreenCmdSync(FrameCmdBuffer &buf, ID3D11RenderTargetView *mainRtv,
	                                        SyncTaskFn afterFn = nullptr, void *afterUser = nullptr,
	                                        bool drainStaticUploads = true);
	void            SetCursorImage(ID3D11ShaderResourceView *srv, UINT w, UINT h, int hotX, int hotY);
	void            SetCursorPos(int x, int y);
	void            SetCursorVisible(bool vis);
	bool            SetGammaRamp(const D3DGAMMARAMP &ramp);
	bool            IsGammaActive() const { return m_gammaState.IsActive(); }
	bool            NeedsShaderGamma() const { return m_gammaState.IsActive() && !m_hwFseGammaActive.load(std::memory_order_acquire); }
	void            RestoreHwFseGamma();
	void            GetGpuBreakdownMs(float outMs[5]) const { m_exec.GetGpuBreakdownMs(outMs); }
	void            GetReplayDiagStats(ReplayDiagStats &out);
	bool            IsVirtualGpu() const { return m_exec.IsVirtualGpu(); }
	bool            IsLowEndIgpu() const { return m_exec.IsLowEndIgpu(); }
	unsigned        AdapterVramMb() const { return m_exec.AdapterVramMb(); }
	unsigned        AdapterSharedMb() const { return m_exec.AdapterSharedMb(); }
	bool            IsHybridGpu() const { return m_exec.IsHybridGpu(); }
	bool            IsAppleMetal() const { return m_exec.IsAppleMetal(); }
	bool            IsUnsupportedHardware() const { return m_unsupportedHw; }
	// Startup result owned by the thread that calls Init().
	BringupStage    BringupFailStage() const { return m_failStage; }
	UINT            SwapBufferCount() const {
		if (m_legacySwapChain) return 2u;
		if (IsAppleMetal()) return 3u;
		if (IsVirtualGpu()) return 6u;
		if (m_dev && m_dev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_1) return 3u;
		const uint32_t vid = m_exec.AdapterVendorId(), vram = m_exec.AdapterVramMb();
		if (vid == 0x8086u || (vram > 0u && vram < 1024u)) return 3u;
		if (vid == 0x1002u || IsHybridGpu() || (vram > 0u && vram <= 2048u)) return 4u;
		return kSwapBufferCount;
	}
	bool            IsRetainedReady() const { return m_exec.IsRetainedReady(); }
	const RetainedVramBudget &RetainedVramBudgetInfo() const { return m_exec.RetainedVramBudgetInfo(); }

private:
	struct WorkItem {
		int                       slot           = -1;
		ID3D11ShaderResourceView *colorSrv       = nullptr;
		ID3D11RenderTargetView   *mainRtv        = nullptr;
		DeferredReleaseQueue     *releaseQueue   = nullptr;
		uint64_t                  frameId        = 0;
		bool                      isMinimized    = false;
		bool                      allowReplay    = true;
		bool                      preserveReplay = false;
		HANDLE                    executed       = nullptr;
		int64_t                   readbackQueued = 0;
	};

	struct RenderThreadCrashInfo {
		DWORD    code      = 0;
		uint32_t eip       = 0;
		uint32_t faultAddr = 0;
		uint32_t modOffset = 0;
		char     access    = '?';
		bool     hasFault  = false;
		char     modName[64]{};
	};

	static DWORD WINAPI ThreadEntry(LPVOID param);
	static LONG CaptureRenderThreadException(EXCEPTION_POINTERS *ep, RenderThreadCrashInfo &out);
	void ThreadLoop();
	void OnRenderThreadCrash(const RenderThreadCrashInfo &info);
	void RenderHeartbeat();
	bool CreateSwapChainAndBackbuffer(UINT w, UINT h, HRESULT *outHr = nullptr);
	void ReleaseBackbuffer();
	void AcquireBackbuffer();
	bool PauseForMainThreadSwapOp();
	void ResumeFromMainThreadSwapOp();
	static void PauseRenderTask(void *user, ID3D11Device *dev, ID3D11DeviceContext *ctx);
	void PresentBackbuffer(ID3D11ShaderResourceView *colorSrv, bool fromReplay = false, bool endRepTs = false,
	                       int releaseSlot = -1);
	void HandleDeviceLoss(const char *source, HRESULT hr, HRESULT reason);
	bool CheckExecutorDeviceLoss();
	void NoteReadbackFailure(ID3D11Device *dev, HRESULT hr);
	void NoteSwapChainLoss(const char *source, HRESULT hr);
	void FinishSwapResize(HRESULT hr, UINT width, UINT height);
	void SyncGammaLutOnRenderThread();
	HRESULT PresentSwapChain(UINT flags, bool fromReplay, bool recordPace, float &outPresMs, int64_t &outEndQpc);
	bool ShouldBypassGpuPaceQuery(uint32_t cap, float fps) const;
	uint32_t ComputeGpuPaceDepth(uint32_t cap, float fps) const;
	bool WaitForGpuPaceSlot(uint32_t maxInFlight, bool yieldOnWork = true);
	void DrainStaticTexUploads(int64_t budgetQpc, bool interleaveReplay = false);
	void DiscardStaticTexUploads();
	void ReleaseReplaySlot();
	void ReleaseCommandSlot(int slot);
	void ExecutePresent(const WorkItem &wi);
	bool RefreshStaleSimPresent(const WorkItem &wi, bool simCanDirectBb, bool endGpuQ);
	bool ExecuteDecoupledReplay(bool sleepIfIdle = true, bool awaitingShader = false);
	bool WaitForPresentSlot(PresentSchedule &schedule, bool yieldOnWake, bool allowWait = true, int64_t leadQpc = 0);
	void UpdateRenderFps(float frameExecMs, float presMs, int64_t nowQpc, bool fromReplay, HRESULT result);
	void PollGpuTimer();
	void PollReplayGpuTimer();
	void WaitWithMsgPump(HANDLE ev);
	void WaitForVisibleQueueSlot();

	HWND                    m_hwnd = nullptr;
	DWORD                   m_hwndThreadId = 0;
	ID3D11Device           *m_dev  = nullptr;
	ID3D11DeviceContext    *m_ctx  = nullptr; // [RenderThread]
	IDXGIFactory1          *m_factory = nullptr;
	IDXGISwapChain         *m_swapChain = nullptr;
	ID3D11Texture2D        *m_bbTex = nullptr;
	ID3D11RenderTargetView *m_bbRtv = nullptr;
	D3D11Executor           m_exec;           // [RenderThread]
	ReadbackSubmitStamps    m_readbackSubmit{}; // [RenderThread] From the readback's slot until its sync callback.

	UINT                    m_swapW = 0;
	UINT                    m_swapH = 0;
	bool                    m_tearingSupported    = false;
	bool                    m_swapChainHasTearing = false;
	bool                    m_legacySwapChain     = false;
	bool                    m_preferLegacySwapChain = false;
	uint32_t                m_wddmVersion         = 0u;
	bool                    m_unsupportedHw       = false;
	bool                    m_swapDriverFaulted   = false;
	BringupStage            m_failStage          = BringupStage::kNone; // [Init thread]
	bool                    m_hasWaitableLatency  = false;
	bool                    m_lastPresentDirectBb = false;
	float                   m_presPaceDelayMs     = 0.0f;
	ReadbackStaging          m_rbStaging;    // [RenderThread]
	BufferReadbackStaging    m_rbBufStaging; // [RenderThread]
	std::atomic<bool>        m_trimReadback{false}; // [Atomic: SimThread->RenderThread]
	ID3D11Texture2D        *m_msaaResolveTex      = nullptr;
	ID3D11ShaderResourceView *m_msaaResolveSrv    = nullptr;
	ID3D11RenderTargetView *m_msaaResolveRtv      = nullptr;
	UINT                    m_msaaResolveW        = 0;
	UINT                    m_msaaResolveH        = 0;
	void            ArmNoTearWindow() { m_noTearFrames.store(static_cast<int>(SwapBufferCount()) + 1, std::memory_order_release); }
	std::atomic<int>        m_noTearFrames{4};      // [Atomic: Main->Render]
	std::atomic<bool>       m_focusInvalidated{false}; // [Atomic: Main->Render] immediate Alt+Tab invalidation
	WindowFocusState        m_focusState{};
	std::atomic<bool>       m_deviceRemoved{false}; // [Atomic: Render->Main]
	SRWLOCK                 m_lossLock = SRWLOCK_INIT;
	DeviceLossRecoveryState m_lossState{};          // [Guarded by m_lossLock]
	TextureDeviceLoss       m_textureLoss;
	std::atomic<uint64_t>   m_heartbeatMs{0};       // [Atomic: Render->Main]
	std::atomic<bool>       m_inPresent{false};     // [Atomic: Render->Main]

	FrameCmdBuffer          m_cmdBufs[kNumSlots];
	int                     m_nextSlot = 0;
	uint32_t                m_seq      = 1;

	HANDLE                  m_thread = nullptr;
	HANDLE                  m_evWake = nullptr;
	HANDLE                  m_paceTimer = nullptr;
	SlotEvents<kNumSlots>   m_slotEvents;
	std::atomic<bool>       m_slotFree[kNumSlots];
	HANDLE                  m_evSyncDone   = nullptr;
	HANDLE                  m_evMainPaused = nullptr;
	HANDLE                  m_evMainResume = nullptr;
	HANDLE                  m_evQueuePop   = nullptr;
	std::atomic<bool>       m_inMainSwapOp{false};
	std::atomic<bool>       m_hasPendingWork{false}; // [Atomic: Sim->Render] lock-free wake check for GPU pace spin
	std::atomic<int>        m_queuedVisible{0};      // [Atomic: Sim/Render] visible (!preserveReplay) frames in m_pendingWork
	std::atomic<bool>       m_awaitingPendingVs{false}; // [Atomic: Render->Sim] true while ThreadLoop waits on Async VS
	std::atomic<bool>       m_gpuBoundAtomic{false}; // [Atomic: Render->Sim] mirrors m_gpuBoundState.active
	std::atomic<bool>       m_stop{false};

	SRWLOCK                 m_queueLock = SRWLOCK_INIT;
	WorkItem                m_pendingWork[kNumSlots]{};
	int                     m_qHead = 0;
	int                     m_qTail = 0;
	int                     m_qCount = 0;

	SyncTaskFn              m_syncFn             = nullptr;
	void                   *m_syncUser           = nullptr;
	bool                    m_syncPreserveReplay = false;
	bool                    m_syncDrainStatic    = true;
	bool                    m_inSyncWait         = false;

	// Dedicated out-of-band queue for first-time static texture streaming uploads (never bloats FrameCmdBuffer
	// arena or kills m_replaySlot during 64 MB mid-frame streaming bursts; drained in <=1.5 ms slices between Replays).
	struct StaticTexUpload {
		D11Surface9             *owner     = nullptr;
		ID3D11Texture2D         *tex       = nullptr;
		uint8_t                 *data      = nullptr;
		RawByteBuf::SharedBlock *sharedBlk = nullptr;
		uint32_t                 subres    = 0;
		uint32_t         x        = 0;
		uint32_t         y        = 0;
		uint32_t         w        = 0;
		uint32_t         h        = 0;
		uint32_t         rowPitch = 0;
		uint32_t         bytes    = 0;
		bool             isBC     = false;
		bool             ownsData = true;
	};
	SRWLOCK                     m_staticUpLock = SRWLOCK_INIT;
	std::vector<StaticTexUpload> m_staticUpBuf;
	size_t                      m_staticUpHead  = 0;
	size_t                      m_staticUpCount = 0;
	void PushStaticUploadLocked(const StaticTexUpload &op)
	{
		if (m_staticUpBuf.empty()) m_staticUpBuf.resize(64u);
		if (m_staticUpCount == m_staticUpBuf.size()) {
			const size_t oldCap = m_staticUpBuf.size();
			std::vector<StaticTexUpload> grown(oldCap * 2u);
			for (size_t i = 0; i < m_staticUpCount; ++i)
				grown[i] = m_staticUpBuf[(m_staticUpHead + i) % oldCap];
			m_staticUpBuf.swap(grown);
			m_staticUpHead = 0;
		}
		m_staticUpBuf[(m_staticUpHead + m_staticUpCount) % m_staticUpBuf.size()] = op;
		++m_staticUpCount;
	}
	bool PopStaticUploadLocked(StaticTexUpload &out)
	{
		if (m_staticUpCount == 0u) return false;
		out = m_staticUpBuf[m_staticUpHead];
		m_staticUpHead = (m_staticUpHead + 1u) % m_staticUpBuf.size();
		--m_staticUpCount;
		return true;
	}
	std::atomic<bool>           m_hasStaticUploads{false};
	std::atomic<size_t>         m_staticUpBytes{0};

	// D3D9 hardware cursor overlay (SA-MP renders its own cursor via SetCursorProperties/SetCursorPosition/ShowCursor).
	SRWLOCK                   m_cursorLock = SRWLOCK_INIT;
	ID3D11ShaderResourceView *m_cursorSrv  = nullptr;
	UINT                      m_cursorW    = 0;
	UINT                      m_cursorH    = 0;
	int                       m_cursorHotX = 0;
	int                       m_cursorHotY = 0;
	std::atomic<int>          m_cursorX{ 0 };
	std::atomic<int>          m_cursorY{ 0 };
	std::atomic<bool>         m_cursorVis{ false };
	std::atomic<bool>         m_cursorCheckDue{ false };

	SwapchainGammaState       m_gammaState{};
	SRWLOCK                   m_hwGammaLock      = SRWLOCK_INIT;
	IDXGIOutput              *m_hwGammaOut       = nullptr;
	DXGI_GAMMA_CONTROL        m_hwGammaSaved{};
	bool                      m_hwGammaHasSaved  = false;
	std::atomic<bool>         m_hwFseGammaActive{ false };
	void                      SyncHwFseGamma(IDXGIOutput *explicitOut = nullptr);
	std::atomic<UINT>         m_gameW{ 0u }, m_gameH{ 0u };

	// Decoupled 1000+ Hz RenderThread replay state (owned strictly by [RenderThread])
	std::atomic<LiveViewFn>      m_liveViewFn{ nullptr };    // [Atomic: Main/Sim->Render]
	std::atomic<OverlayRenderFn> m_overlayFn{ nullptr };     // [Atomic: Main/Sim->Render]
	std::atomic<OverlayShutFn>   m_overlayShutFn{ nullptr }; // [Atomic: Main/Sim->Render]
	int                       m_replaySlot     = -1;
	std::atomic<int>          m_replaySlotAtomic{ -1 };
	uint64_t                  m_replayFrameId  = 0;
	ID3D11ShaderResourceView *m_replayColorSrv  = nullptr;
	ID3D11Texture2D          *m_replayColorTex  = nullptr;
	ID3D11RenderTargetView   *m_replayMainRtv   = nullptr;
	bool                      m_replayMatchSwap  = false;
	bool                      m_lastCanPinReplay = false;
	int64_t                   m_qpcFreq        = 10000000LL;
	double                    m_qpcToMs        = 1000.0 / 10000000.0;
	int64_t                   m_fpsWindowQpc        = 0;
	int64_t                   m_lastPresentQpc      = 0;
	ReadbackBurstHoldoff      m_rbHoldoff{}; // Coalesce multi-readback bursts (#258, #390502, #451064)
	void RecordReadbackDone() noexcept {
		LARGE_INTEGER rbDone{};
		QueryPerformanceCounter(&rbDone);
		m_rbHoldoff.RecordDone(rbDone.QuadPart, m_qpcFreq);
	}
	PresentSchedule           m_presentSchedule{}; // [RenderThread]
	int64_t                   m_lastFocusCheckQpc = 0;
	uint32_t                  m_downsampleCounter = 0;
	PresentFpsAccounting      m_presentFps{}; // [RenderThread]
	uint32_t                  m_hbCounter         = 0;
	uint32_t                  m_localPresentBatch = 0;
	uint32_t                  m_localReplayBatch  = 0;
	float                     m_localEmaRepMs     = 0.0f;
	float                     m_localEmaRep1Ms    = 0.0f;
	float                     m_localEmaRepTotMs  = 0.0f;
	uint32_t                  m_replayExecForSim  = 0u;
	EqualCapReplayState       m_equalCapReplay{};
	int64_t                   m_lastVisibleSimQpc = 0;
	GpuBoundNoReplayState     m_gpuBoundState{};
	bool UpdateGpuBoundNoReplay(uint32_t effCfgSimHz, uint32_t cap, float curFps) {
		bool justEntered = false;
		const bool active = m_gpuBoundState.Update(
			effCfgSimHz, cap, curFps, m_replayExecForSim,
			m_emaSimExecMs.load(std::memory_order_relaxed), m_localEmaPresMs, m_lastGpuMs, justEntered, m_localEmaPaceWaitMs);
		// Consume the previous interval even if the new Sim frame cannot pin a replay slot.
		m_replayExecForSim = 0u;
		if (justEntered) m_repGpuMs.store(0.0f, std::memory_order_relaxed);
		m_gpuBoundAtomic.store(active, std::memory_order_release);
		return active;
	}
	float                     m_localEmaPresMs    = 0.0f;
	float                     m_localEmaPaceWaitMs = 0.0f;
	int64_t                   m_framePaceWaitQpc  = 0LL;
	VsyncLockRecoveryState    m_vsyncRecover{};
	std::atomic<uint8_t>      m_vsyncRecoverReq{0u};
	std::atomic<bool>         m_vsyncResetReq{false};
	std::atomic<bool>         m_paceStateResetReq{false};
	uint32_t                  m_cefPreemptStreak = 0u;
	float                     m_localEmaSimLeadMs = 1.0f;
	float                     m_localEmaSimTotMs  = 0.0f;
	uint32_t                  m_emaFlushCounter   = 0;
	std::atomic<float>        m_measuredRenderFps{0.0f};
	std::atomic<uint32_t>     m_replayCount{0};
	std::atomic<uint32_t>     m_presentCount{0};
	std::atomic<bool>         m_lastFocused{false};
	std::atomic<float>        m_emaSimExecMs{0.0f};
	std::atomic<float>        m_emaRepExecMs{0.0f};
	std::atomic<float>        m_emaPresentMs{0.0f};
	std::atomic<uint32_t>     m_maxDtTenthMs{0u};
	uint64_t                  m_lastRtSpikeLogMs = 0;
	uint64_t                  m_lastFocusCheckMs = 0;
	bool                      m_cachedFocused    = false;
	UINT                      m_swapChainFlags   = 0u;
	std::atomic<bool>         m_isExclusiveFs{false};
	std::atomic<bool>         m_fseDisabledAfterTdr{false}; // Session latch after FSE-associated TDR (#358504).
	std::atomic<bool>         m_userWindowed{false};
	std::atomic<bool>         m_fseSyncDue{false};
	std::atomic<bool>         m_fseExternalDrop{false};
	std::atomic<bool>         m_fseOverlayActive{false};
	FseExternalDropState      m_fseDropState{};
	std::atomic<bool>         m_needSwapRecreate{false};
	UINT                      m_recreateW = 0, m_recreateH = 0; // [MainThread] latest deferred resize
	std::atomic<bool>         m_trimRequested{false};
	uint32_t                  m_swapRecreateFailCnt = 0u;
	uint64_t                  m_swapRecreateLastFailMs = 0ull;
	bool            RecreateSwapChainMain();
	uint64_t                  m_fseRetryAfterMs  = 0ull;
	uint64_t                  m_fseLastCheckMs   = 0ull;
	uint64_t                  m_rtFsePollMs      = 0ull;
	HMONITOR                  m_lastFseMonitor   = nullptr;
	LUID                      m_crossAdapterDispLuid{};
	bool                      m_crossAdapterDisplay       = false;
	bool                      m_crossAdapterTearingBroken = false;
	bool                      m_lastFseWantRaw        = false;
	bool                      m_lastCfgFse            = false;
	bool                      m_fseCrossAdapterLogged = false;
	uint64_t                  m_lastCursorCheckMs = 0;
	void            UpdateDynamicMaxFrameLatency(uint32_t cap, float fps);
	void            RefreshDisplayHz();
	uint32_t        m_displayRefreshHz = 60u;
	ID3D11DeviceContext1     *m_ctx1             = nullptr;
	IDXGIDevice1             *m_dxgiDev          = nullptr;
	UINT                      m_curMaxLatency    = 0u;
	OsCursorOverlayState      m_osCursorState{};
	bool                      m_shouldBlitCursor = false;

	// Async non-blocking D3D11 GPU timestamp query ring + 4-in-flight GPU pace fence + 1%/0.1% low ring ([RenderThread])
	ID3D11Query              *m_tsDisjoint[kGpuQuerySlots] = {};
	ID3D11Query              *m_tsStart[kGpuQuerySlots]    = {};
	ID3D11Query              *m_tsEnd[kGpuQuerySlots]      = {};
	bool                      m_tsIssued[kGpuQuerySlots]   = {};
	uint32_t                  m_tsWriteIdx                 = 0;
	ID3D11Query              *m_repTsDisjoint[2]           = {};
	ID3D11Query              *m_repTsStart[2]              = {};
	ID3D11Query              *m_repTsEnd[2]                = {};
	bool                      m_repTsIssued[2]             = {};
	uint64_t                  m_repTsFrameId[2]            = {};
	uint64_t                  m_repGpuFrameId              = 0;
	uint32_t                  m_repTsWriteIdx              = 0;
	uint32_t                  m_repDiagTick                = 0;
	int64_t                   m_localWaitQpcSum            = 0;
	uint32_t                  m_localWsdBatch              = 0;
	std::atomic<uint32_t>     m_wsdCount{ 0u };
	std::atomic<float>        m_repGpuMs{ 0.0f };
	std::atomic<float>        m_avgWaitMs{ 0.0f };
	mutable uint32_t          m_paceDepthState             = 0u;
	mutable int32_t           m_paceHoldFrames             = 0;
	mutable uint32_t          m_wsdCooldownFrames          = 0u;
	ID3D11Query              *m_gpuPaceEv[kGpuPaceSlots]   = {};
	uint64_t                  m_gpuPaceIssuedSeq           = 0;
	uint64_t                  m_gpuPaceCompletedSeq        = 0;
	float                     m_lastGpuMs                  = 0.0f;
	float                     m_lastRenderMs               = 0.0f;
	float                     m_lastRepExecMs              = 0.0f;
	uint64_t                  m_lastFrameId                = 0;
	uint32_t                  m_lastCmdBytes               = 0;
	uint32_t                  m_prevHitchRb                = 0;
	uint32_t                  m_prevHitchFull              = 0;
	uint32_t                  m_prevHitchNoow              = 0;
	uint32_t                  m_prevHitchFnt               = 0;
	FramePercentiles          m_frameTimes{}; // [RenderThread]
	uint32_t                  m_lowFocusSeq                = 0; // [RenderThread]
	bool                      m_prevSubmittedFocused       = false; // [RenderThread]
	float                     m_fps1PctLow                 = 0.0f;
	float                     m_fps01PctLow                = 0.0f;
};

} // namespace mc::gfx
