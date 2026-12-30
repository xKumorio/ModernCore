// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_resources.h"
#include "vertex_write.h"
#include "d3d11_cmd_stream.h"
#include "d3d11_device9.h"
#include "../core/debug_diag.h"
#include "../core/log.h"
#include "../core/sentinel.h"

#include <algorithm>
#include <string.h>

namespace mc::gfx {

namespace {

// A CPU-backed buffer mirror is as large as the caller asked for. #394 refuses only the lengths that would wrap
// the 16-byte alignment, so 0xE0000000 (3.5 GB) still passes today, and the first Lock grows m_cpuBuf that far:
// in a 32-bit process the growth cannot succeed, and the build has C++ exceptions disabled (/EHs-c-), so it
// terminates the process instead of returning the error both call sites already handle.
bool CpuMirrorFits(size_t bytes, const char *what)
{
	const uint64_t freeVa = static_cast<uint64_t>(SentinelQueryFreeVaMB()) << 20;
	if (freeVa == 0u || static_cast<uint64_t>(bytes) <= freeVa / 2u) return true;
	if (ShouldLogAnomaly(Diag().texCreateFail, 512u))
		LogWarn("%s: %zu MB CPU mirror with %llu MB of address space left, refusing", what, bytes >> 20,
		        static_cast<unsigned long long>(freeVa >> 20));
	return false;
}

} // namespace

// -----------------------------------------------------------------------------
// D11VertexBuffer9 & D11IndexBuffer9
// -----------------------------------------------------------------------------

const void *D11VertexBuffer9::s_vtbl = nullptr;
const void *D11IndexBuffer9::s_vtbl  = nullptr;

D11VertexBuffer9::D11VertexBuffer9(ProxyD3D11Device9 *dev, ID3D11Buffer *buf, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool)
	: m_dev(dev), m_buf(buf)
{
	if (!s_vtbl) s_vtbl = *reinterpret_cast<const void * const *>(this);
	m_desc.Format = D3DFMT_VERTEXDATA;
	m_desc.Type   = D3DRTYPE_VERTEXBUFFER;
	m_desc.Usage  = usage;
	m_desc.Pool   = pool;
	m_desc.Size   = len;
	m_desc.FVF    = fvf;
	if (m_dev) { m_dev->AddRef(); m_dev->RegisterLiveVb(this); }
	if (m_buf) m_buf->AddRef();
}

D11VertexBuffer9::~D11VertexBuffer9()
{
	FreeTextureBackup(m_backup);
	delete m_privData;
	m_privData = nullptr;
	if (m_dev) {
		m_dev->UnregisterLiveVb(this);
		m_dev->m_recentUploads.Take(m_uploadTicket, nullptr);
		m_dev->DeferRelease(m_buf);
		m_dev->Release();
	} else if (m_buf) {
		m_buf->Release();
	}
}

bool D11VertexBuffer9::RebuildForNewDevice(ID3D11Device *dev)
{
	if (!IsDynamic() && m_everUploaded) m_dataLost = true;
	if (m_buf) { m_buf->Release(); m_buf = nullptr; }
	m_gpuStart = m_gpuEnd = 0u;
	if (!dev || m_desc.Size == 0u) return false;
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth      = (m_desc.Size + 15u) & ~15u;
	bd.BindFlags      = D3D11_BIND_VERTEX_BUFFER;
	bd.Usage          = IsDynamic() ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	bd.CPUAccessFlags = IsDynamic() ? D3D11_CPU_ACCESS_WRITE : 0u;
	D3D11_SUBRESOURCE_DATA init{};
	std::vector<uint8_t> initBuf;
	const bool parked = m_dev && m_dev->m_recentUploads.Take(m_uploadTicket, &m_cpuBuf);
	const bool haveBackup = !IsDynamic() && m_backup.Valid() && TextureBackupSize(m_backup) == m_desc.Size;
	const bool preferBackup = haveBackup && (m_cpuBuf.size() < m_desc.Size || m_backupComplete);
	if (preferBackup) {
		initBuf.resize(bd.ByteWidth, 0u);
		if (LoadTextureBackup(m_backup, initBuf.data(), m_desc.Size)) init.pSysMem = initBuf.data();
	}
	if (!init.pSysMem && m_cpuBuf.size() >= m_desc.Size) {
		initBuf = m_cpuBuf;
		if (initBuf.size() < bd.ByteWidth) initBuf.resize(bd.ByteWidth, 0u);
		init.pSysMem = initBuf.data();
		if (!IsDynamic() && TextureBackupEnabled() && !m_backup.Valid())
			m_backupComplete = StoreTextureBackup(m_backup, m_cpuBuf.data(), m_desc.Size, TextureBackupKind::Buffer);
	}
	ID3D11Buffer *newBuf = nullptr;
	if (FAILED(dev->CreateBuffer(&bd, init.pSysMem ? &init : nullptr, &newBuf)) || !newBuf) return false;
	m_buf = newBuf;
	if (!IsDynamic() && init.pSysMem) { m_everUploaded = true; m_dataLost = false; }
	if (parked) {
		m_uploadTicket = m_dev->m_recentUploads.Store(m_cpuBuf);
		if (!m_uploadTicket) std::vector<uint8_t>().swap(m_cpuBuf);
	}
	m_cpuDirty = !m_cpuBuf.empty() && IsDynamic();
	return true;
}

HRESULT STDMETHODCALLTYPE D11VertexBuffer9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource9 || riid == IID_IDirect3DVertexBuffer9) {
		*ppv = static_cast<IDirect3DVertexBuffer9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11VertexBuffer9::AddRef() { return m_refs.AddRefPublic(); }
ULONG STDMETHODCALLTYPE D11VertexBuffer9::Release()
{
	bool del = false;
	const ULONG r = m_refs.ReleasePublic(del);
	if (del) delete this;
	return r;
}
void D11VertexBuffer9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11VertexBuffer9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11VertexBuffer9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

HRESULT ProxyD3D11Device9::RestoreStaticBuffer(uint64_t &ticket, bool preserve, ID3D11Buffer *buf, UINT size,
                                                const uint64_t *frame, std::vector<uint8_t> &data, ReadbackKind kind)
{
	if (m_recentUploads.Take(ticket, preserve ? &data : nullptr) || !preserve) return S_OK;
	// The GPU copy is stale until every queued write has been recorded.
	if (__readfsdword(0x24u) == m_simThreadId && !DrainAsyncUploads()) return E_OUTOFMEMORY;
	if (ReadbackBufferToCpu(buf, size, frame, data, kind)) return S_OK;
	// A failed readback leaves a resized vector. A subsequent lock must retry the transfer.
	std::vector<uint8_t>().swap(data);
	return E_FAIL;
}

HRESULT STDMETHODCALLTYPE D11VertexBuffer9::Lock(UINT Offset, UINT SizeToLock, void **ppbData, DWORD Flags)
{
	if (!ppbData || m_desc.Size == 0 || Offset >= m_desc.Size) return D3DERR_INVALIDCALL;
	const UINT span = (SizeToLock == 0 || SizeToLock > m_desc.Size - Offset)
		? (m_desc.Size - Offset) : SizeToLock;
	const UINT end = Offset + span;
	const bool overlaps = m_everUploaded && Offset < m_writtenHi && end > m_writtenLo;
	if (m_uploadTicket && (m_shadowLo || m_shadowHi != m_desc.Size)) {
		const bool covered = Offset >= m_shadowLo && end <= m_shadowHi;
		// An adjacent lock may extend into a previous, evicted mesh on the same page.
		const bool adjacent = !overlaps && !(Flags & D3DLOCK_READONLY) && (Offset == m_shadowHi || end == m_shadowLo);
		const bool reuse = !(Flags & D3DLOCK_DISCARD) && (covered || adjacent);
		if (m_dev->m_recentUploads.Take(m_uploadTicket, reuse ? &m_cpuBuf : nullptr) && reuse) {
			if (Offset < m_shadowLo) m_shadowLo = Offset;
			if (end > m_shadowHi) m_shadowHi = end;
		}
	}
	if (m_cpuBuf.size() < m_desc.Size) {
		if (!CpuMirrorFits(m_desc.Size, "vertex buffer lock")) { *ppbData = nullptr; return D3DERR_OUTOFVIDEOMEMORY; }
		// D3DUSAGE_WRITEONLY only forbids CPU reads; RenderWare still performs overlapping sparse-stride
		// attribute updates (e.g. _rxD3D9ReInstance prelight color writes without rewriting pos/UV, #339).
		// Zero-filling an overlapping non-DISCARD lock wipes untouched vertex positions/UVs to 0.
		const bool needPreserve = !IsDynamic() && m_dev && m_buf &&
		                          (((Flags & D3DLOCK_READONLY) != 0 && m_everUploaded) ||
		                           (overlaps && (Flags & D3DLOCK_DISCARD) == 0));
		if (m_uploadTicket || needPreserve) {
			bool restored = m_uploadTicket &&
			                m_dev->m_recentUploads.Take(m_uploadTicket, needPreserve ? &m_cpuBuf : nullptr);
			if (needPreserve && restored && m_cpuBuf.size() < m_desc.Size) {
				std::vector<uint8_t>().swap(m_cpuBuf);
				restored = false;
			}
			if (!restored && needPreserve && m_backupComplete && TextureBackupSize(m_backup) == m_desc.Size) {
				m_cpuBuf.resize(m_desc.Size);
				restored = LoadTextureBackup(m_backup, m_cpuBuf.data(), m_desc.Size);
				if (!restored) std::vector<uint8_t>().swap(m_cpuBuf);
			}
			if (!restored && needPreserve) {
				const HRESULT hr = m_dev->RestoreStaticBuffer(m_uploadTicket, needPreserve, m_buf, m_desc.Size,
				                                             &m_mainCmdWriteFrame, m_cpuBuf, ReadbackKind::Vertex);
				if (FAILED(hr)) {
					*ppbData = nullptr;
					return hr;
				}
			}
		}
		if (needPreserve) {
			m_keepCpuShadow = true;
		} else {
			m_cpuBuf.resize(m_desc.Size, 0);
			m_shadowLo = Offset;
			m_shadowHi = Offset + span;
		}
	}
	m_lockOff   = Offset;
	m_lockSize  = span;
	m_lockFlags = Flags;
	*ppbData    = m_cpuBuf.data() + Offset;
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11VertexBuffer9::Unlock()
{
	const UINT  lOff   = m_lockOff;
	const UINT  lSz    = m_lockSize;
	const DWORD lFlags = m_lockFlags;
	m_lockSize         = 0;
	if (!m_buf && !(lFlags & D3DLOCK_READONLY) && lSz > 0) {
		// CPU-backed buffer created during D3D11 device loss: keep m_cpuBuf until RebuildForNewDevice() uploads it.
		NotifyVertexWrite();
		if (IsDynamic()) {
			m_cpuDirty = true;
		} else {
			if (lOff < m_writtenLo) m_writtenLo = lOff;
			if (lOff + lSz > m_writtenHi) m_writtenHi = lOff + lSz;
		}
		return D3D_OK;
	}
	if ((lFlags & D3DLOCK_READONLY) || !m_dev || !m_buf || lSz == 0) {
		if (!IsDynamic() && !m_keepCpuShadow) {
			if ((lFlags & D3DLOCK_READONLY) && m_everUploaded && m_dev && lSz)
				m_uploadTicket = m_dev->m_recentUploads.Store(m_cpuBuf);
			if (!m_uploadTicket) std::vector<uint8_t>().swap(m_cpuBuf);
		}
		return D3D_OK;
	}
	NotifyVertexWrite();
	if (IsDynamic()) {
		m_cpuDirty = true;
		const bool isDisc = (lFlags & D3DLOCK_DISCARD) != 0;
		const UINT lEnd   = lOff + lSz;
		if (isDisc) {
			m_pendingDiscard = true;
			m_hasOverwrite   = false;
			m_gpuStart       = 0;
			m_gpuEnd         = 0;
		} else if (m_gpuEnd > m_gpuStart) {
			const UINT ovS = (std::max)(lOff, m_gpuStart);
			const UINT ovE = (std::min)(lEnd, m_gpuEnd);
			if (ovE > ovS) {
				if (!m_hasOverwrite) {
					m_overStart    = ovS;
					m_overEnd      = ovE;
					m_hasOverwrite = true;
				} else {
					if (ovS < m_overStart) m_overStart = ovS;
					if (ovE > m_overEnd)   m_overEnd   = ovE;
				}
			}
		}
	} else {
		if (!m_dev->RecordUploadBuffer(this, m_buf, lOff, m_cpuBuf.data() + lOff, lSz)) {
			if (!m_keepCpuShadow) std::vector<uint8_t>().swap(m_cpuBuf);
			return E_OUTOFMEMORY;
		}
		const bool firstUpload = !m_everUploaded;
		m_everUploaded = true;
		if (lOff < m_writtenLo) m_writtenLo = lOff;
		if (lOff + lSz > m_writtenHi) m_writtenHi = lOff + lSz;
		if (TextureBackupEnabled()) {
			if (m_backup.Valid() && TextureBackupSize(m_backup) == m_desc.Size) {
				if (!PatchTextureBackup(m_backup, m_desc.Size, lOff, m_cpuBuf.data() + lOff, lSz, TextureBackupKind::Buffer))
					m_backupComplete = false;
			} else if (m_cpuBuf.size() >= m_desc.Size) {
				const bool full = firstUpload || (lOff == 0u && lSz == m_desc.Size) ||
				                  (m_shadowLo == 0u && m_shadowHi >= m_desc.Size);
				m_backupComplete = StoreTextureBackup(m_backup, m_cpuBuf.data(), m_desc.Size, TextureBackupKind::Buffer) && full;
			}
		} else if (m_backup.Valid()) {
			FreeTextureBackup(m_backup);
			m_backupComplete = false;
		}
		if (!m_keepCpuShadow) {
			m_uploadTicket = m_dev->m_recentUploads.Store(m_cpuBuf);
			if (!m_uploadTicket) std::vector<uint8_t>().swap(m_cpuBuf);
		}
	}
	return D3D_OK;
}

void D11VertexBuffer9::FlushForDraw(FrameCmdBuffer &cmd, uint64_t fid, uint32_t needStart, uint32_t needEnd)
{
	if (!IsDynamic() || !m_buf || m_cpuBuf.empty())
		return;
	if (needEnd == 0 || needEnd > m_desc.Size)
		needEnd = m_desc.Size;
	if (needStart >= needEnd)
		needStart = 0;

	auto emitUpload = [&](uint32_t dstOff, uint32_t size, bool discard) -> bool {
		if (size == 0) return true;
		const uint32_t aOff = cmd.AllocArena(m_cpuBuf.data() + dstOff, size);
		if (aOff == FrameCmdBuffer::kInvalidArenaOff) return false;
		cmd.Retain(this);
		if (m_dev && !m_dev->IsOffscreenIsoActive()) m_mainCmdWriteFrame = fid;
		cmd.Emit(CmdOp::UploadBuffer, CmdUploadBuffer{ m_buf, dstOff, aOff, size, 1u, discard ? 1u : 0u });
		return true;
	};

	if (!m_cpuDirty && !m_pendingDiscard && !m_hasOverwrite &&
	    (!m_needsFrameStartUp || m_lastDiscardFrame == fid) &&
	    m_gpuEnd > m_gpuStart && needStart >= m_gpuStart && needEnd <= m_gpuEnd) {
		if (m_lastDiscardFrame != fid)
			m_preUploadDrawFrame = fid;
		return;
	}

	const bool overwriteHit = m_hasOverwrite && (needEnd > m_overStart) && (needStart < m_overEnd);
	if (m_pendingDiscard || m_lastDiscardFrame != fid || m_gpuEnd <= m_gpuStart || overwriteHit) {
		if (m_preUploadDrawFrame == fid)
			m_needsFrameStartUp = true;
		Diag().dynFullUploads.fetch_add(1u, std::memory_order_relaxed);
		if (emitUpload(needStart, needEnd - needStart, true)) {
			m_lastDiscardFrame = fid;
			m_pendingDiscard   = false;
			m_hasOverwrite     = false;
			m_cpuDirty         = false;
			m_gpuStart         = needStart;
			m_gpuEnd           = needEnd;
		}
		return;
	}

	if (needStart >= m_gpuStart && needEnd <= m_gpuEnd) {
		m_cpuDirty = false;
		return;
	}

	constexpr uint32_t kMaxGapFill = 4096u;
	if (needStart >= m_gpuEnd) {
		if (needStart - m_gpuEnd <= kMaxGapFill) {
			Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(m_gpuEnd, needEnd - m_gpuEnd, false)) {
				m_gpuEnd   = needEnd;
				m_cpuDirty = false;
			}
		} else {
			Diag().dynFullUploads.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(needStart, needEnd - needStart, true)) {
				m_hasOverwrite = false;
				m_cpuDirty     = false;
				m_gpuStart     = needStart;
				m_gpuEnd       = needEnd;
			}
		}
		return;
	}
	if (needEnd <= m_gpuStart) {
		if (m_gpuStart - needEnd <= kMaxGapFill) {
			Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(needStart, m_gpuStart - needStart, false)) {
				m_gpuStart = needStart;
				m_cpuDirty = false;
			}
		} else {
			Diag().dynFullUploads.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(needStart, needEnd - needStart, true)) {
				m_hasOverwrite = false;
				m_cpuDirty     = false;
				m_gpuStart     = needStart;
				m_gpuEnd       = needEnd;
			}
		}
		return;
	}

	if (needStart < m_gpuStart) {
		Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
		if (emitUpload(needStart, m_gpuStart - needStart, false))
			m_gpuStart = needStart;
	}
	if (needEnd > m_gpuEnd) {
		Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
		if (emitUpload(m_gpuEnd, needEnd - m_gpuEnd, false))
			m_gpuEnd = needEnd;
	}
	m_cpuDirty = false;
}

