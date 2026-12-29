// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <d3d11.h>
#include <stdint.h>
#include <utility>
#include <vector>

namespace mc::gfx {

struct BufValidSpan {
	uint32_t start = 0;
	uint32_t end   = 0;
};

struct BufCachedSlice {
	uint32_t gen       = 0;
	uint32_t srcStart  = 0;
	uint32_t srcEnd    = 0;
	uint32_t upByteOff = 0;
	uint32_t stride    = 0;
};

// Holds a buffer for as long as it is owed an upload, which can be longer than its frame.
class BufRef {
public:
	BufRef() = default;
	explicit BufRef(ID3D11Buffer *b) : m_buf(b) { if (m_buf) m_buf->AddRef(); }
	BufRef(BufRef &&o) noexcept : m_buf(std::exchange(o.m_buf, nullptr)) {}
	BufRef &operator=(BufRef &&o) noexcept { std::swap(m_buf, o.m_buf); return *this; }
	BufRef(const BufRef &) = delete;
	BufRef &operator=(const BufRef &) = delete;
	~BufRef() { if (m_buf) m_buf->Release(); }

private:
	ID3D11Buffer *m_buf = nullptr;
};

// What the next frame does with a buffer whose last upload was left out, because every draw took its vertices
// from the shared ring instead.
struct OwedUploadUse {
	uint32_t uploads          = 0;
	uint32_t discards         = 0;
	bool     firstNoOverwrite = false;
	bool     drawsOnlyUploads = false; // each draw reads what this frame has uploaded before it
};
// The upload may be forgotten only when the frame replaces the buffer before reading it.
inline bool OwedUploadReplaced(const OwedUploadUse &u)
{
	return u.uploads > 0u && u.discards > 0u && !u.firstNoOverwrite && u.drawsOnlyUploads;
}

// Per-Sim-frame replay buffer state & CPU shadow for zero-Map ReplayCL promotion.
struct DynBufReplayInfo {
	ID3D11Buffer               *buf                     = nullptr;
	uint32_t                    uploadCount             = 0;
	uint32_t                    discardCount            = 0;
	uint32_t                    gen                     = 0;
	uint32_t                    lastArenaOff            = 0xFFFFFFFFu;
	uint32_t                    lastDstOff              = 0;
	uint32_t                    lastSize                = 0;
	bool                        isDynamic               = false;
	bool                        unsafe                  = false;
	bool                        needsReplaySnapshot     = false;
	bool                        skipSimUpload           = false;
	bool                        simUploadSkipped        = false;
	bool                        everPromoted            = false;
	bool                        hasUnpromotedReplayDraw = false;
	bool                        drawnBeforeUpload       = false;
	bool                        clDiscardRecorded       = false;
	BufRef                      owedRef;
	std::vector<uint8_t>        shadowCpu;
	std::vector<BufValidSpan>   validSpans;
	std::vector<BufCachedSlice> cachedSlices;
};

struct PreFrameBufBackup {
	ID3D11Buffer *dst    = nullptr;
	ID3D11Buffer *backup = nullptr;
	uint32_t      bytes  = 0;
	bool          active = false;
};

struct UpDrawSpan {
	uint32_t cmdOff     = 0;
	uint32_t baseVert   = 0;
	uint32_t startIdx   = 0;
	uint32_t tileMask   = 0xFFFFFFFFu;
	uint32_t tagBaseIdx = UINT32_MAX;
	uint32_t vbStride   = 0;
	uint8_t  useUpVb    = 0;
	uint8_t  pad[3]     = {};
};

struct DynPrimSpan {
	uint32_t cmdOff     = 0;
	uint32_t baseVert   = 0;
	uint32_t vertCount  = 0;
	uint32_t stride     = 0;
	uint32_t tileMask   = 0xFFFFFFFFu;
	uint32_t tagBaseIdx = UINT32_MAX;
	uint16_t primType   = 4u; // D3DPT_TRIANGLELIST
	uint16_t pad0       = 0u;
	uint32_t primCount  = 0u; // non-zero only for uncoalesced TRIANGLEFAN/general draws
};

struct DynIdxSpan {
	uint32_t    cmdOff     = 0;
	uint32_t    startIdx   = 0;
	uint32_t    stride     = 0;
	uint32_t    tileMask   = 0xFFFFFFFFu;
	uint32_t    tagBaseIdx = UINT32_MAX;
	INT         drawBaseV  = 0;
	DXGI_FORMAT ibFmt      = DXGI_FORMAT_R16_UINT;
	uint8_t     useUpVb    = 0;
	uint8_t     useUpIb    = 0;
	uint8_t     pad[2]     = {};
};

} // namespace mc::gfx
