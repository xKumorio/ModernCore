// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_resources.h"
#include "d3d11_device9.h"
#include "d3d11_formats.h"
#include "device_loss_policy.h"
#include "xrgb_pixels.h"
#include "surface_dc.h"
#include "../core/debug_diag.h"
#include "../core/log.h"
#include "../core/debug_activity.h"
#include "../core/debug_session.h"
#include "../core/sentinel.h"
#include <intrin.h>

#include <algorithm>
#include <atomic>
#include <string.h>

namespace mc::gfx {

namespace {
std::atomic<uint64_t> g_nextTexUniqueId{ 1ull };
} // namespace

// -----------------------------------------------------------------------------
// D11Texture9
// -----------------------------------------------------------------------------

const void *D11Texture9::s_vtbl = nullptr;

D11Texture9::D11Texture9(ProxyD3D11Device9 *dev, ID3D11Texture2D *tex, ID3D11ShaderResourceView *srv,
                         UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, bool needsCpuConv,
                         ID3D11ShaderResourceView *srvMip0, bool autoGenMips, bool canGenMips)
	: m_dev(dev), m_tex(tex), m_srv(srv), m_srvMip0(srvMip0), m_w(w), m_h(h), m_levels(levels),
	  m_usage(usage), m_fmt(fmt), m_pool(pool), m_autoGenMips(autoGenMips), m_canGenMips(canGenMips),
	  m_uniqueId(g_nextTexUniqueId.fetch_add(1ull, std::memory_order_relaxed))
{
	if (!s_vtbl) s_vtbl = *reinterpret_cast<const void * const *>(this);
	UpdateValidMipCount();
	if (m_dev) { m_dev->AddRef(); m_dev->RegisterLiveTexture(this); }
	if (m_tex) m_tex->AddRef();
	if (m_srv) m_srv->AddRef();
	if (m_srvMip0) m_srvMip0->AddRef();

	m_isDepth = ((usage & D3DUSAGE_DEPTHSTENCIL) != 0) || GetFormatInfo(fmt, false).isDepth;
	m_surfs.resize(levels, nullptr);
	for (UINT lvl = 0; lvl < levels; ++lvl) {
		D3DSURFACE_DESC sd{};
		sd.Format = fmt;
		sd.Type   = D3DRTYPE_SURFACE;
		sd.Usage  = usage;
		sd.Pool   = pool;
		sd.Width  = (std::max)(1u, w >> lvl);
		sd.Height = (std::max)(1u, h >> lvl);

		ID3D11RenderTargetView *rtv = nullptr;
		ID3D11DepthStencilView *dsv = nullptr;
		if ((usage & D3DUSAGE_RENDERTARGET) && m_dev && m_tex)
			rtv = m_dev->CreateLevelRtv(m_tex, fmt, lvl);
		else if (m_isDepth && m_dev && m_tex)
			dsv = m_dev->CreateLevelDsv(m_tex, fmt, lvl, false);

		auto *s = new D11Surface9(m_dev, static_cast<IDirect3DTexture9 *>(this), m_tex,
		                          rtv, dsv, m_srv, lvl, sd, needsCpuConv);
		s->SetOwnerTex(this);
		if (rtv) rtv->Release();
		if (dsv) dsv->Release();
		m_surfs[lvl] = s;
	}
}

void D11Texture9::DropWorldMips(bool immediate)
{
	if (!m_worldMips.srv) return;
	s_worldMipBytes.fetch_sub(WorldMipBytes(), std::memory_order_relaxed);
	if (!immediate && m_dev) m_dev->DeferRelease(m_worldMips.srv); else m_worldMips.srv->Release();
	m_worldMips = {};
}

D11Texture9::~D11Texture9()
{
	DropWorldMips();
	delete m_privData;
	m_privData = nullptr;
	for (D11Surface9 *s : m_surfs)
		delete s;
	m_surfs.clear();
	if (m_dev) {
		m_dev->UnregisterLiveTexture(this);
		m_dev->RecordRetainedEvictTex(m_uniqueId);
		if (m_poolable && m_tex && m_srv) {
			ProxyD3D11Device9::Tex2DPoolKey pk{ m_w, m_h, m_levels, m_dxgiTexFmt, m_dxgiSrvFmt,
			                                    m_bindFlags, m_miscFlags, m_srvMip0 != nullptr };
			m_dev->RecyclePooledTex(pk, m_tex, m_srv, m_srvMip0);
			m_tex = nullptr; m_srv = nullptr; m_srvMip0 = nullptr;
		} else {
			m_dev->DeferRelease(m_srvMip0);
			m_dev->DeferRelease(m_srv);
			m_dev->DeferRelease(m_tex);
		}
		m_dev->Release();
	} else {
		if (m_srvMip0) m_srvMip0->Release();
		if (m_srv) m_srv->Release();
		if (m_tex) m_tex->Release();
	}
}

HRESULT STDMETHODCALLTYPE D11Texture9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource9 ||
	    riid == IID_IDirect3DBaseTexture9 || riid == IID_IDirect3DTexture9) {
		*ppv = static_cast<IDirect3DTexture9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11Texture9::AddRef() { return m_refs.AddRefPublic(); }
ULONG STDMETHODCALLTYPE D11Texture9::Release()
{
	bool del = false;
	const ULONG r = m_refs.ReleasePublic(del);
	if (del) delete this;
	return r;
}
void D11Texture9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11Texture9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11Texture9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

void D11Texture9::GenerateMipSubLevels()
{
	if (m_dev && m_srv && m_autoGenMips) {
		m_dev->RecordGenerateMips(this, m_srv);
		MarkAllMipsUploaded();
	}
}

HRESULT STDMETHODCALLTYPE D11Texture9::GetLevelDesc(UINT Level, D3DSURFACE_DESC *pDesc)
{
	if (Level >= m_surfs.size() || !pDesc) return D3DERR_INVALIDCALL;
	return m_surfs[Level]->GetDesc(pDesc);
}

HRESULT STDMETHODCALLTYPE D11Texture9::GetSurfaceLevel(UINT Level, IDirect3DSurface9 **pp)
{
	if (Level >= m_surfs.size() || !pp) return D3DERR_INVALIDCALL;
	*pp = m_surfs[Level];
	m_surfs[Level]->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11Texture9::LockRect(UINT Level, D3DLOCKED_RECT *pLockedRect, CONST RECT *pRect, DWORD Flags)
{
	if (Level >= m_surfs.size()) return D3DERR_INVALIDCALL;
	return m_surfs[Level]->LockRect(pLockedRect, pRect, Flags);
}

HRESULT STDMETHODCALLTYPE D11Texture9::UnlockRect(UINT Level)
{
	if (Level >= m_surfs.size()) return D3DERR_INVALIDCALL;
	return m_surfs[Level]->UnlockRect();
}

static bool RestoreFromCpu(ID3D11DeviceContext *ctx, ID3D11Texture2D *tex, UINT sub, D11Surface9 &s,
                           const FormatInfo &fi, std::vector<uint8_t> &convTmp)
{
	RawByteBuf saved;
	const uint8_t *src = s.CpuBuf().data();
	if (s.CpuBuf().empty()) {
		const uint32_t savedBytes = TextureBackupSize(s.Backup());
		if (!savedBytes || !saved.allocate(savedBytes, false) ||
		    !LoadTextureBackup(s.Backup(), saved.data(), saved.size())) return false;
		src = saved.data();
	}
	UINT pitch = static_cast<UINT>(s.CpuPitch());
	if (!fi.isBlockCompressed && s.NeedsCpuConv()) {
		const UINT w = s.Desc().Width, h = s.Desc().Height;
		const uint64_t rowBytes = static_cast<uint64_t>(w) * UploadTexelBytes(s.Desc().Format);
		const uint64_t need = rowBytes * h;
		// The CPU mirror and this conversion copy exist at the same time; use 64-bit arithmetic and nothrow
		// allocation so neither 32-bit VA wrap nor address-space fragmentation can terminate under /EHs-c-.
		const uint64_t freeVaBytes = static_cast<uint64_t>(SentinelQueryFreeVaMB()) << 20;
		if (need == 0u || need > SIZE_MAX || (freeVaBytes > 0u && need > freeVaBytes / 2u)) {
			if (ShouldLogAnomaly(Diag().texCreateFail, 256u))
				LogWarn("upload of %ux%u fmt=0x%X needs a %llu MB conversion copy with %llu MB of address space left, refusing",
				        w, h, static_cast<unsigned>(s.Desc().Format),
				        static_cast<unsigned long long>(need >> 20), static_cast<unsigned long long>(freeVaBytes >> 20));
			return false;
		}
		if (need <= convTmp.capacity()) {
			convTmp.resize(static_cast<size_t>(need));
			ConvertForUpload(s.Desc().Format, src, s.CpuPitch(), convTmp.data(), static_cast<int>(rowBytes), w, h);
			src = convTmp.data();
		} else {
			RawByteBuf convBuf;
			if (!convBuf.allocate(static_cast<size_t>(need), false)) return false;
			ConvertForUpload(s.Desc().Format, src, s.CpuPitch(), convBuf.data(), static_cast<int>(rowBytes), w, h);
			ctx->UpdateSubresource(tex, sub, nullptr, convBuf.data(), static_cast<UINT>(rowBytes), 0u);
			return true;
		}
		pitch = static_cast<UINT>(rowBytes);
	}
	ctx->UpdateSubresource(tex, sub, nullptr, src, pitch, 0u);
	return true;
}

static bool HadPixels(const std::vector<D11Surface9 *> &surfs)
{
	return !surfs.empty() && surfs[0] && (surfs[0]->WasUploadedOnce() || surfs[0]->IsGpuWritten());
}

bool D11Texture9::RebuildForNewDevice(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	if (m_srvMip0) m_wantSrvMip0 = true;
	const bool hadSrvMip0 = m_wantSrvMip0;
	DropWorldMips(/*immediate=*/true);
	m_pixelsLost |= HadPixels(m_surfs);
	for (D11Surface9 *s : m_surfs)
		if (s) s->ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
	if (m_srvMip0) { m_srvMip0->Release(); m_srvMip0 = nullptr; }
	if (m_srv)     { m_srv->Release();     m_srv     = nullptr; }
	if (m_tex)     { m_tex->Release();     m_tex     = nullptr; }
	m_poolable = false;
	if (!dev) return false;
	DrainTextureBackupAsync();
	const bool isRT = (m_usage & D3DUSAGE_RENDERTARGET) != 0;
	const FormatInfo fi = GetFormatInfo(m_fmt, isRT, m_w, m_h);
	D3D11_TEXTURE2D_DESC td{};
	td.Width      = (std::max)(1u, m_w);
	td.Height     = (std::max)(1u, m_h);
	td.MipLevels  = (std::max)(1u, m_levels);
	td.ArraySize  = 1u;
	td.Format     = fi.texFmt;
	td.SampleDesc = { 1u, 0u };
	td.Usage      = D3D11_USAGE_DEFAULT;
	td.BindFlags  = D3D11_BIND_SHADER_RESOURCE;
	if (m_isDepth || fi.isDepth) td.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
	else if (isRT || m_canGenMips) td.BindFlags |= D3D11_BIND_RENDER_TARGET;
	if (m_canGenMips) td.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;

	ID3D11Texture2D *newTex = nullptr;
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &newTex)) || !newTex) {
		td.MiscFlags &= ~D3D11_RESOURCE_MISC_GENERATE_MIPS;
		if (!isRT && !m_isDepth && !fi.isDepth) td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(dev->CreateTexture2D(&td, nullptr, &newTex)) || !newTex) return false;
	}
	D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
	sd.Format = fi.srvFmt; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = td.MipLevels;
	ID3D11ShaderResourceView *newSrv = nullptr, *newSrvMip0 = nullptr;
	if (FAILED(dev->CreateShaderResourceView(newTex, &sd, &newSrv)) || !newSrv) {
		newTex->Release(); return false;
	}
	if (hadSrvMip0) {
		sd.Texture2D.MipLevels = 1u;
		dev->CreateShaderResourceView(newTex, &sd, &newSrvMip0);
	}
	if (ctx) {
		std::vector<uint8_t> convTmp;
		bool restoredBaseLevel = false;
		for (UINT lvl = 0; lvl < m_surfs.size(); ++lvl)
			if (m_surfs[lvl] && RestoreFromCpu(ctx, newTex, lvl, *m_surfs[lvl], fi, convTmp)) restoredBaseLevel |= lvl == 0u;
		if (restoredBaseLevel) m_pixelsLost = false;
		if (m_canGenMips && td.MipLevels > 1u && newSrv && restoredBaseLevel)
			ctx->GenerateMips(newSrv);
	}
	for (UINT lvl = 0; lvl < m_surfs.size(); ++lvl) {
		D11Surface9 *s = m_surfs[lvl];
		if (!s) continue;
		ID3D11RenderTargetView *rtv = (isRT && m_dev) ? m_dev->CreateLevelRtv(newTex, m_fmt, lvl) : nullptr;
		ID3D11DepthStencilView *dsv = (m_isDepth && m_dev) ? m_dev->CreateLevelDsv(newTex, m_fmt, lvl, false) : nullptr;
		s->ResetDeviceViews(newTex, rtv, dsv, newSrv);
		if (rtv) rtv->Release();
		if (dsv) dsv->Release();
	}
	m_tex = newTex; m_srv = newSrv; m_srvMip0 = newSrvMip0;
	++m_contentRev;
	return true;
}