HRESULT STDMETHODCALLTYPE D11VertexBuffer9::GetDesc(D3DVERTEXBUFFER_DESC *pDesc)
{
	if (!pDesc) return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return D3D_OK;
}

D11IndexBuffer9::D11IndexBuffer9(ProxyD3D11Device9 *dev, ID3D11Buffer *buf, UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool)
	: m_dev(dev), m_buf(buf)
{
	if (!s_vtbl) s_vtbl = *reinterpret_cast<const void * const *>(this);
	m_desc.Format = fmt;
	m_desc.Type   = D3DRTYPE_INDEXBUFFER;
	m_desc.Usage  = usage;
	m_desc.Pool   = pool;
	m_desc.Size   = len;
	if (m_dev) { m_dev->AddRef(); m_dev->RegisterLiveIb(this); }
	if (m_buf) m_buf->AddRef();
}

D11IndexBuffer9::~D11IndexBuffer9()
{
	FreeTextureBackup(m_backup);
	delete m_privData;
	m_privData = nullptr;
	if (m_dev) {
		m_dev->UnregisterLiveIb(this);
		m_dev->m_recentUploads.Take(m_uploadTicket, nullptr);
		m_dev->DeferRelease(m_buf);
		m_dev->Release();
	} else if (m_buf) {
		m_buf->Release();
	}
}

