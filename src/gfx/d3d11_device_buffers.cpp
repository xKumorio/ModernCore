// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Buffer creation lives apart from texture/surface creation: d3d11_device_res.cpp sits on the 1500-line
// check_pipeline limit, and these two entry points share nothing with the texture paths but a prologue.
#include "d3d11_device9.h"
#include "d3d9_index_format.h"
#include "d3d9_buffer_size.h"
#include "../core/debug_diag.h"
#include "../core/full_log.h"
#include "../core/log.h"

namespace mc::gfx {

// D3D11 wants a 16-byte multiple. For len >= 0xFFFFFFF1 the rounding wrapped: ByteWidth became 0 (or 8) and the
// object still claimed "len" bytes, so the CPU fallback below reserved the full length of a buffer that could
// never be created. D3D9 answers D3DERR_OUTOFVIDEOMEMORY for a length it cannot represent.
static HRESULT AlignBufferLength(const char *what, UINT len, UINT &aligned)
{
	if (mc::gfx::AlignUp16Fits(len, aligned)) return D3D_OK;
	if (ShouldLogAnomaly(Diag().texCreateFail, 64u))
		LogWarn("%s refused: len=%u does not fit the 16-byte alignment", what, len);
	return D3DERR_OUTOFVIDEOMEMORY;
}

HRESULT STDMETHODCALLTYPE ProxyD3D11Device9::CreateVertexBuffer(UINT len, DWORD usage, DWORD fvf,
                                                                D3DPOOL pool, IDirect3DVertexBuffer9 **pp, HANDLE *pShared)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = nullptr;
	if (pShared && !*pShared) return D3DERR_INVALIDCALL;
	ID3D11Device *dev = m_presenter.Device();
	if (!dev && !m_presenter.IsDeviceRemoved()) return D3DERR_DEVICELOST;

	if (len == 0) len = 64u;
	UINT aligned = 0;
	if (const HRESULT lenHr = AlignBufferLength("CreateVertexBuffer", len, aligned); FAILED(lenHr)) return lenHr;
	const bool isDyn = (usage & D3DUSAGE_DYNAMIC) != 0;
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth      = aligned;
	bd.Usage          = isDyn ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	bd.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
	bd.CPUAccessFlags = isDyn ? D3D11_CPU_ACCESS_WRITE : 0u;

	auto &loss = m_presenter.TextureLoss();
	ID3D11Buffer *buf = nullptr;
	if (dev && !m_presenter.IsDeviceRemoved()) {
		const HRESULT hr = dev->CreateBuffer(&bd, nullptr, &buf);
		if (FullLogOn()) FullLog("VB_CREATE bytes=%u usage=0x%X pool=%u hr=0x%08X", len, static_cast<unsigned>(usage), static_cast<unsigned>(pool), static_cast<unsigned>(hr));
		if (FAILED(hr) || !buf) {
			if (!loss.Observe(dev, hr) && hr != E_OUTOFMEMORY)
				return D3DERR_OUTOFVIDEOMEMORY;
			buf = nullptr;
		}
	}
	if (!buf) {
		// Real D3D9 permits creating/locking buffers while lost (e.g. RenderWare __rpD3D9SkinGeometryReinstance
		// dereferences the locked VB without null checks). Keep a CPU-backed buffer and materialize it on Reset().
		*pp = new D11VertexBuffer9(this, nullptr, len, usage, fvf, pool);
		return D3D_OK;
	}

	*pp = new D11VertexBuffer9(this, buf, len, usage, fvf, pool);
	buf->Release();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyD3D11Device9::CreateIndexBuffer(UINT len, DWORD usage, D3DFORMAT fmt,
                                                               D3DPOOL pool, IDirect3DIndexBuffer9 **pp, HANDLE *pShared)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = nullptr;
	// Only INDEX16/INDEX32 exist; DxgiFormat() maps everything else to R16_UINT, so a bogus format
	// silently became a 16-bit buffer that GetDesc() still reported verbatim.
	if (!IsD3D9IndexFormat(static_cast<uint32_t>(fmt))) return D3DERR_INVALIDCALL;
	if (pShared && !*pShared) return D3DERR_INVALIDCALL;
	ID3D11Device *dev = m_presenter.Device();
	if (!dev && !m_presenter.IsDeviceRemoved()) return D3DERR_DEVICELOST;

	if (len == 0) len = 64u;
	UINT aligned = 0;
	if (const HRESULT lenHr = AlignBufferLength("CreateIndexBuffer", len, aligned); FAILED(lenHr)) return lenHr;
	const bool isDyn = (usage & D3DUSAGE_DYNAMIC) != 0;
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth      = aligned;
	bd.Usage          = isDyn ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	bd.BindFlags      = D3D11_BIND_INDEX_BUFFER;
	bd.CPUAccessFlags = isDyn ? D3D11_CPU_ACCESS_WRITE : 0u;

	auto &loss = m_presenter.TextureLoss();
	ID3D11Buffer *buf = nullptr;
	if (dev && !m_presenter.IsDeviceRemoved()) {
		const HRESULT hr = dev->CreateBuffer(&bd, nullptr, &buf);
		if (FullLogOn()) FullLog("IB_CREATE bytes=%u usage=0x%X pool=%u hr=0x%08X", len, static_cast<unsigned>(usage), static_cast<unsigned>(pool), static_cast<unsigned>(hr));
		if (FAILED(hr) || !buf) {
			if (!loss.Observe(dev, hr) && hr != E_OUTOFMEMORY)
				return D3DERR_OUTOFVIDEOMEMORY;
			buf = nullptr;
		}
	}
	if (!buf) {
		*pp = new D11IndexBuffer9(this, nullptr, len, usage, fmt, pool);
		return D3D_OK;
	}

	*pp = new D11IndexBuffer9(this, buf, len, usage, fmt, pool);
	buf->Release();
	return D3D_OK;
}

} // namespace mc::gfx