// -----------------------------------------------------------------------------
// D11CubeTexture9
// -----------------------------------------------------------------------------

const void *D11CubeTexture9::s_vtbl = nullptr;

D11CubeTexture9::D11CubeTexture9(ProxyD3D11Device9 *dev, ID3D11Texture2D *tex, ID3D11ShaderResourceView *srv,
                                 UINT edge, UINT levels, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, bool needsCpuConv,
                                 bool autoGenMips)
	: m_dev(dev), m_tex(tex), m_srv(srv), m_edge(edge), m_levels(levels),
	  m_usage(usage), m_fmt(fmt), m_pool(pool), m_autoGenMips(autoGenMips),
	  m_uniqueId(g_nextTexUniqueId.fetch_add(1ull, std::memory_order_relaxed))
{
	if (!s_vtbl) s_vtbl = *reinterpret_cast<const void * const *>(this);
	if (m_dev) { m_dev->AddRef(); m_dev->RegisterLiveCube(this); }
	if (m_tex) m_tex->AddRef();
	if (m_srv) m_srv->AddRef();

	m_surfs.resize(6u * levels, nullptr);
	for (UINT face = 0; face < 6u; ++face) {
		for (UINT lvl = 0; lvl < levels; ++lvl) {
			D3DSURFACE_DESC sd{};
			sd.Format = fmt;
			sd.Type   = D3DRTYPE_SURFACE;
			sd.Usage  = usage;
			sd.Pool   = pool;
			sd.Width  = (std::max)(1u, edge >> lvl);
			sd.Height = (std::max)(1u, edge >> lvl);
			const UINT subres = face * levels + lvl;
			ID3D11RenderTargetView *rtv = nullptr;
			if ((usage & D3DUSAGE_RENDERTARGET) != 0 && m_dev && m_tex)
				rtv = m_dev->CreateLevelRtv(m_tex, fmt, subres);
			auto *s = new D11Surface9(m_dev, static_cast<IDirect3DCubeTexture9 *>(this), m_tex,
			                          rtv, nullptr, m_srv, subres, sd, needsCpuConv);
			if (rtv) rtv->Release();
			s->SetOwnerCube(this);
			m_surfs[subres] = s;
		}
	}
}