HRESULT STDMETHODCALLTYPE D11IndexBuffer9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DResource9 || riid == IID_IDirect3DIndexBuffer9) {
		*ppv = static_cast<IDirect3DIndexBuffer9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11IndexBuffer9::AddRef() { return m_refs.AddRefPublic(); }
ULONG STDMETHODCALLTYPE D11IndexBuffer9::Release()
{
	bool del = false;
	const ULONG r = m_refs.ReleasePublic(del);
	if (del) delete this;
	return r;
}
void D11IndexBuffer9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11IndexBuffer9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11IndexBuffer9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11IndexBuffer9::Lock(UINT Offset, UINT SizeToLock, void **ppbData, DWORD Flags)
{
	if (!ppbData || m_desc.Size == 0 || Offset >= m_desc.Size) return D3DERR_INVALIDCALL;
	const UINT span = (SizeToLock == 0 || SizeToLock > m_desc.Size - Offset)
		? (m_desc.Size - Offset) : SizeToLock;
	if (m_cpuBuf.size() < m_desc.Size) {
		if (!CpuMirrorFits(m_desc.Size, "index buffer lock")) { *ppbData = nullptr; return D3DERR_OUTOFVIDEOMEMORY; }
		const bool overlaps = m_everUploaded && (Offset < m_writtenHi) && (Offset + span > m_writtenLo);
		const bool needPreserve = !IsDynamic() && m_dev && m_buf &&
		                          (((Flags & D3DLOCK_READONLY) != 0 && m_everUploaded) ||
		                           (overlaps && (Flags & D3DLOCK_DISCARD) == 0));
		if (m_uploadTicket || needPreserve) {
			bool restored = m_uploadTicket &&
			                m_dev->m_recentUploads.Take(m_uploadTicket, needPreserve ? &m_cpuBuf : nullptr);
			if (needPreserve && restored && m_cpuBuf.size() < m_desc.Size) {
				std::vector<uint8_t>().swap(m_cpuBuf);
				restored = false;
			}
			if (!restored && needPreserve && m_backupComplete && TextureBackupSize(m_backup) == m_desc.Size) {
				m_cpuBuf.resize(m_desc.Size);
				restored = LoadTextureBackup(m_backup, m_cpuBuf.data(), m_desc.Size);
				if (!restored) std::vector<uint8_t>().swap(m_cpuBuf);
			}
			if (!restored && needPreserve) {
				const HRESULT hr = m_dev->RestoreStaticBuffer(m_uploadTicket, needPreserve, m_buf, m_desc.Size,
				                                             &m_mainCmdWriteFrame, m_cpuBuf, ReadbackKind::Index);
				if (FAILED(hr)) {
					*ppbData = nullptr;
					return hr;
				}
			}
		}
		if (needPreserve) {
			m_keepCpuShadow = true;
		} else {
			m_cpuBuf.resize(m_desc.Size, 0);
		}
	}
	m_lockOff   = Offset;
	m_lockSize  = span;
	m_lockFlags = Flags;
	*ppbData    = m_cpuBuf.data() + Offset;
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11IndexBuffer9::Unlock()
{
	const UINT  lOff   = m_lockOff;
	const UINT  lSz    = m_lockSize;
	const DWORD lFlags = m_lockFlags;
	m_lockSize         = 0;
	if (!m_buf && !(lFlags & D3DLOCK_READONLY) && lSz > 0) {
		// CPU-backed index buffer created during D3D11 device loss: keep m_cpuBuf until RebuildForNewDevice().
		if (IsDynamic()) {
			m_cpuDirty = true;
		} else {
			if (lOff < m_writtenLo) m_writtenLo = lOff;
			if (lOff + lSz > m_writtenHi) m_writtenHi = lOff + lSz;
		}
		return D3D_OK;
	}
	if ((lFlags & D3DLOCK_READONLY) || !m_dev || !m_buf || lSz == 0) {
		if (!IsDynamic() && !m_keepCpuShadow && m_desc.Size > 128u * 1024u)
			std::vector<uint8_t>().swap(m_cpuBuf);
		return D3D_OK;
	}
	if (IsDynamic()) {
		m_cpuDirty = true;
		const bool isDisc = (lFlags & D3DLOCK_DISCARD) != 0;
		const UINT lEnd   = lOff + lSz;
		if (isDisc) {
			m_pendingDiscard = true;
			m_hasOverwrite   = false;
			m_gpuStart       = 0;
			m_gpuEnd         = 0;
		} else if (m_gpuEnd > m_gpuStart) {
			const UINT ovS = (std::max)(lOff, m_gpuStart);
			const UINT ovE = (std::min)(lEnd, m_gpuEnd);
			if (ovE > ovS) {
				if (!m_hasOverwrite) {
					m_overStart    = ovS;
					m_overEnd      = ovE;
					m_hasOverwrite = true;
				} else {
					if (ovS < m_overStart) m_overStart = ovS;
					if (ovE > m_overEnd)   m_overEnd   = ovE;
				}
			}
		}
	} else {
		if (!m_dev->RecordUploadBuffer(this, m_buf, lOff, m_cpuBuf.data() + lOff, lSz)) {
			if (!m_keepCpuShadow && m_desc.Size > 128u * 1024u) std::vector<uint8_t>().swap(m_cpuBuf);
			return E_OUTOFMEMORY;
		}
		const bool firstUpload = !m_everUploaded;
		m_everUploaded = true;
		if (lOff < m_writtenLo) m_writtenLo = lOff;
		if (lOff + lSz > m_writtenHi) m_writtenHi = lOff + lSz;
		if (TextureBackupEnabled() && m_desc.Size > 128u * 1024u) {
			if (m_backup.Valid() && TextureBackupSize(m_backup) == m_desc.Size) {
				if (!PatchTextureBackup(m_backup, m_desc.Size, lOff, m_cpuBuf.data() + lOff, lSz, TextureBackupKind::Buffer))
					m_backupComplete = false;
			} else if (m_cpuBuf.size() >= m_desc.Size) {
				const bool full = firstUpload || (lOff == 0u && lSz == m_desc.Size);
				m_backupComplete = StoreTextureBackup(m_backup, m_cpuBuf.data(), m_desc.Size, TextureBackupKind::Buffer) && full;
			}
		} else if (m_backup.Valid()) {
			FreeTextureBackup(m_backup);
			m_backupComplete = false;
		}
		// Retain small static IB shadow (<= 128 KB) so D3DPT_TRIANGLEFAN DrawIndexedPrimitive can expand indices.
		if (!m_keepCpuShadow && m_desc.Size > 128u * 1024u) {
			if (!lOff && lSz == m_desc.Size) m_uploadTicket = m_dev->m_recentUploads.Store(m_cpuBuf);
			if (!m_uploadTicket) std::vector<uint8_t>().swap(m_cpuBuf);
		}
	}
	return D3D_OK;
}

void D11IndexBuffer9::FlushForDraw(FrameCmdBuffer &cmd, uint64_t fid, uint32_t needStart, uint32_t needEnd)
{
	if (!IsDynamic() || !m_buf || m_cpuBuf.empty())
		return;
	if (needEnd == 0 || needEnd > m_desc.Size)
		needEnd = m_desc.Size;
	if (needStart >= needEnd)
		needStart = 0;

	auto emitUpload = [&](uint32_t dstOff, uint32_t size, bool discard) -> bool {
		if (size == 0) return true;
		const uint32_t aOff = cmd.AllocArena(m_cpuBuf.data() + dstOff, size);
		if (aOff == FrameCmdBuffer::kInvalidArenaOff) return false;
		cmd.Retain(this);
		if (m_dev && !m_dev->IsOffscreenIsoActive()) m_mainCmdWriteFrame = fid;
		cmd.Emit(CmdOp::UploadBuffer, CmdUploadBuffer{ m_buf, dstOff, aOff, size, 1u, discard ? 1u : 0u });
		return true;
	};

	if (!m_cpuDirty && !m_pendingDiscard && !m_hasOverwrite &&
	    (!m_needsFrameStartUp || m_lastDiscardFrame == fid) &&
	    m_gpuEnd > m_gpuStart && needStart >= m_gpuStart && needEnd <= m_gpuEnd) {
		if (m_lastDiscardFrame != fid)
			m_preUploadDrawFrame = fid;
		return;
	}

	const bool overwriteHit = m_hasOverwrite && (needEnd > m_overStart) && (needStart < m_overEnd);
	if (m_pendingDiscard || m_lastDiscardFrame != fid || m_gpuEnd <= m_gpuStart || overwriteHit) {
		if (m_preUploadDrawFrame == fid)
			m_needsFrameStartUp = true;
		Diag().dynFullUploads.fetch_add(1u, std::memory_order_relaxed);
		if (emitUpload(needStart, needEnd - needStart, true)) {
			m_lastDiscardFrame = fid;
			m_pendingDiscard   = false;
			m_hasOverwrite     = false;
			m_cpuDirty         = false;
			m_gpuStart         = needStart;
			m_gpuEnd           = needEnd;
		}
		return;
	}

	if (needStart >= m_gpuStart && needEnd <= m_gpuEnd) {
		m_cpuDirty = false;
		return;
	}

	constexpr uint32_t kMaxGapFill = 4096u;
	if (needStart >= m_gpuEnd) {
		if (needStart - m_gpuEnd <= kMaxGapFill) {
			Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(m_gpuEnd, needEnd - m_gpuEnd, false)) {
				m_gpuEnd   = needEnd;
				m_cpuDirty = false;
			}
		} else {
			Diag().dynFullUploads.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(needStart, needEnd - needStart, true)) {
				m_hasOverwrite = false;
				m_cpuDirty     = false;
				m_gpuStart     = needStart;
				m_gpuEnd       = needEnd;
			}
		}
		return;
	}
	if (needEnd <= m_gpuStart) {
		if (m_gpuStart - needEnd <= kMaxGapFill) {
			Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(needStart, m_gpuStart - needStart, false)) {
				m_gpuStart = needStart;
				m_cpuDirty = false;
			}
		} else {
			Diag().dynFullUploads.fetch_add(1u, std::memory_order_relaxed);
			if (emitUpload(needStart, needEnd - needStart, true)) {
				m_hasOverwrite = false;
				m_cpuDirty     = false;
				m_gpuStart     = needStart;
				m_gpuEnd       = needEnd;
			}
		}
		return;
	}

	if (needStart < m_gpuStart) {
		Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
		if (emitUpload(needStart, m_gpuStart - needStart, false))
			m_gpuStart = needStart;
	}
	if (needEnd > m_gpuEnd) {
		Diag().dynNoOverwrite.fetch_add(1u, std::memory_order_relaxed);
		if (emitUpload(m_gpuEnd, needEnd - m_gpuEnd, false))
			m_gpuEnd = needEnd;
	}
	m_cpuDirty = false;
}

