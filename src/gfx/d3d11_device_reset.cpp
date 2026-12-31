// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_device9.h"
#include "d3d9_multisample.h"
#include "font_atlas.h"
#include "live_res_snapshot.h"
#include "d3d11_formats.h"
#include "d3d11_caps_fill.h"
#include "front_buffer.h"
#include "swapchain_transition.h"
#include "d3d11_state_block.h"
#include "d3d9_bridge.h"
#include "../core/amazing_camera_extent.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/sentinel.h"
#include "../core/telemetry.h"
#include "../sim/postfx_raster.h"
#include "../sim/renderer_opt.h"

#include <algorithm>
#include <math.h>
#include <string.h>

namespace mc::gfx {

HRESULT STDMETHODCALLTYPE ProxyD3D11Device9::Reset(D3DPRESENT_PARAMETERS *pPP)
{
	static thread_local bool t_inReset = false;
	if (m_detourReset && !t_inReset) {
		void *target = nullptr;
		if (!IsExternalCaptureD3D9Detour(m_detourReset)) {
			target = m_detourReset;
			if (void *plug = ResolveExternalPluginDetour(m_detourReset)) m_lastPluginReset = plug;
		} else {
			if (!m_lastPluginReset) m_lastPluginReset = GetPreCapturePluginDetour(1);
			if (m_lastPluginReset && !IsExternalCaptureD3D9Detour(m_lastPluginReset))
				target = m_lastPluginReset;
		}
		if (target) {
			t_inReset = true;
			HRESULT hr = D3DERR_DEVICELOST; const uint32_t seq0 = m_resetDispatch.sequence;
			const bool ok = InvokeD3D9ResetDetourSafe(target, this, pPP, hr);
			t_inReset = false;
			if (!ok && target == m_lastPluginReset) m_lastPluginReset = nullptr;
			if (m_resetDispatch.Resolve(seq0, ok, hr)) return hr;
		}
	}
	return ResetInternal(pPP);
}

HRESULT ProxyD3D11Device9::ResetInternal(D3DPRESENT_PARAMETERS *pPP)
{
	m_resetDispatch.Begin();
	ResetStreamFreqs(); // D3D9 returns every stream to divider 1 on Reset
	if (m_presenter.IsDeviceRemoved() && !m_presenter.CanRecoverFromDeviceLoss()) {
		if (m_curCmd) m_curCmd->Reset(static_cast<uint32_t>(m_frameId.fetch_add(1u, std::memory_order_relaxed) + 1u));
		return D3DERR_DEVICELOST;
	}
	if (m_retainedResetFn) m_retainedResetFn();
	m_deviceCapsCache.Invalidate();
	mc::gfx::InvalidateActiveD3D9CapsCache();
	m_resetFailed.store(true, std::memory_order_relaxed); // Stays set if ResetLocked faults.
	const HRESULT hr = m_resetDispatch.RunLocked(m_apiLock.enabled ? &m_apiLock.cs : nullptr, [&] { return ResetLocked(pPP); });
	m_resetFailed.store(FAILED(hr), std::memory_order_relaxed);
	return hr;
}

void ProxyD3D11Device9::ReleaseLiveGpuResourcesForDeviceLoss()
{
	// Runs while RenderThread is stopped, BEFORE the replacement D3D11Device exists: the dead device's refcount
	// must drop to zero and free 32-bit VA/driver memory first.
	RawByteBufTrim(); InvalidateFontAtlasCache(this);
	ClearTex2DPool();
	LivePtrArray<D11Texture9> texs; LivePtrArray<D11CubeTexture9> cubes;
	LivePtrArray<D11VertexBuffer9> vbs; LivePtrArray<D11IndexBuffer9> ibs;
	LivePtrArray<D11VertexShader9> vss; LivePtrArray<D11PixelShader9> pss;
	LivePtrArray<D11Surface9> shadowSurfs, surfs;
	struct Ctx {
		ProxyD3D11Device9 *self;
		LivePtrArray<D11Texture9> *texs; LivePtrArray<D11CubeTexture9> *cubes;
		LivePtrArray<D11VertexBuffer9> *vbs; LivePtrArray<D11IndexBuffer9> *ibs;
		LivePtrArray<D11VertexShader9> *vss; LivePtrArray<D11PixelShader9> *pss;
		LivePtrArray<D11Surface9> *shadowSurfs, *surfs;
	} ctx{ this, &texs, &cubes, &vbs, &ibs, &vss, &pss, &shadowSurfs, &surfs };
	RunSrwExclusiveSehSafe(&m_liveResLock, [](void *u) {
		auto *c = static_cast<Ctx *>(u);
		c->texs->SnapshotFrom(c->self->m_liveTextures); c->cubes->SnapshotFrom(c->self->m_liveCubes);
		c->vbs->SnapshotFrom(c->self->m_liveVbs);       c->ibs->SnapshotFrom(c->self->m_liveIbs);
		c->vss->SnapshotFrom(c->self->m_liveVs);        c->pss->SnapshotFrom(c->self->m_livePs);
		c->shadowSurfs->SnapshotFrom(c->self->m_liveShadowSurfs, true);
		c->surfs->SnapshotFrom(c->self->m_liveSurfs);
	}, &ctx);
	for (auto *s : shadowSurfs) s->ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
	for (auto *s : surfs)       s->RebuildForNewDevice(nullptr);
	for (auto *t : texs)        t->RebuildForNewDevice(nullptr, nullptr);
	for (auto *c : cubes)       c->RebuildForNewDevice(nullptr, nullptr);
	for (auto *b : vbs)         b->RebuildForNewDevice(nullptr);
	for (auto *b : ibs)         b->RebuildForNewDevice(nullptr);
	for (auto *s : vss)         s->RebuildForNewDevice(nullptr);
	for (auto *s : pss)         s->RebuildForNewDevice(nullptr);
	texs.ReleaseAll(); cubes.ReleaseAll(); vbs.ReleaseAll(); ibs.ReleaseAll();
	vss.ReleaseAll(); pss.ReleaseAll(); shadowSurfs.ReleaseAll(); surfs.ReleaseAll();
	m_deferQueue.FlushAll();
}

void ProxyD3D11Device9::RebuildLiveResourcesAfterDeviceLoss()
{
	ID3D11Device *dev = m_presenter.Device();
	if (!dev) return;
	LivePtrArray<D11Texture9> texs; LivePtrArray<D11CubeTexture9> cubes;
	LivePtrArray<D11VertexBuffer9> vbs; LivePtrArray<D11IndexBuffer9> ibs;
	LivePtrArray<D11VertexShader9> vss; LivePtrArray<D11PixelShader9> pss;
	LivePtrArray<D11Surface9> shadowSurfs, surfs;
	struct Ctx {
		ProxyD3D11Device9 *self;
		LivePtrArray<D11Texture9> *texs; LivePtrArray<D11CubeTexture9> *cubes;
		LivePtrArray<D11VertexBuffer9> *vbs; LivePtrArray<D11IndexBuffer9> *ibs;
		LivePtrArray<D11VertexShader9> *vss; LivePtrArray<D11PixelShader9> *pss;
		LivePtrArray<D11Surface9> *shadowSurfs, *surfs;
	} ctx{ this, &texs, &cubes, &vbs, &ibs, &vss, &pss, &shadowSurfs, &surfs };
	RunSrwExclusiveSehSafe(&m_liveResLock, [](void *u) {
		auto *c = static_cast<Ctx *>(u);
		c->texs->SnapshotFrom(c->self->m_liveTextures); c->cubes->SnapshotFrom(c->self->m_liveCubes);
		c->vbs->SnapshotFrom(c->self->m_liveVbs);       c->ibs->SnapshotFrom(c->self->m_liveIbs);
		c->vss->SnapshotFrom(c->self->m_liveVs);        c->pss->SnapshotFrom(c->self->m_livePs);
		c->shadowSurfs->SnapshotFrom(c->self->m_liveShadowSurfs, true);
		c->surfs->SnapshotFrom(c->self->m_liveSurfs);
	}, &ctx);
	for (auto *s : shadowSurfs) s->ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
	uint32_t okTex = 0, okBuf = 0, bufBlank = 0, okShd = 0, okSurf = 0;
	for (auto *s : surfs) if (s->RebuildForNewDevice(dev)) ++okSurf;
	for (auto *s : vss) if (s->RebuildForNewDevice(dev)) ++okShd;
	for (auto *s : pss) if (s->RebuildForNewDevice(dev)) ++okShd;
	for (auto *b : vbs) if (b->RebuildForNewDevice(dev)) { ++okBuf; bufBlank += b->DataLost(); }
	for (auto *b : ibs) if (b->RebuildForNewDevice(dev)) { ++okBuf; bufBlank += b->DataLost(); }
	struct TexRebuildCtx {
		D3D11Presenter *presenter;
		LivePtrArray<D11Texture9> *texs;
		LivePtrArray<D11CubeTexture9> *cubes;
		uint32_t ok, blank, freeVaMb; bool aborted;
	} texCtx{ &m_presenter, &texs, &cubes, 0u, 0u, SentinelQueryFreeVaMB(), false };
	if (!texs.empty() || !cubes.empty()) {
		if (m_presenter.CanSubmitSync()) {
			m_presenter.RunSyncOnRenderThread([](void *u, ID3D11Device *rdev, ID3D11DeviceContext *rctx) {
				auto *tc = static_cast<TexRebuildCtx *>(u);
				ID3D11Query *ev = nullptr;
				D3D11_QUERY_DESC qd{ D3D11_QUERY_EVENT, 0u };
				if (rdev && rctx) rdev->CreateQuery(&qd, &ev);
				auto drainAndTrim = [&]() {
					if (rctx) rctx->Flush();
					if (ev && rctx && SUCCEEDED(rdev->GetDeviceRemovedReason())) {
						rctx->End(ev);
						const uint64_t t0 = GetTickCount64();
						BOOL finished = FALSE;
						while (rctx->GetData(ev, &finished, sizeof(finished), 0u) == S_FALSE &&
						       (GetTickCount64() - t0) < 250ull) {
							tc->presenter->TouchRenderHeartbeat();
							Sleep(1u);
						}
					}
					IDXGIDevice3 *d3 = nullptr;
					if (rdev && SUCCEEDED(rdev->QueryInterface(IID_PPV_ARGS(&d3))) && d3) { d3->Trim(); d3->Release(); }
					tc->presenter->TouchRenderHeartbeat();
				};
				auto estTexBytes = [](UINT w, UINT h, UINT levels, D3DFORMAT fmt, uint32_t faces) -> uint64_t {
					const FormatInfo fi = GetFormatInfo(fmt, false, w, h);
					return EstimateTexPoolBucketBytes(fi.texFmt, (std::max)(1u, w), (std::max)(1u, h),
					                                  (std::max)(1u, levels), faces);
				};
				uint32_t done = 0u, doneSinceFlush = 0u, doneSinceDrain = 0u, failStreak = 0u;
				uint64_t bytesSinceFlush = 0ull, bytesSinceDrain = 0ull;
				auto step = [&](bool ok, bool lost, uint64_t estBytes) -> bool {
					if (ok) { ++tc->ok; tc->blank += lost ? 1u : 0u; failStreak = 0u; } else { ++failStreak; }
					++done; ++doneSinceFlush; ++doneSinceDrain;
					bytesSinceFlush += estBytes; bytesSinceDrain += estBytes;
					const TexRebuildPaceAction act = EvaluateTexRebuildPace(
						doneSinceFlush, bytesSinceFlush, doneSinceDrain, bytesSinceDrain, tc->freeVaMb);
					if (act == TexRebuildPaceAction::Drain) {
						drainAndTrim();
						doneSinceFlush = 0u; bytesSinceFlush = 0ull;
						doneSinceDrain = 0u; bytesSinceDrain = 0ull;
						tc->freeVaMb = SentinelQueryFreeVaMB();
					} else if (act == TexRebuildPaceAction::Flush) {
						if (rctx) rctx->Flush();
						tc->presenter->TouchRenderHeartbeat();
						doneSinceFlush = 0u; bytesSinceFlush = 0ull;
					}
					if (!ok && ShouldAbortDeviceLossRebuild(rdev->GetDeviceRemovedReason(), failStreak)) { tc->aborted = true; return false; }
					return true;
				};
				// Sequence RebuildForNewDevice before PixelsLost(): MSVC evaluates function arguments right-to-left.
				for (auto *t : *tc->texs)  { const bool ok = t->RebuildForNewDevice(rdev, rctx); if (!step(ok, t->PixelsLost(), estTexBytes(t->Width(), t->Height(), t->Levels(), t->Format(), 1u))) break; }
				if (!tc->aborted)
					for (auto *c : *tc->cubes) { const bool ok = c->RebuildForNewDevice(rdev, rctx); if (!step(ok, c->PixelsLost(), estTexBytes(c->Edge(), c->Edge(), c->Levels(), c->Format(), 6u))) break; }
				if (done > 0u) drainAndTrim();
				if (ev) ev->Release();
			}, &texCtx, /*preserveReplay=*/false);
		} else {
			uint32_t failStreak = 0u;
			for (auto *t : texs)  if (t->RebuildForNewDevice(dev, nullptr)) { ++texCtx.ok; texCtx.blank += t->PixelsLost(); failStreak = 0u; } else if (ShouldAbortDeviceLossRebuild(dev->GetDeviceRemovedReason(), ++failStreak)) { texCtx.aborted = true; break; }
			if (!texCtx.aborted)
				for (auto *c : cubes) if (c->RebuildForNewDevice(dev, nullptr)) { ++texCtx.ok; texCtx.blank += c->PixelsLost(); failStreak = 0u; } else if (ShouldAbortDeviceLossRebuild(dev->GetDeviceRemovedReason(), ++failStreak)) { texCtx.aborted = true; break; }
		}
	}
	okTex += texCtx.ok;
	LogInfo("DeviceLossRecovery: rebuilt live resources (tex=%u/%zu blank=%u surf=%u/%zu buf=%u/%zu bufBlank=%u shd=%u/%zu shadowCleared=%zu aborted=%d)",
	        okTex, texs.size() + cubes.size(), texCtx.blank, okSurf, surfs.size(), okBuf, vbs.size() + ibs.size(), bufBlank, okShd, vss.size() + pss.size(), shadowSurfs.size(), texCtx.aborted ? 1 : 0);
	texs.ReleaseAll(); cubes.ReleaseAll(); vbs.ReleaseAll(); ibs.ReleaseAll();
	vss.ReleaseAll(); pss.ReleaseAll(); shadowSurfs.ReleaseAll(); surfs.ReleaseAll();
}

HRESULT ProxyD3D11Device9::ResetLocked(D3DPRESENT_PARAMETERS *pPP)
{
	const bool recoveringFromLoss = m_presenter.IsDeviceRemoved();
	if (recoveringFromLoss) {
		DiscardAsyncUploads();
		m_savedMainCmd = nullptr;
		m_mainColorCopied = false;
		if (m_curCmd) { m_curCmd->ReleaseRetained(); m_curCmd->Reset(0u); m_curCmd = nullptr; m_curSlot = -1; }
		m_offscreenCmd.ReleaseRetained(); m_offscreenCmd.Reset(0u); m_offscreenDirty = false; m_offscreenNeedsStaticDrain = false;
		m_skinnedArenaSlices.clear(); m_worldTextArenaSlices.clear();
		for (int i = 0; i < kSamplerCount; ++i) m_tex[i] = nullptr;
		for (int i = 0; i < 4; ++i) { m_vb[i] = nullptr; m_vbOff[i] = m_vbStride[i] = 0; }
		m_dynVbMask = 0; m_ib = nullptr; SyncHeldDeviceRefs();
		if (m_vdecl) { m_vdecl->ReleasePrivate(); m_vdecl = nullptr; }
		if (m_vs)    { m_vs->ReleasePrivate();    m_vs    = nullptr; }
		if (m_ps)    { m_ps->ReleasePrivate();    m_ps    = nullptr; }
		ClearScratchDsvPool(); ClearShadowTexPool(); ClearTex2DPool();
		if (m_blitTmpRtv) { m_blitTmpRtv->Release(); m_blitTmpRtv = nullptr; }
		if (m_blitTmpTex) { m_blitTmpTex->Release(); m_blitTmpTex = nullptr; }
		m_blitTmpW = m_blitTmpH = 0u; m_blitTmpFmt = DXGI_FORMAT_UNKNOWN;
		m_mapReserve.Stop();
		if (m_curRT) { m_curRT->ReleasePrivate(); m_curRT = nullptr; }
		if (m_curDS) { m_curDS->ReleasePrivate(); m_curDS = nullptr; }
		m_effectiveDS = nullptr;
		m_deferQueue.FlushAll();
		if (m_mainColor) m_mainColor->ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
		if (m_mainDepth) m_mainDepth->ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
		// Rebind the view-cleared main-target proxy surfaces immediately so if RecreateDeviceAfterLoss,
		// RebuildLiveResources, or CreateMainTargets fails with D3DERR_DEVICELOST, GTA:SA's unchecked
		// GetRenderTarget(0)->Release() / GetDepthStencilSurface()->Release() at 0x007F9B69 never derefs NULL.
		m_curRT = m_mainColor; if (m_curRT) m_curRT->AddRefPrivate();
		m_curDS = m_mainDepth; if (m_curDS) m_curDS->AddRefPrivate();
		if (pPP) {
			if (pPP->BackBufferWidth  >= 64u) m_pp.BackBufferWidth  = pPP->BackBufferWidth;
			if (pPP->BackBufferHeight >= 64u) m_pp.BackBufferHeight = pPP->BackBufferHeight;
			if (pPP->hDeviceWindow) m_pp.hDeviceWindow = pPP->hDeviceWindow; else pPP->hDeviceWindow = m_hwnd;
			if (!m_pp.hDeviceWindow) m_pp.hDeviceWindow = m_hwnd;
			m_pp.Windowed = pPP->Windowed; m_pp.EnableAutoDepthStencil = pPP->EnableAutoDepthStencil; m_pp.AutoDepthStencilFormat = pPP->AutoDepthStencilFormat;
			m_pp.MultiSampleType    = pPP->MultiSampleType;
			m_pp.MultiSampleQuality = pPP->MultiSampleQuality;
			ApplyWindowModeForPP(m_pp);
		}
		RECT cr{};
		UINT swapW = m_pp.BackBufferWidth, swapH = m_pp.BackBufferHeight;
		if (m_hwnd && GetClientRect(m_hwnd, &cr) && cr.right >= 64 && cr.bottom >= 64) {
			swapW = static_cast<UINT>(cr.right);
			swapH = static_cast<UINT>(cr.bottom);
		}
		if (!m_presenter.RecreateDeviceAfterLoss(
		        swapW, swapH,
		        [](void *u) { static_cast<ProxyD3D11Device9 *>(u)->ReleaseLiveGpuResourcesForDeviceLoss(); },
		        this))
			return D3DERR_DEVICELOST;
		m_deviceGen.fetch_add(1u, std::memory_order_acq_rel);
		RebuildLiveResourcesAfterDeviceLoss();
		if (m_presenter.NoteDeviceLossIfRemoved("RebuildLiveResources")) return D3DERR_DEVICELOST;
		const uint32_t recoverVa = SentinelQueryFreeVaMB();
		const uint32_t texPoolPauseMb = ComputeTexArrayPoolPauseThresholdMb(
			m_presenter.AdapterVramMb(), m_presenter.AdapterSharedMb(), kLowVaCritThresholdMB);
		m_texPoolPausedForVa = (recoverVa > 0u && recoverVa < texPoolPauseMb);
		UpdateRawPoolPressure(recoverVa);
		UpdateTex2DPoolBudget(recoverVa);
		UpdatePendingCpuTrimBudget(recoverVa); m_deferQueue.SetFreeVaMb(recoverVa);
		if (recoverVa > 0u && recoverVa < kLowVaSoftThresholdMB) m_presenter.RequestDxgiTrim();
		RecordLifecycle(LifecycleEvent::TdrRecovered, 1, 0);
	} else {
		DrainAsyncUploads(); FlushOffscreenCmdIfDirty(); m_mainColorCopied = false;
		if (m_curCmd && m_curSlot >= 0) {
			// Flush pending resource uploads (e.g. fonts.txd / hud.txd loaded before boot Reset)
			// before resetting device state, because D3DPOOL_MANAGED textures survive IDirect3DDevice9::Reset!
			if (m_curCmd->CmdBytes() > 0) {
				LogInfo("ResetInternal: flushing %zu pending cmd bytes before Reset", m_curCmd->CmdBytes());
				m_skinnedArenaSlices.clear(); m_worldTextArenaSlices.clear();
				SyncHeldDeviceRefs(); m_presenter.SubmitSlot(m_curSlot, nullptr, m_mainColor ? m_mainColor->Rtv() : nullptr,
				                       true, &m_deferQueue, m_frameId.load(std::memory_order_relaxed), false);
				m_curCmd  = nullptr;
				m_curSlot = -1;
			} else {
				m_curCmd->Reset(m_curCmd->FrameSeq());
			}
		}
	}
	if (!recoveringFromLoss) {
		m_presenter.DrainAndResetExecutor();
		if (m_presenter.IsDeviceRemoved()) return D3DERR_DEVICELOST;
		ClearScratchDsvPool();
		if (m_blitTmpRtv) { DeferRelease(m_blitTmpRtv); m_blitTmpRtv = nullptr; }
		if (m_blitTmpTex) { DeferRelease(m_blitTmpTex); m_blitTmpTex = nullptr; }
		m_blitTmpW = m_blitTmpH = 0u; m_blitTmpFmt = DXGI_FORMAT_UNKNOWN;
		const ResetDisplayState prior{
			m_displayModeChanged, m_presenter.IsExclusiveFullscreen(), g_cfg.exclusiveFullscreen,
			pPP && (m_pp.Windowed != FALSE) != (pPP->Windowed != FALSE)
		};
		if (pPP) {
			if (m_presenter.IsExclusiveFullscreen()) m_presenter.SyncExclusiveFullscreenMain(true, true);
			if (pPP->BackBufferWidth  >= 64u) m_pp.BackBufferWidth  = pPP->BackBufferWidth;
			if (pPP->BackBufferHeight >= 64u) m_pp.BackBufferHeight = pPP->BackBufferHeight;
			if (pPP->hDeviceWindow) m_pp.hDeviceWindow = pPP->hDeviceWindow; else pPP->hDeviceWindow = m_hwnd;
			if (!m_pp.hDeviceWindow) m_pp.hDeviceWindow = m_hwnd;
			m_pp.Windowed = pPP->Windowed; m_pp.EnableAutoDepthStencil = pPP->EnableAutoDepthStencil; m_pp.AutoDepthStencilFormat = pPP->AutoDepthStencilFormat;
			m_pp.MultiSampleType    = pPP->MultiSampleType;
			m_pp.MultiSampleQuality = pPP->MultiSampleQuality;
			ApplyWindowModeForPP(m_pp);
		}
		if (!CreateMainTargets(m_pp.BackBufferWidth, m_pp.BackBufferHeight)) { m_presenter.NoteDeviceLossIfRemoved("CreateMainTargets"); return D3DERR_DEVICELOST; }
		const bool forceSwapResize = prior.ForceResize(CurrentFrameId(), m_displayModeChanged);
		RECT cr{};
		if (m_hwnd && GetClientRect(m_hwnd, &cr) && cr.right >= 64 && cr.bottom >= 64) {
			UpdateCachedClientSize(static_cast<uint32_t>(cr.right), static_cast<uint32_t>(cr.bottom));
			m_presenter.ResizeSwapChain(static_cast<UINT>(cr.right), static_cast<UINT>(cr.bottom), forceSwapResize);
		} else {
			UpdateCachedClientSize(m_pp.BackBufferWidth, m_pp.BackBufferHeight);
			m_presenter.ResizeSwapChain(m_pp.BackBufferWidth, m_pp.BackBufferHeight, forceSwapResize);
		}
		if (m_presenter.IsDeviceRemoved()) return D3DERR_DEVICELOST;
	} else {
		if (!CreateMainTargets(m_pp.BackBufferWidth, m_pp.BackBufferHeight)) { m_presenter.NoteDeviceLossIfRemoved("CreateMainTargets"); return D3DERR_DEVICELOST; }
	}

	// D3D9 Reset resets all device state to spec defaults; sync both CPU shadow and RenderThread executor.
	for (int i = 0; i < kSamplerCount; ++i) m_tex[i] = nullptr;
	for (int i = 0; i < 4; ++i) { m_vb[i] = nullptr; m_vbOff[i] = m_vbStride[i] = 0; }
	m_dynVbMask = 0; m_ib = nullptr; SyncHeldDeviceRefs();
	if (m_vdecl) { m_vdecl->ReleasePrivate(); m_vdecl = nullptr; }
	if (m_vs)    { m_vs->ReleasePrivate();    m_vs    = nullptr; }
	if (m_ps)    { m_ps->ReleasePrivate();    m_ps    = nullptr; }
	m_fvf = 0;
	m_replayBlocks.current |= ReplayBlockTrace::ResetDevice;
	m_mainColorDirtyThisFrame  = false;
	m_emittedRetainedThisFrame = false;
	m_lastSyncedCmdSeq         = 0u;
	m_curPassthroughMotionId   = 0u;
	m_presenter.SetGammaRamp(m_gamma); m_scanline.Reset();
	InitDefaultState();

	if (!m_curCmd)
		m_curCmd = &m_presenter.AcquireWriteSlot(m_curSlot);
	m_curCmd->Emit(CmdOp::ResetState, CmdSetU32{ 0, 0 });
	EmitTargets();
	ReplayAllStateToCmd();
	if (m_texPoolPausedForVa)
		m_curCmd->Emit(CmdOp::RetainedTrimPools, CmdSetU32{ 2u, SentinelQueryFreeVaMB() });
	RecordLifecycle(LifecycleEvent::Reset, m_pp.BackBufferWidth, m_pp.BackBufferHeight);
	if (IsGta10US()) {
		m_postFxRasterPending = true;
		m_postFxRasterStretchTried = false;
	}
	if (pPP) { m_pp.BackBufferCount = pPP->BackBufferCount; if (pPP->BackBufferWidth == 0u) pPP->BackBufferWidth = m_pp.BackBufferWidth; if (pPP->BackBufferHeight == 0u) pPP->BackBufferHeight = m_pp.BackBufferHeight; }
	LogInfo("Device Reset completed (%ux%u)", m_pp.BackBufferWidth, m_pp.BackBufferHeight);
	return D3D_OK;
}

} // namespace mc::gfx