D11CubeTexture9::~D11CubeTexture9()
{
	delete m_privData;
	m_privData = nullptr;
	for (D11Surface9 *s : m_surfs) delete s;
	m_surfs.clear();
	if (m_dev) {
		m_dev->UnregisterLiveCube(this);
		m_dev->RecordRetainedEvictTex(m_uniqueId);
		m_dev->DeferRelease(m_srv);
		m_dev->DeferRelease(m_tex);
		m_dev->Release();
	}
}

HRESULT STDMETHODCALLTYPE D11CubeTexture9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource9 ||
	    riid == IID_IDirect3DBaseTexture9 || riid == IID_IDirect3DCubeTexture9) {
		*ppv = static_cast<IDirect3DCubeTexture9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11CubeTexture9::AddRef() { return m_refs.AddRefPublic(); }
ULONG STDMETHODCALLTYPE D11CubeTexture9::Release()
{
	bool del = false;
	const ULONG r = m_refs.ReleasePublic(del);
	if (del) delete this;
	return r;
}

bool D11CubeTexture9::RebuildForNewDevice(ID3D11Device *dev, ID3D11DeviceContext *ctx)
{
	m_pixelsLost |= HadPixels(m_surfs);
	for (D11Surface9 *s : m_surfs)
		if (s) s->ResetDeviceViews(nullptr, nullptr, nullptr, nullptr);
	if (m_srv) { m_srv->Release(); m_srv = nullptr; }
	if (m_tex) { m_tex->Release(); m_tex = nullptr; }
	if (!dev) return false;
	DrainTextureBackupAsync();
	const bool isRT = (m_usage & D3DUSAGE_RENDERTARGET) != 0;
	const FormatInfo fi = GetFormatInfo(m_fmt, isRT, m_edge, m_edge);
	D3D11_TEXTURE2D_DESC td{};
	td.Width      = (std::max)(1u, m_edge);
	td.Height     = (std::max)(1u, m_edge);
	td.MipLevels  = (std::max)(1u, m_levels);
	td.ArraySize  = 6u;
	td.Format     = fi.texFmt;
	td.SampleDesc = { 1u, 0u };
	td.Usage      = D3D11_USAGE_DEFAULT;
	td.BindFlags  = D3D11_BIND_SHADER_RESOURCE | ((isRT || m_autoGenMips) ? D3D11_BIND_RENDER_TARGET : 0u);
	td.MiscFlags  = D3D11_RESOURCE_MISC_TEXTURECUBE | (m_autoGenMips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0u);
	ID3D11Texture2D *newTex = nullptr;
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &newTex)) || !newTex) return false;
	D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
	sd.Format = fi.srvFmt; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE; sd.TextureCube.MipLevels = td.MipLevels;
	ID3D11ShaderResourceView *newSrv = nullptr;
	if (FAILED(dev->CreateShaderResourceView(newTex, &sd, &newSrv)) || !newSrv) {
		newTex->Release(); return false;
	}
	if (ctx) {
		std::vector<uint8_t> convTmp;
		bool restoredBaseLevel = false;
		for (UINT i = 0; i < m_surfs.size(); ++i) {
			auto *surface = m_surfs[i];
			if (!surface || !RestoreFromCpu(ctx, newTex, i, *surface, fi, convTmp)) continue;
			restoredBaseLevel |= i % td.MipLevels == 0u;
		}
		if (restoredBaseLevel) m_pixelsLost = false;
		if (m_autoGenMips && td.MipLevels > 1u && restoredBaseLevel)
			ctx->GenerateMips(newSrv);
	}
	for (UINT i = 0; i < m_surfs.size(); ++i) {
		D11Surface9 *s = m_surfs[i];
		if (!s) continue;
		ID3D11RenderTargetView *rtv = (isRT && m_dev) ? m_dev->CreateLevelRtv(newTex, m_fmt, i) : nullptr;
		s->ResetDeviceViews(newTex, rtv, nullptr, newSrv);
		if (rtv) rtv->Release();
	}
	m_tex = newTex; m_srv = newSrv;
	return true;
}
void D11CubeTexture9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11CubeTexture9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11CubeTexture9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