HRESULT STDMETHODCALLTYPE D11IndexBuffer9::GetDesc(D3DINDEXBUFFER_DESC *pDesc)
{
	if (!pDesc) return D3DERR_INVALIDCALL;
	*pDesc = m_desc;
	return D3D_OK;
}

bool D11IndexBuffer9::RebuildForNewDevice(ID3D11Device *dev)
{
	if (!IsDynamic() && m_everUploaded) m_dataLost = true;
	if (m_buf) { m_buf->Release(); m_buf = nullptr; }
	m_gpuStart = m_gpuEnd = 0u;
	if (!dev || m_desc.Size == 0u) return false;
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth      = (m_desc.Size + 15u) & ~15u;
	bd.BindFlags      = D3D11_BIND_INDEX_BUFFER;
	bd.Usage          = IsDynamic() ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
	bd.CPUAccessFlags = IsDynamic() ? D3D11_CPU_ACCESS_WRITE : 0u;
	D3D11_SUBRESOURCE_DATA init{};
	std::vector<uint8_t> initBuf;
	const bool parked = m_dev && m_dev->m_recentUploads.Take(m_uploadTicket, &m_cpuBuf);
	const bool haveBackup = !IsDynamic() && m_backup.Valid() && TextureBackupSize(m_backup) == m_desc.Size;
	const bool preferBackup = haveBackup && (m_cpuBuf.size() < m_desc.Size || m_backupComplete);
	if (preferBackup) {
		initBuf.resize(bd.ByteWidth, 0u);
		if (LoadTextureBackup(m_backup, initBuf.data(), m_desc.Size)) init.pSysMem = initBuf.data();
	}
	if (!init.pSysMem && m_cpuBuf.size() >= m_desc.Size) {
		initBuf = m_cpuBuf;
		if (initBuf.size() < bd.ByteWidth) initBuf.resize(bd.ByteWidth, 0u);
		init.pSysMem = initBuf.data();
		if (!IsDynamic() && TextureBackupEnabled() && m_desc.Size > 128u * 1024u && !m_backup.Valid())
			m_backupComplete = StoreTextureBackup(m_backup, m_cpuBuf.data(), m_desc.Size, TextureBackupKind::Buffer);
	}
	ID3D11Buffer *newBuf = nullptr;
	if (FAILED(dev->CreateBuffer(&bd, init.pSysMem ? &init : nullptr, &newBuf)) || !newBuf) return false;
	if (m_buf) m_buf->Release();
	m_buf = newBuf;
	m_gpuStart = m_gpuEnd = 0u;
	if (!IsDynamic() && init.pSysMem) { m_everUploaded = true; m_dataLost = false; }
	if (parked) {
		m_uploadTicket = m_dev->m_recentUploads.Store(m_cpuBuf);
		if (!m_uploadTicket) std::vector<uint8_t>().swap(m_cpuBuf);
	}
	m_cpuDirty = !m_cpuBuf.empty() && IsDynamic();
	return true;
}

