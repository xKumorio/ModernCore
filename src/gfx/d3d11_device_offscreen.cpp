// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_device9.h"
#include "d3d11_formats.h"
#include "../core/debug_session.h"
#include "front_buffer.h"
#include "../sim/postfx_raster.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/sentinel.h"
#include "../core/util_inline.h"

#include <algorithm>
#include <shobjidl.h>
#include <string.h>

namespace mc::gfx {

bool ProxyD3D11Device9::MainDepthHazard(uint64_t fid) const
{
	// A smaller RT can keep the D3D9 main depth binding while D3D11 uses independent scratch depth.
	if (!m_effectiveDS) return m_curDS != nullptr;
	auto *owner = m_effectiveDS->OwnerTex();
	return m_effectiveDS->m_mainCmdWriteFrame == fid ||
	       (owner && (owner->m_mainCmdWriteFrame == fid || owner->m_mainCmdReadFrame == fid));
}

bool ProxyD3D11Device9::OnSetRenderTargetOffscreen(D11Surface9 *newRt)
{
	const uint64_t fid = m_frameId.load(std::memory_order_relaxed);
	if (newRt && newRt != m_mainColor) {
		const bool noIso = newRt->m_noOffscreenIso ||
		                   (newRt->OwnerTex() && newRt->OwnerTex()->m_noOffscreenIso);
		const bool dsHaz = MainDepthHazard(fid);
		const bool haz = noIso || dsHaz || (newRt->m_mainCmdWriteFrame == fid) ||
		                 (newRt->OwnerTex() && (newRt->OwnerTex()->m_mainCmdWriteFrame == fid ||
		                                        newRt->OwnerTex()->m_mainCmdReadFrame == fid));
		if (!m_savedMainCmd) {
			if (!haz && m_curCmd && (m_mainColorDirtyThisFrame || m_curCmd->CmdBytes() > 0u)) {
				m_savedMainCmd = m_curCmd;
				m_curCmd       = &m_offscreenCmd;
				if (!m_offscreenDirty) {
					m_offscreenCmd.Reset(0x80000000u | (++m_offscreenSeq));
					m_offscreenNeedsStaticDrain = false;
				}
				EmitTargets();
				m_needPodSync = true;
				ReplayAllStateToCmd();
				return true;
			}
			return false;
		}
		if (haz) {
			AbortOffscreenIsoToMain();
			return true;
		}
		return false;
	}
	if (m_savedMainCmd) {
		ExitOffscreenIso();
		return true;
	}
	return false;
}

void ProxyD3D11Device9::ExitOffscreenIso()
{
	if (!m_savedMainCmd)
		return;
	if (m_offscreenCmd.CmdBytes() > 0u)
		m_offscreenDirty = true;
	m_curCmd       = m_savedMainCmd;
	m_savedMainCmd = nullptr;
	EmitTargets();
	m_needPodSync = true;
	ReplayAllStateToCmd();
}

void ProxyD3D11Device9::FlushOffscreenCmdIfDirty()
{
	if (m_savedMainCmd)
		ExitOffscreenIso();
	if (!m_offscreenDirty)
		return;
	if (m_offscreenCmd.CmdBytes() > 0u)
		m_presenter.ExecuteOffscreenCmdSync(m_offscreenCmd, m_mainColor ? m_mainColor->Rtv() : nullptr, nullptr, nullptr, m_offscreenNeedsStaticDrain);
	m_offscreenCmd.Reset(0u);
	m_offscreenDirty = false;
	m_offscreenNeedsStaticDrain = false;
}

void ProxyD3D11Device9::AbortOffscreenIsoToMain()
{
	if (!m_savedMainCmd)
		return;
	if (m_curRT && m_curRT != m_mainColor) {
		m_curRT->m_noOffscreenIso = true;
		if (m_curRT->OwnerTex()) m_curRT->OwnerTex()->m_noOffscreenIso = true;
	}
	m_curCmd       = m_savedMainCmd;
	m_savedMainCmd = nullptr;
	FlushRetainedIfPending();
	if (m_curCmd && m_curCmd->CmdBytes() > 0u && m_curSlot >= 0) {
		if (m_presenter.CanSubmitSync()) {
			SyncHeldDeviceRefs();
			m_presenter.BeginSubmitSlotWithSync(
				m_curSlot, m_mainColor ? m_mainColor->Rtv() : nullptr, &m_deferQueue,
				m_frameId.load(std::memory_order_relaxed), false,
				[](void *, ID3D11Device *, ID3D11DeviceContext *) {}, nullptr);
			m_curCmd = &m_presenter.AcquireWriteSlot(m_curSlot);
			m_replayBlocks.current |= ReplayBlockTrace::OffscreenConflict;
			m_presenter.WaitSyncDone();
		} else {
			m_replayBlocks.current |= ReplayBlockTrace::OffscreenConflict;
		}
	}
	if (m_offscreenCmd.CmdBytes() > 0u)
		m_presenter.ExecuteOffscreenCmdSync(m_offscreenCmd, m_mainColor ? m_mainColor->Rtv() : nullptr);
	m_offscreenCmd.Reset(0u);
	m_offscreenDirty = false;
	m_offscreenNeedsStaticDrain = false;
	EmitTargets();
	m_needPodSync = true;
	ReplayAllStateToCmd();
}

void ProxyD3D11Device9::CheckOffscreenDrawHazard(bool usesVb, bool usesIb)
{
	if (!m_savedMainCmd)
		return;
	const uint64_t fid = m_frameId.load(std::memory_order_relaxed);
	if (MainDepthHazard(fid)) {
		AbortOffscreenIsoToMain();
		return;
	}
	const void *const tex2dVt = D11Texture9::StaticVtbl();
	for (int i = 0; i < kSamplerCount; ++i) {
		if (!m_tex[i]) continue;
		if (tex2dVt && *reinterpret_cast<const void * const *>(m_tex[i]) == tex2dVt) {
			auto *tex2d = static_cast<D11Texture9 *>(m_tex[i]);
			if (tex2d->m_mainCmdWriteFrame == fid) {
				AbortOffscreenIsoToMain();
				return;
			}
			if (tex2d->HasInflightUploads())
				m_offscreenNeedsStaticDrain = true;
		} else {
			m_offscreenNeedsStaticDrain = true;
		}
	}
	if (usesVb) {
		for (int i = 0; i < 4; ++i) {
			if (m_vb[i] && m_vb[i]->m_mainCmdWriteFrame == fid) {
				AbortOffscreenIsoToMain();
				return;
			}
		}
	}
	if (usesIb && m_ib && m_ib->m_mainCmdWriteFrame == fid)
		AbortOffscreenIsoToMain();
}

bool ProxyD3D11Device9::CheckOffscreenStretchRect(D11Surface9 *src, D11Surface9 *dst, FrameCmdBuffer *&outCmd)
{
	const uint64_t fid = m_frameId.load(std::memory_order_relaxed);
	if (src == m_mainColor) {
		m_mainColorCopied = true;
		if (m_savedMainCmd)
			AbortOffscreenIsoToMain();
		outCmd = &Cmd();
		return false;
	}
	if (!m_savedMainCmd && m_offscreenDirty && src && src->m_offCmdWriteFrame == fid && dst != m_mainColor) {
		if (src->HasInflightUploads()) m_offscreenNeedsStaticDrain = true;
		if (dst) {
			dst->MarkGpuWritten();
			dst->m_offCmdWriteFrame = fid;
		}
		outCmd = &m_offscreenCmd;
		return true;
	}
	if (m_savedMainCmd && src) {
		if (src->m_mainCmdWriteFrame == fid || (src->OwnerTex() && src->OwnerTex()->m_mainCmdWriteFrame == fid))
			AbortOffscreenIsoToMain();
		else if (src->HasInflightUploads())
			m_offscreenNeedsStaticDrain = true;
	}
	outCmd = &Cmd();
	return false;
}

HRESULT STDMETHODCALLTYPE ProxyD3D11Device9::StretchRect(IDirect3DSurface9 *src, CONST RECT *srcR,
                                                         IDirect3DSurface9 *dst, CONST RECT *dstR,
                                                         D3DTEXTUREFILTERTYPE filter)
{
	if (auto *plain = static_cast<D11Surface9 *>(src); plain && dst && !plain->D3DTex())
		return StretchPlainSurface(plain, srcR, static_cast<D11Surface9 *>(dst), dstR, filter);
	return RecordStretchRect(static_cast<D11Surface9 *>(src), srcR, static_cast<D11Surface9 *>(dst), dstR, filter, false);
}

// `once`: the copy runs in the simulated frame only, not again in the frames drawn between two of them.
HRESULT ProxyD3D11Device9::RecordStretchRect(D11Surface9 *s, const RECT *srcR, D11Surface9 *d, const RECT *dstR,
                                             D3DTEXTUREFILTERTYPE filter, bool once)
{
	FlushRetainedIfPending();
	if (!DrainAsyncUploads()) return D3DERR_OUTOFVIDEOMEMORY;
	ApiLockGuard lock(&m_apiLock);
	if (!s || !d || !s->D3DTex() || !d->D3DTex())
		return D3DERR_INVALIDCALL;
	FrameCmdBuffer *pCmd = nullptr;
	const bool inOffSr = CheckOffscreenStretchRect(s, d, pCmd);
	auto &cmd = *pCmd;
	if (!cmd.CanReplay()) return D3DERR_OUTOFVIDEOMEMORY;
	cmd.Retain(s); cmd.Retain(d);
	if (!inOffSr) MarkRtWritten(d);
	CmdStretchRect c{};
	c.srcTex     = s->D3DTex();
	c.srcSrv     = s->Srv() ? s->Srv() : (s->OwnerTex() ? s->OwnerTex()->Srv() : nullptr);
	c.srcSubres  = s->Subresource();
	c.srcW       = s->Desc().Width;
	c.srcH       = s->Desc().Height;
	c.hasSrcRect = srcR ? 1u : 0u;
	if (srcR) c.srcRect = *srcR;
	c.dstTex     = d->D3DTex();
	const LONG sw = srcR ? (srcR->right - srcR->left) : static_cast<LONG>(s->Desc().Width);
	const LONG sh = srcR ? (srcR->bottom - srcR->top) : static_cast<LONG>(s->Desc().Height);
	const LONG dw = dstR ? (dstR->right - dstR->left) : static_cast<LONG>(d->Desc().Width);
	const LONG dh = dstR ? (dstR->bottom - dstR->top) : static_cast<LONG>(d->Desc().Height);
	if (s == m_mainColor && IsGta10US() && !m_postFxRasterStretchTried &&
	    sim::IsUndersizedMainCopyStretch(d->Desc().Width, d->Desc().Height, dw, dh)) {
		m_postFxRasterPending = true;
		m_postFxRasterStretchTried = true;
	}
	D3D11_TEXTURE2D_DESC sDesc{}, dDesc{};
	s->D3DTex()->GetDesc(&sDesc); d->D3DTex()->GetDesc(&dDesc);
	const bool msaaNeedBlit = (sDesc.SampleDesc.Count != dDesc.SampleDesc.Count) &&
	                          ((sDesc.SampleDesc.Count == 1u) ||
	                           sw != dw || sh != dh || srcR != nullptr || dstR != nullptr ||
	                           sDesc.Width != dDesc.Width || sDesc.Height != dDesc.Height || sDesc.Format != dDesc.Format);
	const bool needBlit = (sw != dw || sh != dh || sDesc.Format != dDesc.Format || msaaNeedBlit);
	c.dstRtv     = needBlit ? d->EnsureRtv() : d->Rtv();
	if (needBlit && !c.dstRtv) return D3DERR_INVALIDCALL;
	c.forceBlit  = needBlit ? 1u : 0u;
	c.dstSubres  = d->Subresource();
	c.dstW       = d->Desc().Width;
	c.dstH       = d->Desc().Height;
	c.hasDstRect = dstR ? 1u : 0u;
	if (dstR) c.dstRect = *dstR;
	c.linearFilter = (filter >= D3DTEXF_LINEAR) ? 1u : 0u;
	c.preserveForUpload = once ? 1u : 0u;
	cmd.Emit(CmdOp::StretchRect, c);
	if (!cmd.CanReplay()) return D3DERR_OUTOFVIDEOMEMORY;
	if (d->HasReadShadow() && !srcR && !dstR && !needBlit && s != m_mainColor &&
	    sDesc.SampleDesc.Count == 1 && dDesc.SampleDesc.Count == 1 && (sDesc.BindFlags & D3D11_BIND_RENDER_TARGET))
		cmd.MarkShadowCopy();
	if (d->Subresource() == 0 && d->OwnerTex() && d->OwnerTex()->HasAutoGenMips() && d->OwnerTex()->FullSrv()) {
		cmd.Retain(d->OwnerTex());
		cmd.Emit(CmdOp::GenerateMips, CmdGenerateMips{ d->OwnerTex()->FullSrv() });
		d->OwnerTex()->MarkAllMipsUploaded();
	}
	return D3D_OK;
}

// Fills a texture from the top left corner of a render target without waiting for the graphics card.
// False: nothing was recorded, the caller has to move the pixels itself.
bool ProxyD3D11Device9::CopyTargetToTexture(D11Texture9 *src, D11Texture9 *dst)
{
	if (!src || !dst || src == dst || !m_curCmd || GetCurrentThreadId() != m_simThreadId) return false;
	if (src->OwnerDevice() != this || dst->OwnerDevice() != this || !src->D3DTex() || !dst->D3DTex()) return false;
	if ((src->Usage() & D3DUSAGE_RENDERTARGET) == 0u || src->Width() < dst->Width() || src->Height() < dst->Height())
		return false;
	D3D11_TEXTURE2D_DESC sd{}, dd{};
	src->D3DTex()->GetDesc(&sd); dst->D3DTex()->GetDesc(&dd);
	if (sd.Format != dd.Format || src->Format() != dst->Format() || sd.SampleDesc.Count != 1u || dd.SampleDesc.Count != 1u)
		return false;
	// Draws already recorded in this frame need the old pixels, also those of the main queue while the copy
	// goes to the one that runs before it.
	if (dst->m_lastRetainFrame == m_curCmd->FrameSeq()) return false;
	if (m_savedMainCmd && (dst->m_lastRetainFrame == m_savedMainCmd->FrameSeq() || dst->m_mainCmdReadFrame == CurrentFrameId()))
		return false;
	IDirect3DSurface9 *from = nullptr, *to = nullptr;
	src->GetSurfaceLevel(0u, &from);
	dst->GetSurfaceLevel(0u, &to);
	auto *s = static_cast<D11Surface9 *>(from), *d = static_cast<D11Surface9 *>(to);
	bool ok = false;
	if (s && d && !s->NeedsCpuConv() && !d->NeedsCpuConv() && !d->HasInflightUploads()) {
		const RECT area{ 0, 0, static_cast<LONG>(dst->Width()), static_cast<LONG>(dst->Height()) };
		ok = SUCCEEDED(RecordStretchRect(s, &area, d, nullptr, D3DTEXF_NONE, true));
	}
	if (from) from->Release();
	if (to) to->Release();
	return ok;
}

bool ProxyD3D11Device9::TryReadbackFromOffscreenIso(D11Surface9 *surf, uint32_t w, uint32_t h,
                                                    uint32_t rbPitch, uint8_t *rbDst, bool &outOk, ReadbackTimes *times)
{
	const uint64_t fid = m_frameId.load(std::memory_order_relaxed);
	if (!surf || surf == m_mainColor || surf->m_offCmdWriteFrame != fid)
		return false;
	if (!m_savedMainCmd && !m_offscreenDirty)
		return false;
	struct OffRbCtx {
		D3D11Presenter  *pres;
		ID3D11Texture2D *tex;
		uint32_t         subres, w, h, dstPitch;
		uint8_t         *dst;
		ReadbackTimes   *times;
		bool             ok;
	} rctx{ &m_presenter, surf->D3DTex(), surf->Subresource(), w, h, rbPitch, rbDst, times, false };
	const bool needStaticDrain = m_offscreenNeedsStaticDrain || surf->HasInflightUploads();
	m_presenter.ExecuteOffscreenCmdSync(
		m_offscreenCmd, m_mainColor ? m_mainColor->Rtv() : nullptr,
		[](void *u, ID3D11Device *dev, ID3D11DeviceContext *dctx) {
			auto *c = static_cast<OffRbCtx *>(u);
			c->ok = c->pres->ExecuteReadbackNow(dev, dctx, c->tex, c->subres, c->w, c->h, c->dst, c->dstPitch, c->times);
		}, &rctx, needStaticDrain);
	m_offscreenCmd.Reset(0x80000000u | (++m_offscreenSeq));
	m_offscreenDirty = false;
	m_offscreenNeedsStaticDrain = false;
	if (m_savedMainCmd) {
		EmitTargets();
		m_needPodSync = true;
		ReplayAllStateToCmd();
	}
	outOk = rctx.ok;
	return true;
}

namespace {

bool HasCmdFlag(const char *cmd, const char *flag)
{
	if (!cmd || !flag || !flag[0]) return false;
	const size_t flen = strlen(flag);
	for (const char *p = cmd; *p; ++p) {
		if (_strnicmp(p, flag, flen) != 0) continue;
		const bool leftOk  = (p == cmd || p[-1] == ' ' || p[-1] == '\t' || p[-1] == '"');
		const char next    = p[flen];
		const bool rightOk = (next == '\0' || next == ' ' || next == '\t' || next == '"' || next == '=');
		if (leftOk && rightOk) return true;
	}
	return false;
}

} // namespace

void ProxyD3D11Device9::PlaceUserWindow()
{
	if (!m_hwnd || !IsWindow(m_hwnd) || IsIconic(m_hwnd))
		return;

	RECT cr{};
	const bool gotCr = GetClientRect(m_hwnd, &cr) != FALSE;
	const UINT curW  = gotCr ? static_cast<UINT>((std::max)(0L, cr.right - cr.left)) : 0u;
	const UINT curH  = gotCr ? static_cast<UINT>((std::max)(0L, cr.bottom - cr.top)) : 0u;
	const bool collapsed = (curW < 64u || curH < 64u);

	if (!m_userWindowed) {
		// Rescue non-minimized 0x0 collapsed startup/borderless windows (e.g. Arizona -window / -old_window).
		if (!collapsed) return;
		ApplyWindowModeForPP(m_pp);
		if (GetClientRect(m_hwnd, &cr) && (cr.right - cr.left) >= 64 && (cr.bottom - cr.top) >= 64)
			m_presenter.ResizeSwapChain(static_cast<UINT>(cr.right - cr.left), static_cast<UINT>(cr.bottom - cr.top));
		return;
	}

	const UINT clientW = (m_userWinW >= 320u) ? m_userWinW : (std::max)(640u, m_pp.BackBufferWidth);
	const UINT clientH = (m_userWinH >= 240u) ? m_userWinH : (std::max)(480u, m_pp.BackBufferHeight);
	WINDOWINFO wiCur{}; wiCur.cbSize = sizeof(wiCur);
	const bool hasWiCur = (GetWindowInfo(m_hwnd, &wiCur) != FALSE);
	if (m_userWindowPlaced && !collapsed && hasWiCur && (wiCur.dwStyle & WS_THICKFRAME) == 0u &&
	    curW == clientW && curH == clientH) {
		return; // Already placed cleanly; keep the user's dragged position.
	}

	MONITORINFO mi{ sizeof(mi) };
	if (!GetMonitorInfoA(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi))
		return;
	LONG style         = static_cast<LONG>(WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPSIBLINGS);
	const LONG exStyle = (static_cast<LONG>(hasWiCur ? wiCur.dwExStyle : 0u) & ~(WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) | WS_EX_APPWINDOW;
	RECT wr{ 0, 0, static_cast<LONG>(clientW), static_cast<LONG>(clientH) };
	AdjustWindowRectEx(&wr, static_cast<DWORD>(style), FALSE, static_cast<DWORD>(exStyle));
	int ww = wr.right - wr.left;
	int wh = wr.bottom - wr.top;
	const int workW = mi.rcWork.right - mi.rcWork.left;
	const int workH = mi.rcWork.bottom - mi.rcWork.top;
	const bool framed = (ww <= workW && wh <= workH);
	int wx = mi.rcWork.left + (workW - ww) / 2;
	int wy = mi.rcWork.top  + (workH - wh) / 2;
	if (!framed) {
		style = static_cast<LONG>(WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPSIBLINGS);
		ww = static_cast<int>(clientW);
		wh = static_cast<int>(clientH);
		wx = mi.rcMonitor.left;
		wy = mi.rcMonitor.top;
	}
	SetWindowLongW(m_hwnd, GWL_STYLE, style);
	SetWindowLongW(m_hwnd, GWL_EXSTYLE, exStyle);
	SetWindowPos(m_hwnd, HWND_NOTOPMOST, wx, wy, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
	m_userWindowPlaced = true;
	ClipCursor(nullptr);
	m_presenter.ResizeSwapChain(clientW, clientH);
	LogInfo("DisplayMode: windowed %ux%u (%s)", clientW, clientH, framed ? "framed" : "frameless");
}

void ProxyD3D11Device9::ApplyWindowModeForPP(const D3DPRESENT_PARAMETERS &pp)
{
	if (!m_hwnd || !IsWindow(m_hwnd))
		return;
	if (IsIconic(m_hwnd) && m_presenter.IsAppActive()) ShowWindow(m_hwnd, SW_RESTORE);
	HMONITOR hMon = MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST);
	MONITORINFOEXA mi{};
	mi.cbSize = sizeof(mi);
	RECT monRc{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
	RECT workRc = monRc;
	char devName[32] = {};
	if (hMon && GetMonitorInfoA(hMon, reinterpret_cast<LPMONITORINFO>(&mi))) {
		monRc  = mi.rcMonitor;
		workRc = mi.rcWork;
		memcpy(devName, mi.szDevice, sizeof(devName) - 1);
	}
	UINT monW        = static_cast<UINT>((std::max)(64L, monRc.right - monRc.left));
	UINT monH        = static_cast<UINT>((std::max)(64L, monRc.bottom - monRc.top));
	const UINT baseW = (pp.BackBufferWidth  >= 64u) ? pp.BackBufferWidth  : monW;
	const UINT baseH = (pp.BackBufferHeight >= 64u) ? pp.BackBufferHeight : monH;

	const char *cmdLine          = GetCommandLineA();
	const bool hasOldWindow      = HasCmdFlag(cmdLine, "-old_window");
	const bool hasBorderlessFlag = HasCmdFlag(cmdLine, "-window");
	const bool extWindowed       = (pp.Windowed != FALSE) || hasOldWindow || hasBorderlessFlag;
	const bool wasWindowed       = m_hasInitWindowMode ? m_wasWindowedPP : extWindowed;
	const bool enterWindowed     = m_hasInitWindowMode && !wasWindowed && extWindowed;
	m_hasInitWindowMode          = true;
	m_wasWindowedPP              = extWindowed;
	m_extWindowed                = extWindowed;

	if (!extWindowed) {
		m_userWindowed     = false;
		m_userWindowPlaced = false;
	} else if (enterWindowed) {
		m_userWindowed     = true;
		m_userWindowPlaced = false;
	}
	// Borderless windowed startup (-window on Arizona, or full-monitor wmode.asi/crashes.asi without -old_window)
	// must stay frameless WS_POPUP rather than injecting WS_CAPTION (which overflows 1936x1119 off-screen).
	const bool startupBorderlessWin = extWindowed && !m_userWindowed && !hasOldWindow &&
	                                  (hasBorderlessFlag || (baseW >= monW && baseH >= monH));
	// Allow /mc fse and classic fullscreen Alt+Tab minimize on full-monitor borderless startup (Arizona/crashes.asi
	// forcing pp.Windowed=TRUE) while still protecting real framed windows (-old_window / Alt+Enter / smaller windows).
	const bool realWindowed = m_userWindowed || hasOldWindow || (extWindowed && !startupBorderlessWin);
	m_presenter.SetUserWindowed(realWindowed);
	if (m_userWindowed) {
		if (enterWindowed || (baseW >= 320u && baseH >= 240u)) {
			m_userWinW = baseW;
			m_userWinH = baseH;
		}
		PostMessageA(m_hwnd, kMsgDeferUserWindow, 0, 0);
	}

	const bool borderless = (!extWindowed) || (g_cfg.borderless && !m_userWindowed) || startupBorderlessWin;
	// Radmir clientside.dll owns its borderless window lifecycle and boots unfocused; do not auto-minimize it.
	const bool radmirBorderless = extWindowed && (GetModuleHandleA("clientside.dll") != nullptr);
	m_fullscreenEmulated = (!realWindowed) && !g_cfg.borderless &&
	                       (!hasBorderlessFlag || g_cfg.exclusiveFullscreen) && !radmirBorderless;

	const bool winFocused = !IsIconic(m_hwnd) && m_presenter.IsAppActive() &&
	                        (GetForegroundWindow() == m_hwnd || m_frameId.load(std::memory_order_relaxed) <= 1u);
	if (m_fullscreenEmulated && !m_presenter.FseOwnsDisplayMode() && (baseW != monW || baseH != monH)) {
		memcpy(m_dispDevice, devName, sizeof(m_dispDevice));
		m_dispW = baseW;
		m_dispH = baseH;
		if (winFocused) {
			DEVMODEA dm{};
			dm.dmSize       = sizeof(dm);
			dm.dmFields     = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
			dm.dmPelsWidth  = baseW;
			dm.dmPelsHeight = baseH;
			dm.dmBitsPerPel = 32;
			const char *targetDev = devName[0] ? devName : nullptr;
			if (ChangeDisplaySettingsExA(targetDev, &dm, nullptr, CDS_FULLSCREEN, nullptr) == DISP_CHANGE_SUCCESSFUL) {
				m_displayModeChanged = true;
				if (hMon && GetMonitorInfoA(hMon, reinterpret_cast<LPMONITORINFO>(&mi)))
					monRc = mi.rcMonitor;
				else
					monRc = RECT{ 0, 0, static_cast<LONG>(baseW), static_cast<LONG>(baseH) };
				monW = static_cast<UINT>((std::max)(64L, monRc.right - monRc.left));
				monH = static_cast<UINT>((std::max)(64L, monRc.bottom - monRc.top));
				LogInfo("DisplayMode: switched to %ux%u (CDS_FULLSCREEN)", monW, monH);
			}
		} else {
			m_displayModeChanged = true;
		}
	} else if (!m_fullscreenEmulated && m_displayModeChanged) {
		RestoreDisplayModeIfNeeded();
		if (hMon && GetMonitorInfoA(hMon, reinterpret_cast<LPMONITORINFO>(&mi))) {
			monRc  = mi.rcMonitor;
			workRc = mi.rcWork;
			monW   = static_cast<UINT>((std::max)(64L, monRc.right - monRc.left));
			monH   = static_cast<UINT>((std::max)(64L, monRc.bottom - monRc.top));
		}
	}

	WINDOWINFO wiMode{}; wiMode.cbSize = sizeof(wiMode);
	const bool hasWiMode = (GetWindowInfo(m_hwnd, &wiMode) != FALSE);
	LONG style   = static_cast<LONG>(hasWiMode ? wiMode.dwStyle : 0u);
	LONG exStyle = static_cast<LONG>(hasWiMode ? wiMode.dwExStyle : 0u);
	if (borderless) {
		style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_SYSMENU);
		style |= WS_POPUP | WS_MINIMIZEBOX | WS_VISIBLE;
		exStyle = (exStyle & ~(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE)) | WS_EX_APPWINDOW;
		SetWindowLongW(m_hwnd, GWL_STYLE, style);
		SetWindowLongW(m_hwnd, GWL_EXSTYLE, exStyle);
		if (!IsIconic(m_hwnd)) {
			SetWindowPos(m_hwnd, HWND_NOTOPMOST, monRc.left, monRc.top,
			             static_cast<int>(monW), static_cast<int>(monH),
			             winFocused ? (SWP_FRAMECHANGED | SWP_SHOWWINDOW) : (SWP_FRAMECHANGED | SWP_NOACTIVATE));
		}
	} else if (!m_userWindowed && !IsIconic(m_hwnd)) {
		// Preserve launcher/mod-owned windowed styles when already sized; only rescue unsized 0x0 HWNDs.
		RECT curCr{};
		const bool hasValidClient = GetClientRect(m_hwnd, &curCr) &&
		                            (curCr.right - curCr.left) >= 64 && (curCr.bottom - curCr.top) >= 64;
		if (!hasValidClient) {
			LONG winStyle = static_cast<LONG>(WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPSIBLINGS);
			exStyle &= ~WS_EX_TOPMOST;
			RECT wr{ 0, 0, static_cast<LONG>(baseW), static_cast<LONG>(baseH) };
			AdjustWindowRectEx(&wr, static_cast<DWORD>(winStyle), FALSE, static_cast<DWORD>(exStyle));
			int ww = wr.right - wr.left;
			int wh = wr.bottom - wr.top;
			const int workW = workRc.right - workRc.left;
			const int workH = workRc.bottom - workRc.top;
			int wx = workRc.left + (workW - ww) / 2;
			int wy = workRc.top  + (workH - wh) / 2;
			if (ww > workW || wh > workH) {
				winStyle = static_cast<LONG>(WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE | WS_CLIPSIBLINGS);
				ww = static_cast<int>(baseW);
				wh = static_cast<int>(baseH);
				wx = monRc.left;
				wy = monRc.top;
			}
			SetWindowLongW(m_hwnd, GWL_STYLE, winStyle);
			SetWindowLongW(m_hwnd, GWL_EXSTYLE, exStyle);
			SetWindowPos(m_hwnd, HWND_NOTOPMOST, wx, wy, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
		}
	}
	if (!IsWindowVisible(m_hwnd) && !IsIconic(m_hwnd)) ShowWindow(m_hwnd, SW_SHOW);
}

void ProxyD3D11Device9::EnsureTaskbarTab(HWND hwnd, const char *reason, bool logDiag)
{
	if (!hwnd || !IsWindowVisible(hwnd)) return;
	WINDOWINFO info{};
	info.cbSize = sizeof(info);
	if (!GetWindowInfo(hwnd, &info)) return;
	const LONG st = static_cast<LONG>(info.dwStyle);
	const LONG exSt = static_cast<LONG>(info.dwExStyle);
	if ((exSt & WS_EX_APPWINDOW) == 0 || (exSt & WS_EX_TOOLWINDOW) != 0)
		SetWindowLongW(hwnd, GWL_EXSTYLE, (exSt & ~WS_EX_TOOLWINDOW) | WS_EX_APPWINDOW);
	// Run ITaskbarList::AddTab on a tiny 1-shot STA worker so we NEVER initialize/change COM apartment
	// or pump re-entrant STA messages inside GTA's main thread / WndProc (protects CEF & Radmir).
	static std::atomic<bool> s_tabBusy{ false };
	if (!s_tabBusy.exchange(true, std::memory_order_acq_rel)) {
		auto tabWorker = [](LPVOID p) -> DWORD {
			HWND target = reinterpret_cast<HWND>(p);
			static const CLSID kClsidTaskbarList = { 0x56FDF344u, 0xFD6Du, 0x11D0u, { 0x95u, 0x8Au, 0x00u, 0x60u, 0x97u, 0xC9u, 0xA0u, 0x90u } };
			static const IID   kIidTaskbarList   = { 0x56FDF342u, 0xFD6Du, 0x11D0u, { 0x95u, 0x8Au, 0x00u, 0x60u, 0x97u, 0xC9u, 0xA0u, 0x90u } };
			using CoCreateFn = HRESULT(WINAPI *)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID *);
			using CoInitFn   = HRESULT(WINAPI *)(LPVOID, DWORD);
			using CoUninitFn = void(WINAPI *)();
			if (HMODULE hOle = LoadLibraryA("ole32.dll")) {
				auto pInit   = reinterpret_cast<CoInitFn>(GetProcAddress(hOle, "CoInitializeEx"));
				auto pUninit = reinterpret_cast<CoUninitFn>(GetProcAddress(hOle, "CoUninitialize"));
				auto pCreate = reinterpret_cast<CoCreateFn>(GetProcAddress(hOle, "CoCreateInstance"));
				if (pInit && pCreate) {
					const HRESULT hrInit = pInit(nullptr, COINIT_APARTMENTTHREADED);
					if (SUCCEEDED(hrInit)) {
						ITaskbarList *tb = nullptr;
						if (SUCCEEDED(pCreate(kClsidTaskbarList, nullptr, CLSCTX_INPROC_SERVER, kIidTaskbarList, reinterpret_cast<void **>(&tb))) && tb) {
							if (SUCCEEDED(tb->HrInit()) && IsWindowVisible(target)) tb->AddTab(target);
							tb->Release();
						}
						if (pUninit) pUninit();
					}
				}
				FreeLibrary(hOle);
			}
			s_tabBusy.store(false, std::memory_order_release);
			return 0;
		};
		if (!SpawnPinnedThread(tabWorker, reinterpret_cast<LPVOID>(hwnd), 65536u))
			s_tabBusy.store(false, std::memory_order_release);
	}
	if (logDiag) {
		static uint32_t s_logCnt = 0u;
		if (s_logCnt < 12u) {
			++s_logCnt;
			LogInfo("WindowTaskbar[%s]: hwnd=%p st=0x%08lX ex=0x%08lX vis=%d iconic=%d owner=%p bdl=%d fsEmu=%d fse=%d",
			        reason ? reason : "-", hwnd, static_cast<unsigned long>(st), static_cast<unsigned long>(exSt),
			        IsWindowVisible(hwnd) ? 1 : 0, IsIconic(hwnd) ? 1 : 0, GetWindow(hwnd, GW_OWNER),
			        g_cfg.borderless ? 1 : 0, m_fullscreenEmulated ? 1 : 0, m_presenter.IsExclusiveFullscreen() ? 1 : 0);
		}
	}
}

HRESULT STDMETHODCALLTYPE ProxyD3D11Device9::GetFrontBufferData(UINT swapChain, IDirect3DSurface9 *dst)
{
	if (swapChain || !dst || !m_mainColor || dst == m_mainColor) return D3DERR_INVALIDCALL;
	auto *d = static_cast<D11Surface9 *>(dst);
	if (d->Desc().Pool != D3DPOOL_SYSTEMMEM && d->Desc().Pool != D3DPOOL_SCRATCH) return D3DERR_INVALIDCALL;
	if (d->Desc().Format != D3DFMT_A8R8G8B8 && d->Desc().Format != D3DFMT_X8R8G8B8) return D3DERR_INVALIDCALL;
	ApiLockGuard lock(&m_apiLock);
	const auto &srcDesc = m_mainColor->Desc();
	const auto &dstDesc = d->Desc();
	if (CanReadFrontBufferDirect(srcDesc.Format, dstDesc.Format, srcDesc.Width, srcDesc.Height,
	                             dstDesc.Width, dstDesc.Height)) {
		if (!ReadbackSurfaceToCpu(m_mainColor, "GetFrontBuf", true, d)) return E_FAIL;
		d->ClearGpuWritten();
		return D3D_OK;
	}
	if (!ReadbackSurfaceToCpu(m_mainColor, "GetFrontBuf", true)) return E_FAIL;
	if (!d->EnsureCpuBuf() || !d->CpuBuf().ensureWritable()) return D3DERR_OUTOFVIDEOMEMORY;
	RECT client{0, 0, static_cast<LONG>(d->Desc().Width), static_cast<LONG>(d->Desc().Height)};
	if (m_hwnd && (d->Desc().Width != m_mainColor->Desc().Width || d->Desc().Height != m_mainColor->Desc().Height)) {
		RECT cr{};
		POINT pt{};
		MONITORINFO mi{sizeof(mi)};
		if (GetClientRect(m_hwnd, &cr) && cr.right > 0 && cr.bottom > 0 && ClientToScreen(m_hwnd, &pt) &&
		    GetMonitorInfoA(MonitorFromWindow(m_hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
			OffsetRect(&cr, pt.x - mi.rcMonitor.left, pt.y - mi.rcMonitor.top);
			client = cr;
		}
	}
	auto view = [](D11Surface9 *s) {
		return FrontBufferView{s->CpuBuf().data(), s->CpuBuf().size(), s->Desc().Width, s->Desc().Height,
		                       static_cast<uint32_t>(s->CpuPitch())};
	};
	if (!CopyFrontBuffer(view(m_mainColor), view(d), client)) return E_FAIL;
	d->ClearGpuWritten();
	return D3D_OK;
}

ID3D11Texture2D *D3D11Presenter::ResolveMainReadbackTex(ID3D11Texture2D *fallbackTex, uint32_t w, uint32_t h) const
{
	if (ID3D11Texture2D *res = m_exec.LastResolvedMainTex()) {
		D3D11_TEXTURE2D_DESC td{};
		res->GetDesc(&td);
		if (td.Width == w && td.Height == h) return res;
	}
	return fallbackTex;
}

bool D3D11Presenter::ReadbackFrontBufferToCpu(ID3D11Texture2D *mainColorTex, uint32_t subres, uint32_t w, uint32_t h,
                                              uint8_t *dst, uint32_t dstPitch, ReadbackTimes *times)
{
	if (!mainColorTex || !dst || w == 0 || h == 0 || IsDeviceRemoved()) return false;
	struct FbCtx {
		D3D11Presenter  *self;
		ID3D11Texture2D *mainTex;
		uint32_t         subres, w, h, dstPitch;
		uint8_t         *dst;
		ReadbackTimes   *times;
		bool             ok;
	} ctx{ this, mainColorTex, subres, w, h, dstPitch, dst, times, false };

	RunSyncOnRenderThread([](void *u, ID3D11Device *dev, ID3D11DeviceContext *dctx) {
		auto *c = static_cast<FbCtx *>(u);
		auto *self = c->self;
		if (self->IsDeviceRemoved()) return;
		ID3D11Texture2D *srcTex = c->mainTex;
		uint32_t srcSub = c->subres;
		if (self->m_lastPresentDirectBb) {
			if (self->m_replaySlot >= 0 && self->m_replayMainRtv) {
				self->m_exec.Execute(self->m_cmdBufs[self->m_replaySlot], true, nullptr,
				                     self->m_replayMainRtv, nullptr, nullptr, 1.0f, false, 1.0f, 0.0f);
				if (self->CheckExecutorDeviceLoss()) return;
				srcTex = self->ResolveMainReadbackTex(c->mainTex, c->w, c->h);
				if (srcTex != c->mainTex) srcSub = 0u;
			} else if (self->m_bbTex && self->m_swapW == c->w && self->m_swapH == c->h) {
				srcTex = self->m_bbTex;
				srcSub = 0u;
			}
		} else {
			srcTex = self->ResolveMainReadbackTex(c->mainTex, c->w, c->h);
			if (srcTex != c->mainTex) srcSub = 0u;
		}
		c->ok = self->ExecuteReadbackNow(dev, dctx, srcTex, srcSub, c->w, c->h, c->dst, c->dstPitch, c->times);
	}, &ctx, true);
	return ctx.ok;
}

bool ProxyD3D11Device9::ReadbackBufferToCpu(ID3D11Buffer *buf, uint32_t size, const uint64_t *pMainCmdWriteFrame,
                                            std::vector<uint8_t> &outCpu, ReadbackKind kind)
{
	outCpu.resize(size, 0u);
	if (!buf || size == 0u) return false;
	ApiLockGuard lock(&m_apiLock);
	const bool isSim = (__readfsdword(0x24u) == m_simThreadId);
	if (isSim) {
		DrainAsyncUploads();
		if (m_savedMainCmd || m_offscreenDirty) AbortOffscreenIsoToMain();
	}
	Diag().readbackCnt.fetch_add(1u, std::memory_order_relaxed);

	LARGE_INTEGER start{};
	ReadbackTimes times{};
	const bool capture = IsDebugSessionActive();
	if (capture)
		DebugSessionRecordReadback(kind == ReadbackKind::Vertex ? "VertexBuffer" : "IndexBuffer", size, 1, 0, 0);
	const bool timed = isSim && QueryPerformanceCounter(&start);
	struct BufRbCtx {
		D3D11Presenter *pres;
		ID3D11Buffer   *src;
		uint32_t        size;
		uint8_t        *dst;
		bool            ok;
		ReadbackTimes  *times;
	} rctx{ &m_presenter, buf, size, outCpu.data(), false, timed ? &times : nullptr };

	auto doCopy = [](void *u, ID3D11Device *dev, ID3D11DeviceContext *dctx) {
		auto *c = static_cast<BufRbCtx *>(u);
		if (!c || !c->pres) return;
		c->ok = c->pres->ExecuteBufReadbackNow(dev, dctx, c->src, c->size, c->dst, c->times);
	};

	const uint64_t curFrame = m_frameId.load(std::memory_order_relaxed);
	const uint64_t writeFrm = pMainCmdWriteFrame ? *pMainCmdWriteFrame : curFrame;
	const bool needFlush = isSim && !m_savedMainCmd && (writeFrm == curFrame) &&
	                       m_curCmd && m_curCmd->CmdBytes() > 0u && m_curSlot >= 0;
	if (needFlush && m_presenter.CanSubmitSync()) {
		const bool canPreserve = !m_mainColorDirtyThisFrame && !m_emittedRetainedThisFrame;
		SyncHeldDeviceRefs();
		m_presenter.BeginSubmitSlotWithSync(
			m_curSlot, m_mainColor ? m_mainColor->Rtv() : nullptr, &m_deferQueue,
			curFrame, canPreserve, doCopy, &rctx);
		m_curCmd = &m_presenter.AcquireWriteSlot(m_curSlot);
		EmitTargets();
		ReplayAllStateToCmd();
		if (!canPreserve) m_replayBlocks.current |= ReplayBlockTrace::Buffer;
		m_presenter.WaitSyncDone();
	} else {
		m_presenter.RunSyncOnRenderThread(doCopy, &rctx, true);
	}
	LARGE_INTEGER finish{};
	if (timed && QueryPerformanceCounter(&finish))
		m_dbgReads.Record(curFrame, start.QuadPart, finish.QuadPart, times, kind, rctx.ok);
	return rctx.ok;
}

bool ProxyD3D11Device9::TryRenameTexForMidFrameOverwrite(D11Surface9 *owner, ID3D11Texture2D *&tex, uint32_t subres,
                                                         uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
	ApiLockGuard lock(&m_apiLock);
	if (!owner || !owner->OwnerTex() || !m_curCmd || m_savedMainCmd || subres != 0u) return false;
	D11Texture9 *const t = owner->OwnerTex();
	if (t->D3DTex() != tex || !t->IsPoolable() || t->IsDepth() || t->ValidMipCount() != 1u ||
	    (t->Usage() & D3DUSAGE_RENDERTARGET) != 0u || owner->Rtv() != nullptr || owner->Dsv() != nullptr)
		return false;
	ID3D11Device *const d3dDev = m_presenter.Device();
	if (!d3dDev) return false;
	const Tex2DPoolKey pk{ t->Width(), t->Height(), t->Levels(), t->DxgiTexFmt(), t->DxgiSrvFmt(),
	                       t->BindFlags(), t->MiscFlags(), t->HasSrvMip0() };
	ID3D11Texture2D *newTex = nullptr;
	ID3D11ShaderResourceView *newSrv = nullptr, *newSrvMip0 = nullptr;
	if (!AcquirePooledTex(pk, newTex, newSrv, newSrvMip0)) {
		D3D11_TEXTURE2D_DESC td{};
		td.Width = pk.w; td.Height = pk.h; td.MipLevels = pk.mips; td.ArraySize = 1u; td.Format = pk.texFmt;
		td.SampleDesc = { 1u, 0u }; td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = pk.bindFlags; td.MiscFlags = pk.miscFlags;
		if (FAILED(d3dDev->CreateTexture2D(&td, nullptr, &newTex)) || !newTex) return false;
		D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
		sd.Format = pk.srvFmt; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = pk.mips;
		if (FAILED(d3dDev->CreateShaderResourceView(newTex, &sd, &newSrv)) || !newSrv) { newTex->Release(); return false; }
		if (pk.hasMip0) {
			sd.Texture2D.MipLevels = 1u;
			if (FAILED(d3dDev->CreateShaderResourceView(newTex, &sd, &newSrvMip0)) || !newSrvMip0) {
				newSrv->Release(); newTex->Release(); return false;
			}
		}
	}
	ID3D11Texture2D *oldTex = nullptr;
	ID3D11ShaderResourceView *oldSrv = nullptr, *oldSrvMip0 = nullptr;
	// The initial upload can still target the old backing when LockRect detached its CPU bytes.
	if (owner->HasInflightUploads()) m_presenter.Drain();
	t->SwapBacking(newTex, newSrv, newSrvMip0, oldTex, oldSrv, oldSrvMip0);
	auto relUnk = [](void *p) { static_cast<IUnknown *>(p)->Release(); };
	auto &cmd = Cmd();
	if (oldTex)     { oldTex->AddRef();     cmd.RetainCustom(oldTex, relUnk); }
	if (oldSrv)     { oldSrv->AddRef();     cmd.RetainCustom(oldSrv, relUnk); }
	if (oldSrvMip0) { oldSrvMip0->AddRef(); cmd.RetainCustom(oldSrvMip0, relUnk); }
	if (!(x == 0u && y == 0u && w == owner->Desc().Width && h == owner->Desc().Height) && oldTex) {
		CmdStretchRect sr{};
		sr.srcTex = oldTex; sr.srcSrv = oldSrv; sr.srcSubres = 0u; sr.srcW = pk.w; sr.srcH = pk.h;
		sr.dstTex = newTex; sr.dstSubres = 0u; sr.dstW = pk.w; sr.dstH = pk.h;
		sr.preserveForUpload = 1u;
		cmd.Emit(CmdOp::StretchRect, sr);
	}
	RecyclePooledTex(pk, oldTex, oldSrv, oldSrvMip0);
	t->m_noArrayPool = true;
	t->m_lastRetainFrame = 0u;
	ID3D11ShaderResourceView *const curSrv = t->Srv();
	for (uint32_t s = 0u; s < kSamplerCount; ++s) {
		if (m_tex[s] == t) cmd.Emit(CmdOp::SetTexture, CmdSetTexture{ s, curSrv, newTex, 0u });
	}
	tex = newTex;
	return true;
}

void D11Surface9::ResetDeviceViews(ID3D11Texture2D *newTex, ID3D11RenderTargetView *newRtv,
                                   ID3D11DepthStencilView *newDsv, ID3D11ShaderResourceView *newSrv)
{
	if (newTex) newTex->AddRef();
	if (newRtv) newRtv->AddRef();
	if (newDsv) newDsv->AddRef();
	if (newSrv) newSrv->AddRef();
	if (m_tex)   m_tex->Release();
	if (m_rtv)   m_rtv->Release();
	if (m_dsv)   m_dsv->Release();
	if (m_roDsv) { m_roDsv->Release(); m_roDsv = nullptr; }
	if (m_srv)   m_srv->Release();
	m_tex = newTex; m_rtv = newRtv; m_dsv = newDsv; m_srv = newSrv;
	if (!newTex) {
		if (m_shadowDeviceGen != 0u && m_dev) m_dev->UnregisterLiveShadowSurf(this);
		m_pooledShadow = false;
		m_shadowDeviceGen = 0u;
	} else if (m_dsv && m_srv && m_dev) {
		m_roDsv = m_dev->CreateLevelDsv(m_tex, m_desc.Format, m_subresource, true);
	}
	m_gpuWritten = false;
}

bool D11Surface9::RebuildForNewDevice(ID3D11Device *dev)
{
	ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
	m_sampleCount = 1u;
	if (!dev || !m_dev) return false;
	const bool isRt = (m_desc.Usage & D3DUSAGE_RENDERTARGET) != 0u;
	const bool isDs = (m_desc.Usage & D3DUSAGE_DEPTHSTENCIL) != 0u;
	if (!isRt && !isDs) return false;
	const UINT w = (std::max)(1u, m_desc.Width), h = (std::max)(1u, m_desc.Height);
	const FormatInfo fi = GetFormatInfo(m_desc.Format, isRt, w, h);
	const DXGI_FORMAT texFmt = isDs ? (fi.isDepth ? fi.texFmt : DXGI_FORMAT_R32G8X24_TYPELESS) : fi.texFmt;
	const UINT msaaCount = m_dev->ResolveMsaaSampleCount(m_desc.MultiSampleType, m_desc.MultiSampleQuality, texFmt);
	const bool isMsaa = (msaaCount > 1u);
	D3D11_TEXTURE2D_DESC td{ w, h, 1u, 1u, texFmt, { msaaCount, 0u }, D3D11_USAGE_DEFAULT,
	                         isDs ? static_cast<UINT>(D3D11_BIND_DEPTH_STENCIL)
	                              : static_cast<UINT>(D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE), 0u, 0u };
	ID3D11Texture2D *tex = nullptr;
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &tex)) || !tex) return false;
	if (isDs) {
		D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
		dsvd.Format = fi.isDepth ? fi.dsvFmt : DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
		dsvd.ViewDimension = isMsaa ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
		ID3D11DepthStencilView *dsv = nullptr;
		if (FAILED(dev->CreateDepthStencilView(tex, &dsvd, &dsv)) || !dsv) { tex->Release(); return false; }
		ResetDeviceViews(tex, nullptr, dsv, nullptr);
		m_sampleCount = msaaCount;
		dsv->Release(); tex->Release();
		return true;
	}
	D3D11_RENDER_TARGET_VIEW_DESC rtvd{};
	rtvd.Format = (fi.rtvFmt != DXGI_FORMAT_UNKNOWN) ? fi.rtvFmt : fi.texFmt;
	rtvd.ViewDimension = isMsaa ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
	D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
	srvd.Format = fi.srvFmt;
	srvd.ViewDimension = isMsaa ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
	if (!isMsaa) srvd.Texture2D.MipLevels = 1u;
	ID3D11RenderTargetView *rtv = nullptr;
	ID3D11ShaderResourceView *srv = nullptr;
	if (FAILED(dev->CreateRenderTargetView(tex, &rtvd, &rtv)) || !rtv ||
	    FAILED(dev->CreateShaderResourceView(tex, &srvd, &srv)) || !srv) {
		if (srv) srv->Release();
		if (rtv) rtv->Release();
		tex->Release();
		return false;
	}
	ResetDeviceViews(tex, rtv, nullptr, srv);
	m_sampleCount = msaaCount;
	srv->Release(); rtv->Release(); tex->Release();
	return true;
}

} // namespace mc::gfx