void D11CubeTexture9::GenerateMipSubLevels()
{
	if (m_dev && m_srv && m_autoGenMips)
		m_dev->RecordGenerateMips(this, m_srv);
}

HRESULT STDMETHODCALLTYPE D11CubeTexture9::GetLevelDesc(UINT Level, D3DSURFACE_DESC *pDesc)
{
	if (Level >= m_levels || !pDesc) return D3DERR_INVALIDCALL;
	return m_surfs[Level]->GetDesc(pDesc);
}

HRESULT STDMETHODCALLTYPE D11CubeTexture9::GetCubeMapSurface(D3DCUBEMAP_FACES Face, UINT Level, IDirect3DSurface9 **pp)
{
	D11Surface9 *s = pp ? AccessibleSurface(Face, Level) : nullptr;
	if (!s) return D3DERR_INVALIDCALL;
	*pp = s;
	s->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11CubeTexture9::LockRect(D3DCUBEMAP_FACES Face, UINT Level, D3DLOCKED_RECT *pLockedRect, CONST RECT *pRect, DWORD Flags)
{
	D11Surface9 *s = AccessibleSurface(Face, Level);
	return s ? s->LockRect(pLockedRect, pRect, Flags) : D3DERR_INVALIDCALL;
}

HRESULT STDMETHODCALLTYPE D11CubeTexture9::UnlockRect(D3DCUBEMAP_FACES Face, UINT Level)
{
	D11Surface9 *s = AccessibleSurface(Face, Level);
	return s ? s->UnlockRect() : D3DERR_INVALIDCALL;
}

} // namespace mc::gfx