// -----------------------------------------------------------------------------
// D11VertexDecl9, D11VertexShader9, D11PixelShader9, D11Query9
// -----------------------------------------------------------------------------

D11VertexDecl9::D11VertexDecl9(ProxyD3D11Device9 *dev, const D3DVERTEXELEMENT9 *elems, DWORD fvf)
	: m_dev(dev), m_fvf(fvf)
{
	if (m_dev) m_dev->AddRef();
	uint64_t h = 14695981039346656037ull;
	if (elems) {
		for (int i = 0; i < 64; ++i) {
			m_elems.push_back(elems[i]);
			const auto *b = reinterpret_cast<const uint8_t *>(&elems[i]);
			for (size_t k = 0; k < sizeof(D3DVERTEXELEMENT9); ++k)
				h = (h ^ b[k]) * 1099511628211ull;
			if (elems[i].Stream == 0xFF)
				break;
			if (elems[i].Stream != 0) m_usesOnlyStream0 = false;
			if (elems[i].Usage == D3DDECLUSAGE_POSITIONT) m_hasPosT = true;
			if (elems[i].Usage == D3DDECLUSAGE_NORMAL)    m_attrMask |= (1u << 0);
			if (elems[i].Usage == D3DDECLUSAGE_COLOR && elems[i].UsageIndex == 0) m_attrMask |= (1u << 1);
			if (elems[i].Usage == D3DDECLUSAGE_COLOR && elems[i].UsageIndex == 1) m_attrMask |= (1u << 2);
			if (elems[i].Usage == D3DDECLUSAGE_TEXCOORD && elems[i].UsageIndex < 4)
				m_attrMask |= (1u << (3u + elems[i].UsageIndex));
		}
		if (m_fvf == 0) {
			DWORD derived = 0;
			bool fvfOk = true;
			uint32_t texCount = 0;
			for (const auto &e : m_elems) {
				if (e.Stream == 0xFF) break;
				if (e.Stream != 0 || e.Method != D3DDECLMETHOD_DEFAULT) { fvfOk = false; break; }
				switch (e.Usage) {
				case D3DDECLUSAGE_POSITION:
					if (e.UsageIndex == 0 && e.Type == D3DDECLTYPE_FLOAT3) derived |= D3DFVF_XYZ;
					else fvfOk = false;
					break;
				case D3DDECLUSAGE_POSITIONT:
					if (e.UsageIndex == 0 && e.Type == D3DDECLTYPE_FLOAT4) derived |= D3DFVF_XYZRHW;
					else fvfOk = false;
					break;
				case D3DDECLUSAGE_NORMAL:
					if (e.UsageIndex == 0 && e.Type == D3DDECLTYPE_FLOAT3) derived |= D3DFVF_NORMAL;
					else fvfOk = false;
					break;
				case D3DDECLUSAGE_COLOR:
					if (e.Type == D3DDECLTYPE_D3DCOLOR && e.UsageIndex == 0) derived |= D3DFVF_DIFFUSE;
					else if (e.Type == D3DDECLTYPE_D3DCOLOR && e.UsageIndex == 1) derived |= D3DFVF_SPECULAR;
					else fvfOk = false;
					break;
				case D3DDECLUSAGE_TEXCOORD:
					if (e.UsageIndex < 8) {
						const uint32_t idx = e.UsageIndex;
						if (idx + 1u > texCount) texCount = idx + 1u;
						if (e.Type == D3DDECLTYPE_FLOAT1)      derived |= D3DFVF_TEXCOORDSIZE1(idx);
						else if (e.Type == D3DDECLTYPE_FLOAT2) derived |= D3DFVF_TEXCOORDSIZE2(idx);
						else if (e.Type == D3DDECLTYPE_FLOAT3) derived |= D3DFVF_TEXCOORDSIZE3(idx);
						else if (e.Type == D3DDECLTYPE_FLOAT4) derived |= D3DFVF_TEXCOORDSIZE4(idx);
						else fvfOk = false;
					} else {
						fvfOk = false;
					}
					break;
				default:
					fvfOk = false;
					break;
				}
				if (!fvfOk) break;
			}
			const DWORD posMask = derived & D3DFVF_POSITION_MASK;
			if (fvfOk && (posMask == D3DFVF_XYZ || posMask == D3DFVF_XYZRHW))
				m_fvf = derived | (texCount << D3DFVF_TEXCOUNT_SHIFT);
		}
	}
	m_hash = h;
}

HRESULT STDMETHODCALLTYPE D11VertexDecl9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DVertexDeclaration9) {
		*ppv = static_cast<IDirect3DVertexDeclaration9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11VertexDecl9::AddRef()
{
	// Private refs belong to the device and its command buffers.
	if (m_dev) m_dev->AddRef();
	return m_refs.AddRefPublic();
}

ULONG STDMETHODCALLTYPE D11VertexDecl9::Release()
{
	auto *device = m_dev;
	bool del = false, released = false;
	const ULONG r = m_refs.ReleasePublic(del, &released);
	if (del) delete this;
	if (released && device) device->Release();
	return r;
}
void D11VertexDecl9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11VertexDecl9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11VertexDecl9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11VertexDecl9::GetDeclaration(D3DVERTEXELEMENT9 *pElement, UINT *pNumElements)
{
	if (pNumElements) *pNumElements = static_cast<UINT>(m_elems.size());
	if (pElement && !m_elems.empty())
		memcpy(pElement, m_elems.data(), m_elems.size() * sizeof(D3DVERTEXELEMENT9));
	return D3D_OK;
}

static std::atomic<unsigned> g_activeVertexJobs{0};

unsigned VertexCompileJob::ActiveCount() noexcept { return g_activeVertexJobs.load(std::memory_order_acquire); }

unsigned VertexCompileJob::PrewarmLimit() noexcept
{
	static const unsigned s_limit = []() -> unsigned {
		SYSTEM_INFO si{};
		GetSystemInfo(&si);
		const unsigned cpus = (si.dwNumberOfProcessors > 0u) ? static_cast<unsigned>(si.dwNumberOfProcessors) : 4u;
		const unsigned maxPrewarm = (kMaxActive > 2u) ? (kMaxActive - 2u) : 1u;
		return (std::clamp)(cpus / 4u, 1u, maxPrewarm);
	}();
	return s_limit;
}

bool VertexCompileJob::Idle() noexcept { return ActiveCount() == 0u; }

VertexCompileJob *VertexCompileJob::Start(ID3D11Device *gpu, const DWORD *bc, size_t n)
{
	auto *job = Reserve(gpu, kMaxActive);
	if (job) job->Submit(bc, n);
	return job;
}

VertexCompileJob *VertexCompileJob::Reserve(ID3D11Device *gpu, unsigned activeLimit)
{
	if (!gpu || (gpu->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) return nullptr;
	if (g_activeVertexJobs.fetch_add(1, std::memory_order_relaxed) >= activeLimit) {
		g_activeVertexJobs.fetch_sub(1, std::memory_order_relaxed);
		return nullptr;
	}
	auto *job = new (std::nothrow) VertexCompileJob;
	if (job) {
		job->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
		if (job->done && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
		        reinterpret_cast<LPCWSTR>(&Run), &job->module)) {
			job->work = CreateThreadpoolWork(&Run, job, nullptr);
			if (job->work) {
				job->device = gpu;
				gpu->AddRef();
				return job;
			}
			FreeLibrary(job->module);
		}
		if (job->done) CloseHandle(job->done);
		delete job;
	}
	g_activeVertexJobs.fetch_sub(1, std::memory_order_relaxed);
	return nullptr;
}

void VertexCompileJob::Submit(const DWORD *bytes, size_t size)
{
	code.assign(bytes, bytes + size);
	SubmitThreadpoolWork(work);
}

void VertexCompileJob::Cancel()
{
	CloseThreadpoolWork(work);
	device->Release();
	FreeLibrary(module);
	CloseHandle(done);
	g_activeVertexJobs.fetch_sub(1, std::memory_order_relaxed);
	delete this;
}

void CALLBACK VertexCompileJob::Run(PTP_CALLBACK_INSTANCE instance, void *context, PTP_WORK callbackWork)
{
	auto *job = static_cast<VertexCompileJob *>(context);
	FreeLibraryWhenCallbackReturns(instance, job->module);
	CloseThreadpoolWork(callbackWork);
	const auto start = GetTickCount64();
	const bool ok = TranspileD3D9Shader(job->device, job->code.data(), job->code.size(), job->result);
	job->device->Release();
	std::vector<DWORD>().swap(job->code);
	const uint64_t hash = job->result.hash;
	job->ready.store(true, std::memory_order_release);
	SetEvent(job->done);
	g_activeVertexJobs.fetch_sub(1, std::memory_order_relaxed);
	LogInfo("Async VS hash=%llu ready=%d elapsed=%llums", hash, ok, GetTickCount64() - start);
	job->Release();
}

void VertexCompileJob::Release()
{
	if (refs.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
	if (result.vs) result.vs->Release();
	CloseHandle(done);
	delete this;
}

D11VertexShader9::D11VertexShader9(ProxyD3D11Device9 *dev, const DWORD *func, size_t dwords, TranspiledShader &&compiled,
                                   VertexCompileJob *job)
	: m_dev(dev), m_compiled(std::move(compiled)), m_job(job)
{
	if (m_dev) { m_dev->AddRef(); m_dev->RegisterLiveVs(this); }
	if (func && dwords) m_bytecode.assign(func, func + dwords);
}

D11VertexShader9::~D11VertexShader9()
{
	if (m_job) m_job->Release();
	if (m_dev) {
		m_dev->UnregisterLiveVs(this);
		m_dev->DeferRelease(m_compiled.vs);
		m_dev->Release();
	} else if (m_compiled.vs) {
		m_compiled.vs->Release();
	}
}

bool D11VertexShader9::RebuildForNewDevice(ID3D11Device *dev)
{
	if (m_job) {
		while (Pending()) WaitForSingleObject(m_job->done, INFINITE);
		if (m_compiled.dxbc.empty() && !m_job->result.dxbc.empty()) {
			m_compiled = std::move(m_job->result);
			m_job->result.vs = nullptr;
		}
		m_job->Release();
		m_job = nullptr;
	}
	if (m_compiled.vs) { m_compiled.vs->Release(); m_compiled.vs = nullptr; }
	if (!dev || m_compiled.dxbc.empty()) return false;
	ID3D11VertexShader *newVs = nullptr;
	if (FAILED(dev->CreateVertexShader(m_compiled.dxbc.data(), m_compiled.dxbc.size(), nullptr, &newVs)) || !newVs)
		return false;
	m_compiled.vs = newVs;
	return true;
}

HRESULT STDMETHODCALLTYPE D11VertexShader9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DVertexShader9) {
		*ppv = static_cast<IDirect3DVertexShader9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11VertexShader9::AddRef() { return m_refs.AddRefPublic(); }
ULONG STDMETHODCALLTYPE D11VertexShader9::Release()
{
	bool del = false;
	const ULONG r = m_refs.ReleasePublic(del);
	if (del) delete this;
	return r;
}
void D11VertexShader9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11VertexShader9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11VertexShader9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11VertexShader9::GetFunction(void *pData, UINT *pSizeOfData)
{
	const UINT bytes = static_cast<UINT>(m_bytecode.size() * sizeof(DWORD));
	if (pSizeOfData) *pSizeOfData = bytes;
	if (pData && bytes) memcpy(pData, m_bytecode.data(), bytes);
	return D3D_OK;
}

D11PixelShader9::D11PixelShader9(ProxyD3D11Device9 *dev, const DWORD *func, size_t dwords, TranspiledShader &&compiled)
	: m_dev(dev), m_compiled(std::move(compiled))
{
	if (m_dev) { m_dev->AddRef(); m_dev->RegisterLivePs(this); }
	if (func && dwords) m_bytecode.assign(func, func + dwords);
}

D11PixelShader9::~D11PixelShader9()
{
	if (m_dev) {
		m_dev->UnregisterLivePs(this);
		m_dev->DeferRelease(m_compiled.ps);
		m_dev->DeferRelease(m_compiled.psAlphaTest);
		m_dev->Release();
	} else {
		if (m_compiled.ps) m_compiled.ps->Release();
		if (m_compiled.psAlphaTest) m_compiled.psAlphaTest->Release();
	}
}

bool D11PixelShader9::RebuildForNewDevice(ID3D11Device *dev)
{
	if (m_compiled.ps)          { m_compiled.ps->Release();          m_compiled.ps          = nullptr; }
	if (m_compiled.psAlphaTest) { m_compiled.psAlphaTest->Release(); m_compiled.psAlphaTest = nullptr; }
	if (!dev || m_compiled.dxbc.empty()) return false;
	ID3D11PixelShader *newPs = nullptr;
	if (FAILED(dev->CreatePixelShader(m_compiled.dxbc.data(), m_compiled.dxbc.size(), nullptr, &newPs)) || !newPs)
		return false;
	ID3D11PixelShader *newPsAt = nullptr;
	if (!m_compiled.dxbcAlphaTest.empty())
		dev->CreatePixelShader(m_compiled.dxbcAlphaTest.data(), m_compiled.dxbcAlphaTest.size(), nullptr, &newPsAt);
	m_compiled.ps = newPs;
	m_compiled.psAlphaTest = newPsAt;
	return true;
}

HRESULT STDMETHODCALLTYPE D11PixelShader9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DPixelShader9) {
		*ppv = static_cast<IDirect3DPixelShader9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11PixelShader9::AddRef() { return m_refs.AddRefPublic(); }
ULONG STDMETHODCALLTYPE D11PixelShader9::Release()
{
	bool del = false;
	const ULONG r = m_refs.ReleasePublic(del);
	if (del) delete this;
	return r;
}
void D11PixelShader9::AddRefPrivate()  { m_refs.AddRefPrivate(); }
void D11PixelShader9::ReleasePrivate() { if (m_refs.ReleasePrivate()) delete this; }

HRESULT STDMETHODCALLTYPE D11PixelShader9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11PixelShader9::GetFunction(void *pData, UINT *pSizeOfData)
{
	const UINT bytes = static_cast<UINT>(m_bytecode.size() * sizeof(DWORD));
	if (pSizeOfData) *pSizeOfData = bytes;
	if (pData && bytes) memcpy(pData, m_bytecode.data(), bytes);
	return D3D_OK;
}

D11Query9::D11Query9(ProxyD3D11Device9 *dev, D3DQUERYTYPE type) : m_dev(dev), m_type(type)
{
	if (m_dev) m_dev->AddRef();
}

D11Query9::~D11Query9()
{
	if (m_dev) m_dev->Release();
}

HRESULT STDMETHODCALLTYPE D11Query9::QueryInterface(REFIID riid, void **ppv)
{
	if (!ppv) return E_POINTER;
	if (riid == IID_IUnknown || riid == IID_IDirect3DQuery9) {
		*ppv = static_cast<IDirect3DQuery9 *>(this);
		AddRef();
		return S_OK;
	}
	*ppv = nullptr;
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE D11Query9::Release()
{
	const ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
	if (r == 0) delete this;
	return r;
}

HRESULT STDMETHODCALLTYPE D11Query9::GetDevice(IDirect3DDevice9 **pp)
{
	if (!pp) return D3DERR_INVALIDCALL;
	*pp = m_dev;
	if (m_dev) m_dev->AddRef();
	return D3D_OK;
}

HRESULT STDMETHODCALLTYPE D11Query9::GetData(void *pData, DWORD dwSize, DWORD)
{
	if (m_type != D3DQUERYTYPE_EVENT) return D3DERR_INVALIDCALL;
	if (pData && dwSize >= sizeof(BOOL))
		*reinterpret_cast<BOOL *>(pData) = TRUE;
	return S_OK;
}

} // namespace mc::gfx
