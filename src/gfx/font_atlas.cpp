// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "font_atlas.h"
#include "font_atlas_dib.h"
#include "samp_text_encoding.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/debug_session.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/text_conv.h"

#include <algorithm>
#include <atomic>
#include <d3d9.h>
#include <intrin.h>
#include <math.h>
#include <memory>
#include <stdint.h>
#include <string.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mc::gfx {

namespace {

struct D3DXFontDescA {
	INT   Height;
	UINT  Width;
	UINT  Weight;
	UINT  MipLevels;
	BOOL  Italic;
	BYTE  CharSet;
	BYTE  OutputPrecision;
	BYTE  Quality;
	BYTE  PitchAndFamily;
	CHAR  FaceName[32];
};

struct D3DXFontDescW {
	INT   Height;
	UINT  Width;
	UINT  Weight;
	UINT  MipLevels;
	BOOL  Italic;
	BYTE  CharSet;
	BYTE  OutputPrecision;
	BYTE  Quality;
	BYTE  PitchAndFamily;
	WCHAR FaceName[32];
};

struct ID3DXFontRaw : public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **ppDevice) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetDescA(D3DXFontDescA *pDesc) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetDescW(D3DXFontDescW *pDesc) = 0;
	virtual BOOL    STDMETHODCALLTYPE GetTextMetricsA(TEXTMETRICA *pTextMetrics) = 0;
	virtual BOOL    STDMETHODCALLTYPE GetTextMetricsW(TEXTMETRICW *pTextMetrics) = 0;
	virtual HDC     STDMETHODCALLTYPE GetDC() = 0;
	virtual HRESULT STDMETHODCALLTYPE GetGlyphData(UINT Glyph, IDirect3DTexture9 **ppTexture, RECT *pBlackBox, POINT *pCellInc) = 0;
	virtual HRESULT STDMETHODCALLTYPE PreloadCharacters(UINT First, UINT Last) = 0;
	virtual HRESULT STDMETHODCALLTYPE PreloadGlyphs(UINT First, UINT Last) = 0;
	virtual HRESULT STDMETHODCALLTYPE PreloadTextA(LPCSTR pString, INT Count) = 0;
	virtual HRESULT STDMETHODCALLTYPE PreloadTextW(LPCWSTR pString, INT Count) = 0;
	virtual INT     STDMETHODCALLTYPE DrawTextA(void *pSprite, LPCSTR pString, INT Count, LPRECT pRect, DWORD Format, D3DCOLOR Color) = 0;
	virtual INT     STDMETHODCALLTYPE DrawTextW(void *pSprite, LPCWSTR pString, INT Count, LPRECT pRect, DWORD Format, D3DCOLOR Color) = 0;
	virtual HRESULT STDMETHODCALLTYPE OnLostDevice() = 0;
	virtual HRESULT STDMETHODCALLTYPE OnResetDevice() = 0;
};

struct D3DXVec3 {
	float x, y, z;
};

struct ID3DXSpriteRaw : public IUnknown {
	virtual HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **ppDevice) = 0;
	virtual HRESULT STDMETHODCALLTYPE GetTransform(D3DMATRIX *pTransform) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetTransform(const D3DMATRIX *pTransform) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetWorldViewRH(const D3DMATRIX *pWorld, const D3DMATRIX *pView) = 0;
	virtual HRESULT STDMETHODCALLTYPE SetWorldViewLH(const D3DMATRIX *pWorld, const D3DMATRIX *pView) = 0;
	virtual HRESULT STDMETHODCALLTYPE Begin(DWORD Flags) = 0;
	virtual HRESULT STDMETHODCALLTYPE Draw(IDirect3DTexture9 *pTexture, const RECT *pSrcRect,
	                                       const D3DXVec3 *pCenter, const D3DXVec3 *pPosition,
	                                       D3DCOLOR Color) = 0;
	virtual HRESULT STDMETHODCALLTYPE Flush() = 0;
	virtual HRESULT STDMETHODCALLTYPE End() = 0;
	virtual HRESULT STDMETHODCALLTYPE OnLostDevice() = 0;
	virtual HRESULT STDMETHODCALLTYPE OnResetDevice() = 0;
};

struct GlyphInfo {
	float u0, v0, u1, v1;
	RECT  srcRect;
	int   bearingX, bearingY;
	int   w, h;
	int   advance;
	bool  hasPixels;
	bool  missing;
};

struct TextVert {
	float    x, y, z, rhw;
	D3DCOLOR col;
	float    u, v;
};

constexpr uint32_t kMaxAtlasDim           = 1024u;
constexpr uint32_t kFontFallbackMinVaMb   = 160u;
constexpr size_t   kMaxCachedFontAtlases  = 32u;
constexpr size_t   kMaxCachedAtlasBytes   = 24u * 1024u * 1024u;
constexpr size_t   kFallbackFontCount     = 4u;

SharedGlyphDib g_sharedGlyphDib;

bool IsFontFallbackVaSafe() noexcept
{
	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	if (!GlobalMemoryStatusEx(&ms)) return true;
	return (ms.ullAvailVirtual >> 20u) >= kFontFallbackMinVaMb;
}

INT CallRealDrawTextASeh(ID3DXFontRaw *real, void *pSprite, LPCSTR str, INT cnt, LPRECT rc,
                         DWORD fmt, D3DCOLOR col, int fallbackH, bool &faulted) noexcept
{
	__try {
		return real->DrawTextA(pSprite, str, cnt, rc, fmt, col);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		faulted = true;
		return fallbackH;
	}
}

INT CallRealDrawTextWSeh(ID3DXFontRaw *real, void *pSprite, LPCWSTR str, INT cnt, LPRECT rc,
                         DWORD fmt, D3DCOLOR col, int fallbackH, bool &faulted) noexcept
{
	__try {
		return real->DrawTextW(pSprite, str, cnt, rc, fmt, col);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		faulted = true;
		return fallbackH;
	}
}

#include "font_atlas_core.h"

struct CachedFontEntry {
	FontAtlasKey                   key{};
	std::shared_ptr<FontAtlasCore> core;
	ID3DXFontRaw                  *idleReal     = nullptr;
	const void                    *idleRealDev  = nullptr;
	uint32_t                       idleRealMips = 0u;
	size_t                         idleRealSlot = 0u;
	uint64_t                       lastUse      = 0;
};

SRWLOCK                                g_fontCacheLock = SRWLOCK_INIT;
std::unordered_set<const void *>       g_registeredCacheDevs;
std::unordered_map<const void *, const void *> g_fontCacheDevAliases;
std::vector<CachedFontEntry>           g_fontAtlasCache;
uint64_t                               g_fontCacheTick = 0;
std::atomic<uint32_t>                  g_fontCacheActiveCount{ 0u };
thread_local bool                      t_fontDevProbeArmed  = false;
thread_local const void               *t_fontDevProbeResult = nullptr;

bool IsCacheDeviceRegistered(const void *devPtr)
{
	if (!devPtr) return false;
	AcquireSRWLockShared(&g_fontCacheLock);
	const bool ok = g_registeredCacheDevs.find(devPtr) != g_registeredCacheDevs.end();
	ReleaseSRWLockShared(&g_fontCacheLock);
	return ok;
}

IDirect3DDevice9 *ResolveFontAtlasCacheDevice(IDirect3DDevice9 *dev)
{
	if (!dev) return nullptr;
	bool hasRegistered = false;
	AcquireSRWLockShared(&g_fontCacheLock);
	if (g_registeredCacheDevs.find(dev) != g_registeredCacheDevs.end()) {
		ReleaseSRWLockShared(&g_fontCacheLock);
		return dev;
	}
	if (auto it = g_fontCacheDevAliases.find(dev); it != g_fontCacheDevAliases.end()) {
		auto *canonical = static_cast<IDirect3DDevice9 *>(const_cast<void *>(it->second));
		ReleaseSRWLockShared(&g_fontCacheLock);
		return canonical;
	}
	hasRegistered = !g_registeredCacheDevs.empty();
	ReleaseSRWLockShared(&g_fontCacheLock);
	if (!hasRegistered) return nullptr;

	// Fast COM unwrap for standard D3D9 wrappers (SAMPFUNCS, vorbisfile, mod proxies) that forward QueryInterface.
	const void *canonical = nullptr;
	void *qiOut = nullptr;
	if (SUCCEEDED(dev->QueryInterface(kIidMcFontAtlasDevice, &qiOut)) && qiOut) {
		static_cast<IDirect3DDevice9 *>(qiOut)->Release();
		if (IsCacheDeviceRegistered(qiOut)) canonical = qiOut;
	}
	// Fallback probe for wrappers that return E_NOINTERFACE on unknown IIDs without forwarding to inner device.
	if (!canonical) {
		D3DCAPS9 caps{};
		t_fontDevProbeResult = nullptr;
		t_fontDevProbeArmed  = true;
		dev->GetDeviceCaps(&caps);
		t_fontDevProbeArmed  = false;
		const void *probed   = t_fontDevProbeResult;
		t_fontDevProbeResult = nullptr;
		if (probed && IsCacheDeviceRegistered(probed)) canonical = probed;
	}
	if (!canonical) return nullptr;

	bool logged = false;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	if (g_registeredCacheDevs.find(canonical) != g_registeredCacheDevs.end()) {
		if (g_fontCacheDevAliases.size() < 16u &&
		    g_fontCacheDevAliases.find(dev) == g_fontCacheDevAliases.end()) {
			g_fontCacheDevAliases.emplace(dev, canonical);
			logged = true;
		}
	} else {
		canonical = nullptr;
	}
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	if (logged) {
		LogInfo("FontAtlas: unwrapped D3D9 proxy device %p -> %p for shared glyph cache",
		        static_cast<const void *>(dev), canonical);
	}
	return static_cast<IDirect3DDevice9 *>(const_cast<void *>(canonical));
}

ID3DXFontRaw *BorrowCachedRealFont(const FontAtlasKey &key, size_t slot, const void *callerDev, uint32_t mipLevels)
{
	ID3DXFontRaw *result = nullptr;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	for (auto &e : g_fontAtlasCache) {
		if (e.key == key && e.idleReal && e.idleRealSlot == slot &&
		    e.idleRealDev == callerDev && e.idleRealMips == mipLevels) {
			result = e.idleReal;
			e.idleReal = nullptr;
			e.idleRealDev = nullptr;
			e.lastUse = ++g_fontCacheTick;
			break;
		}
	}
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	return result;
}

void ReturnCachedRealFont(const FontAtlasKey &key, size_t slot, const void *callerDev, uint32_t mipLevels, ID3DXFontRaw *real)
{
	if (!real) return;
	bool stored = false;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	for (auto &e : g_fontAtlasCache) {
		if (e.key == key && !e.idleReal) {
			e.idleReal     = real;
			e.idleRealDev  = callerDev;
			e.idleRealMips = mipLevels;
			e.idleRealSlot = slot;
			e.lastUse      = ++g_fontCacheTick;
			stored         = true;
			break;
		}
	}
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	if (!stored) real->Release();
}

std::shared_ptr<FontAtlasCore> AcquireSharedFontAtlasCore(const FontAtlasKey &key, IDirect3DDevice9 *dev, const TEXTMETRICW &tm)
{
	std::vector<std::shared_ptr<FontAtlasCore>> evicted;
	std::vector<ID3DXFontRaw *> evictedReals;
	std::shared_ptr<FontAtlasCore> result;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	const uint64_t tick = ++g_fontCacheTick;
	for (auto &e : g_fontAtlasCache) {
		if (e.key == key) {
			e.lastUse = tick;
			result = e.core;
			break;
		}
	}
	if (!result) {
		result = std::make_shared<FontAtlasCore>(dev, tm);
		g_fontAtlasCache.push_back({ key, result, nullptr, nullptr, 0u, 0u, tick });
		// Evict oldest idle entries whenever count > cap or total cached atlas bytes > 24 MB.
		auto totalBytes = [&]() -> size_t {
			size_t sum = 0u;
			for (const auto &e : g_fontAtlasCache) sum += e.core ? e.core->EstimatedAtlasBytes() : 0u;
			return sum;
		};
		while (g_fontAtlasCache.size() > kMaxCachedFontAtlases || totalBytes() > kMaxCachedAtlasBytes) {
			size_t victim = g_fontAtlasCache.size();
			uint64_t oldest = UINT64_MAX;
			for (size_t i = 0; i + 1u < g_fontAtlasCache.size(); ++i) {
				if (g_fontAtlasCache[i].core.use_count() == 1 && g_fontAtlasCache[i].lastUse < oldest) {
					oldest = g_fontAtlasCache[i].lastUse;
					victim = i;
				}
			}
			if (victim >= g_fontAtlasCache.size()) break;
			if (g_fontAtlasCache[victim].idleReal) evictedReals.push_back(g_fontAtlasCache[victim].idleReal);
			evicted.push_back(std::move(g_fontAtlasCache[victim].core));
			g_fontAtlasCache.erase(g_fontAtlasCache.begin() + static_cast<ptrdiff_t>(victim));
		}
		g_fontCacheActiveCount.store(static_cast<uint32_t>(g_fontAtlasCache.size()), std::memory_order_release);
	}
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	// Release evicted textures & native fonts outside g_fontCacheLock so Device::Release never re-enters lock.
	for (auto *r : evictedReals) r->Release();
	evicted.clear();
	return result;
}

class ProxyID3DXFont final : public ID3DXFontRaw {
public:
	ProxyID3DXFont(IDirect3DDevice9 *dev, ID3DXFontRaw *real, bool sampFont = false,
	               const FontAtlasKey *cacheKey = nullptr, IDirect3DDevice9 *cacheDev = nullptr,
	               size_t realSlot = 0u, uint32_t realMips = 0u, bool canReturnReal = false)
		: m_dev(dev), m_real(real), m_sampFont(sampFont), m_canReturnReal(canReturnReal && cacheKey != nullptr),
		  m_realSlot(realSlot), m_realMips(realMips)
	{
		if (m_dev)  m_dev->AddRef();
		if (m_real) m_real->AddRef();
		if (cacheKey) m_returnKey = *cacheKey;
		TEXTMETRICW tm{};
		if (m_real) m_real->GetTextMetricsW(&tm);
		if (cacheKey)
			m_core = AcquireSharedFontAtlasCore(*cacheKey, cacheDev ? cacheDev : dev, tm);
		else
			m_core = std::make_shared<FontAtlasCore>(dev, tm);
		m_lineHeight = m_core->LineHeight();
	}

	~ProxyID3DXFont()
	{
		m_core.reset();
		if (m_real) {
			if (m_canReturnReal && !m_realFailed && !m_lostDevice)
				ReturnCachedRealFont(m_returnKey, m_realSlot, m_dev, m_realMips, m_real);
			else
				m_real->Release();
			m_real = nullptr;
		}
		if (m_dev)  m_dev->Release();
	}

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
	{
		if (!ppv) return E_POINTER;
		if (riid == IID_IUnknown) { *ppv = static_cast<IUnknown *>(this); AddRef(); return S_OK; }
		return m_real ? m_real->QueryInterface(riid, ppv) : E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG r = static_cast<ULONG>(InterlockedDecrement(&m_ref));
		if (r == 0) delete this;
		return r;
	}

	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **pp) override { return m_real->GetDevice(pp); }
	HRESULT STDMETHODCALLTYPE GetDescA(D3DXFontDescA *d) override { return m_real->GetDescA(d); }
	HRESULT STDMETHODCALLTYPE GetDescW(D3DXFontDescW *d) override { return m_real->GetDescW(d); }
	BOOL    STDMETHODCALLTYPE GetTextMetricsA(TEXTMETRICA *tm) override { return m_real->GetTextMetricsA(tm); }
	BOOL    STDMETHODCALLTYPE GetTextMetricsW(TEXTMETRICW *tm) override { return m_real->GetTextMetricsW(tm); }
	HDC     STDMETHODCALLTYPE GetDC() override { return m_real->GetDC(); }
	HRESULT STDMETHODCALLTYPE GetGlyphData(UINT g, IDirect3DTexture9 **t, RECT *bb, POINT *ci) override { return m_real->GetGlyphData(g, t, bb, ci); }
	HRESULT STDMETHODCALLTYPE PreloadCharacters(UINT f, UINT l) override { return m_real->PreloadCharacters(f, l); }
	HRESULT STDMETHODCALLTYPE PreloadGlyphs(UINT f, UINT l) override { return m_real->PreloadGlyphs(f, l); }
	HRESULT STDMETHODCALLTYPE PreloadTextA(LPCSTR s, INT c) override { return m_real->PreloadTextA(s, c); }
	HRESULT STDMETHODCALLTYPE PreloadTextW(LPCWSTR s, INT c) override { return m_real->PreloadTextW(s, c); }

	HRESULT STDMETHODCALLTYPE OnLostDevice() override
	{
		// A loss callback can overlap a draw that still holds pointers into the glyph cache.
		m_lostDevice = true;
		if (m_core) m_core->MarkInvalidated();
		return m_real->OnLostDevice();
	}
	HRESULT STDMETHODCALLTYPE OnResetDevice() override
	{
		return m_real->OnResetDevice();
	}

	INT STDMETHODCALLTYPE DrawTextA(void *pSprite, LPCSTR pString, INT Count, LPRECT pRect, DWORD Format, D3DCOLOR Color) override
	{
		if (m_sampFont && pString) return DrawSampTextA(pSprite, pString, Count, pRect, Format, Color);
		if (!g_cfg.fontAtlas || !pString || !pRect) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback("nullOrOff", Format);
			if (IsSimDumpActive() && pString) {
				DebugDumpLine("  SIM FONT DrawTextA spr=%d fmt=0x%X col=0x%08X path=REAL text=\"%.48s\"",
				              pSprite ? 1 : 0, static_cast<unsigned>(Format), static_cast<unsigned>(Color), pString);
			}
			return SafeFallbackA(pSprite, pString, Count, pRect, Format, Color);
		}
		// Fast path for single/multi-line text without RTL/ellipsis (DT_EXPANDTABS falls back only on literal '\t').
		if ((Format & (DT_RTLREADING | DT_END_ELLIPSIS | DT_PATH_ELLIPSIS)) != 0) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback("flagsA", Format);
			if (IsSimDumpActive()) {
				DebugDumpLine("  SIM FONT DrawTextA spr=%d fmt=0x%X col=0x%08X rc=(%ld,%ld,%ld,%ld) path=REAL_FLAGS text=\"%.48s\"",
				              pSprite ? 1 : 0, static_cast<unsigned>(Format), static_cast<unsigned>(Color),
				              pRect->left, pRect->top, pRect->right, pRect->bottom, pString);
			}
			return SafeFallbackA(pSprite, pString, Count, pRect, Format, Color);
		}

		const size_t maxLen = (Count < 0) ? 513u : static_cast<size_t>(Count);
		const int srcLen = static_cast<int>(strnlen(pString, maxLen));
		if (srcLen == 0) return 0;
		if (srcLen < 0 || srcLen > 512) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback("len512A", 0u);
			return SafeFallbackA(pSprite, pString, Count, pRect, Format, Color);
		}

		wchar_t wbuf[516];
		const int wlen = MultiByteToWideChar(CP_ACP, 0, pString, srcLen, wbuf, 512);
		if (wlen <= 0)
			return 0;
		if (IsSimDumpActive()) {
			DebugDumpLine("  SIM FONT DrawTextA spr=%d fmt=0x%X col=0x%08X rc=(%ld,%ld,%ld,%ld) len=%d path=FAST text=\"%.48s\"",
			              pSprite ? 1 : 0, static_cast<unsigned>(Format), static_cast<unsigned>(Color),
			              pRect->left, pRect->top, pRect->right, pRect->bottom, srcLen, pString);
		}
		return DrawCachedW(pSprite, wbuf, wlen, pRect, Format, Color);
	}

	INT STDMETHODCALLTYPE DrawTextW(void *pSprite, LPCWSTR pString, INT Count, LPRECT pRect, DWORD Format, D3DCOLOR Color) override
	{
		if (!g_cfg.fontAtlas || !pString || !pRect ||
		    (Format & (DT_RTLREADING | DT_END_ELLIPSIS | DT_PATH_ELLIPSIS)) != 0) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback("flagsW", Format);
			if (IsSimDumpActive()) {
				DebugDumpLine("  SIM FONT DrawTextW spr=%d fmt=0x%X col=0x%08X path=REAL",
				              pSprite ? 1 : 0, static_cast<unsigned>(Format), static_cast<unsigned>(Color));
			}
			return SafeFallbackW(pSprite, pString, Count, pRect, Format, Color);
		}
		const size_t maxLen = (Count < 0) ? 513u : static_cast<size_t>(Count);
		const int wlen = static_cast<int>(wcsnlen(pString, maxLen));
		if (wlen == 0) return 0;
		if (wlen < 0 || wlen > 512) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback("len512W", 0u);
			return SafeFallbackW(pSprite, pString, Count, pRect, Format, Color);
		}
		if (IsSimDumpActive()) {
			DebugDumpLine("  SIM FONT DrawTextW spr=%d fmt=0x%X col=0x%08X rc=(%ld,%ld,%ld,%ld) wlen=%d path=FAST",
			              pSprite ? 1 : 0, static_cast<unsigned>(Format), static_cast<unsigned>(Color),
			              pRect->left, pRect->top, pRect->right, pRect->bottom, wlen);
		}
		return DrawCachedW(pSprite, pString, wlen, pRect, Format, Color);
	}

private:
	INT SafeFallbackA(void *pSprite, LPCSTR str, INT cnt, LPRECT rc, DWORD fmt, D3DCOLOR col)
	{
		if (!m_real || m_realFailed || !IsFontFallbackVaSafe())
			return m_lineHeight;
		bool faulted = false;
		const INT res = CallRealDrawTextASeh(m_real, pSprite, str, cnt, rc, fmt, col, m_lineHeight, faulted);
		if (faulted) {
			m_realFailed = true;
			LogInfo("FontAtlas: native ID3DXFont::DrawTextA faulted under low VA -> suppressing further native fallbacks");
		}
		return res;
	}

	INT SafeFallbackW(void *pSprite, LPCWSTR str, INT cnt, LPRECT rc, DWORD fmt, D3DCOLOR col)
	{
		if (!m_real || m_realFailed || !IsFontFallbackVaSafe())
			return m_lineHeight;
		bool faulted = false;
		const INT res = CallRealDrawTextWSeh(m_real, pSprite, str, cnt, rc, fmt, col, m_lineHeight, faulted);
		if (faulted) {
			m_realFailed = true;
			LogInfo("FontAtlas: native ID3DXFont::DrawTextW faulted under low VA -> suppressing further native fallbacks");
		}
		return res;
	}

	INT DrawSampTextA(void *sprite, LPCSTR text, INT count, LPRECT rect, DWORD format, D3DCOLOR color)
	{
		const int inputLength = count < 0 ? -1 : static_cast<int>(strnlen(text, static_cast<size_t>(count)));
		if (!inputLength) return 0;
		wchar_t shortText[257];
		wchar_t *wide = shortText;
		int length = DecodeSampText(text, inputLength, wide, 256);
		if (!length && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
			const int required = DecodeSampText(text, inputLength, nullptr, 0);
			if (required <= 0) return 0;
			m_wideText.resize(static_cast<size_t>(required) + 1u);
			wide = m_wideText.data();
			length = DecodeSampText(text, inputLength, wide, required);
		}
		if (length <= 0) return 0;
		if (inputLength < 0) --length;
		wide[length] = L'\0';
		return DrawTextW(sprite, wide, length, rect, format, color);
	}

	INT DrawCachedW(void *pSprite, const wchar_t *str, int len, LPRECT rc, DWORD fmt, D3DCOLOR col)
	{
		const bool allowPrefix = (fmt & DT_NOPREFIX) == 0;
		const bool hidePrefix  = (fmt & DT_HIDEPREFIX) != 0;
		const bool singleLine  = (fmt & DT_SINGLELINE) != 0;
		constexpr int kMaxLines = 32;
		struct LineSpan { int startIdx, count, width; };
		LineSpan lines[kMaxLines];
		int lineCnt = 0;
		int maxLineW = 0;
		int curLineStart = 0, curLineW = 0;
		int gCnt = 0;
		bool endedWithNewline = false;
		wchar_t drawChars[516]{};
		GlyphInfo gSnap[516]{};
		IDirect3DTexture9 *atlasTex = nullptr;
		const char *fbReason = nullptr;

		m_core->Lock();
		m_core->ConsumeInvalidationLocked();
		m_core->BeginBatchLocked();
		for (int i = 0; i < len; ++i) {
			const wchar_t c = str[i];
			if (c == L'\t') { fbReason = "tab"; break; }
			if (c == L'\r') continue;
			if (c == L'\n') {
				if (singleLine) continue;
				if (lineCnt >= kMaxLines - 1) { fbReason = "multiline"; break; }
				lines[lineCnt++] = { curLineStart, gCnt - curLineStart, curLineW };
				if (curLineW > maxLineW) maxLineW = curLineW;
				curLineStart = gCnt;
				curLineW = 0;
				endedWithNewline = true;
				continue;
			}
			endedWithNewline = false;
			wchar_t drawCh = c;
			if (allowPrefix && c == L'&') {
				if (i + 1 < len && str[i + 1] == L'&') {
					++i; // "&&" -> single literal '&'
				} else if (hidePrefix || i + 1 >= len || str[i + 1] == L' ') {
					continue; // non-underlined prefix stripped by DrawTextW
				} else {
					fbReason = "ampPrefix";
					break;
				}
			}
			const GlyphInfo *g = m_core->GetOrRasterizeGlyphLocked(m_real, drawCh);
			if (!g) { fbReason = "noGlyph"; break; }
			drawChars[gCnt++] = drawCh;
			curLineW += g->advance;
		}
		if (!fbReason) {
			if (!m_core->FlushPendingBatchLocked()) {
				fbReason = "noGlyph";
			} else {
				// Snapshot after final Flush/GrowAtlas so rescaled UVs & srcRects are exact.
				for (int i = 0; i < gCnt; ++i) {
					const GlyphInfo *g = m_core->FindGlyphLocked(drawChars[i]);
					if (!g) { fbReason = "noGlyph"; break; }
					gSnap[i] = *g;
				}
				atlasTex = m_core->AtlasTexLocked();
			}
		} else {
			m_core->RollbackPendingBatchLocked();
		}
		m_core->Unlock();

		if (fbReason) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback(fbReason, 0u);
			return SafeFallbackW(pSprite, str, len, rc, fmt, col);
		}

		// Match D3DX9: a trailing '\n' terminates the current line without adding a phantom blank line.
		if (!endedWithNewline || lineCnt == 0) {
			lines[lineCnt++] = { curLineStart, gCnt - curLineStart, curLineW };
			if (curLineW > maxLineW) maxLineW = curLineW;
		}
		const int totalH = lineCnt * m_lineHeight;

		// If DT_WORDBREAK is requested (without DT_SINGLELINE) and any line overflows rc width, defer to real D3DX for wrapping.
		if (!singleLine && (fmt & DT_WORDBREAK) != 0 && rc->right > rc->left && maxLineW > (rc->right - rc->left)) {
			Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
			if (IsDebugSessionActive()) DebugSessionRecordFontFallback("wordbreak", 0u);
			return SafeFallbackW(pSprite, str, len, rc, fmt, col);
		}

		// Match D3DX9 ID3DXFont::DrawText (d3dx9_25 & d3dx9_43): DT_VCENTER and DT_BOTTOM apply to both
		// single-line and multi-line text (e.g. SA-MP SetObjectMaterialText), and return bottom - origTop.
		const int origTop = rc->top;
		int baseY = origTop;
		if (fmt & DT_VCENTER)
			baseY = origTop + ((rc->bottom - origTop) - totalH) / 2;
		else if (fmt & DT_BOTTOM)
			baseY = rc->bottom - totalH;
		const int retH = (baseY + totalH) - origTop;

		auto lineStartX = [&](int w) -> int {
			if (fmt & DT_CENTER) return rc->left + ((rc->right - rc->left) - w) / 2;
			if (fmt & DT_RIGHT)  return rc->right - w;
			return rc->left;
		};

		// DT_CALCRECT: compute exact aligned bounding rect matching D3DX9 (including DT_CENTER/DT_RIGHT/DT_VCENTER/DT_BOTTOM)
		// without ever touching TextShaping.dll.
		if (fmt & DT_CALCRECT) {
			const int outLeft = lineStartX(maxLineW);
			rc->left   = outLeft;
			rc->right  = outLeft + maxLineW;
			rc->top    = baseY;
			rc->bottom = baseY + totalH;
			Diag().fontFast.fetch_add(1u, std::memory_order_relaxed);
			return retH;
		}

		// If caller wants clipping against rc and the text actually overflows rc, defer to real D3DX.
		if ((fmt & DT_NOCLIP) == 0) {
			bool overflows = (rc->bottom > rc->top && (baseY < rc->top || baseY + totalH > rc->bottom));
			if (!overflows && rc->right > rc->left) {
				for (int li = 0; li < lineCnt; ++li) {
					const int lx = lineStartX(lines[li].width);
					if (lx < rc->left || lx + lines[li].width > rc->right) { overflows = true; break; }
				}
			}
			if (overflows) {
				Diag().fontReal.fetch_add(1u, std::memory_order_relaxed);
				if (IsDebugSessionActive()) DebugSessionRecordFontFallback("clip", 0u);
				return SafeFallbackW(pSprite, str, len, rc, fmt, col);
			}
		}

		// Native ID3DXSprite path: batches all glyphs directly into the caller's sprite with exact
		// transforms, alpha blending, and Z-order, completely bypassing Uniscribe / TextShaping.dll!
		if (pSprite != nullptr) {
			auto *spr = static_cast<ID3DXSpriteRaw *>(pSprite);
			for (int li = 0; li < lineCnt; ++li) {
				int penX = lineStartX(lines[li].width);
				const int penY = baseY + li * m_lineHeight;
				for (int k = 0; k < lines[li].count; ++k) {
					const GlyphInfo &g = gSnap[lines[li].startIdx + k];
					if (g.hasPixels && atlasTex) {
						const D3DXVec3 pos{
							static_cast<float>(penX + g.bearingX),
							static_cast<float>(penY + g.bearingY),
							0.0f
						};
						spr->Draw(atlasTex, &g.srcRect, nullptr, &pos, col);
					}
					penX += g.advance;
				}
			}
			Diag().fontFast.fetch_add(1u, std::memory_order_relaxed);
			return retH;
		}

		m_verts.clear();
		m_indices.clear();
		for (int li = 0; li < lineCnt; ++li) {
			int penX = lineStartX(lines[li].width);
			const int penY = baseY + li * m_lineHeight;
			for (int k = 0; k < lines[li].count; ++k) {
				const GlyphInfo &g = gSnap[lines[li].startIdx + k];
				if (g.hasPixels) {
					// D3D9 RHW pixel corners sit at -0.5 so VsFfpRHW (+0.5) lands on exact 1:1 texel centers.
					const float x0 = static_cast<float>(penX + g.bearingX) - 0.5f;
					const float y0 = static_cast<float>(penY + g.bearingY) - 0.5f;
					const float x1 = x0 + static_cast<float>(g.w);
					const float y1 = y0 + static_cast<float>(g.h);
					const uint16_t base = static_cast<uint16_t>(m_verts.size());
					m_verts.push_back({ x0, y0, 0.0f, 1.0f, col, g.u0, g.v0 });
					m_verts.push_back({ x1, y0, 0.0f, 1.0f, col, g.u1, g.v0 });
					m_verts.push_back({ x1, y1, 0.0f, 1.0f, col, g.u1, g.v1 });
					m_verts.push_back({ x0, y1, 0.0f, 1.0f, col, g.u0, g.v1 });
					m_indices.push_back(base + 0); m_indices.push_back(base + 1); m_indices.push_back(base + 2);
					m_indices.push_back(base + 0); m_indices.push_back(base + 2); m_indices.push_back(base + 3);
				}
				penX += g.advance;
			}
		}
		if (m_verts.empty() || !atlasTex)
			return retH;
		Diag().fontFast.fetch_add(1u, std::memory_order_relaxed);

		// Preserve all D3D9 states touched by glyph quad batch (including VDecl, BlendOp, Stencil, Scissor, Samplers).
		IDirect3DBaseTexture9       *oldTex  = nullptr;
		IDirect3DVertexShader9      *oldVs   = nullptr;
		IDirect3DPixelShader9       *oldPs   = nullptr;
		IDirect3DVertexDeclaration9 *oldDecl = nullptr;
		IDirect3DVertexBuffer9      *oldVb0  = nullptr;
		IDirect3DIndexBuffer9       *oldIb   = nullptr;
		UINT oldVbOff0 = 0, oldVbStr0 = 0;
		DWORD oldFvf = 0, oldAb = 0, oldSrc = 0, oldDst = 0, oldBop = 0, oldSepAb = 0, oldSrcA = 0, oldDstA = 0, oldCwe = 0;
		DWORD oldZe = 0, oldZw = 0, oldSt = 0, oldAt = 0, oldCull = 0, oldFog = 0, oldLight = 0;
		DWORD oldMin = 0, oldMag = 0, oldMip = 0, oldAu = 0, oldAv = 0;
		DWORD oldCop0 = 0, oldCa1 = 0, oldCa2 = 0, oldAop0 = 0, oldAa1 = 0, oldAa2 = 0, oldCop1 = 0, oldAop1 = 0;
		DWORD oldTci0 = 0, oldTtf0 = 0;
		m_dev->GetTexture(0, &oldTex);
		m_dev->GetVertexShader(&oldVs);
		m_dev->GetPixelShader(&oldPs);
		m_dev->GetVertexDeclaration(&oldDecl);
		m_dev->GetStreamSource(0, &oldVb0, &oldVbOff0, &oldVbStr0);
		m_dev->GetIndices(&oldIb);
		m_dev->GetFVF(&oldFvf);
		m_dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &oldAb);
		m_dev->GetRenderState(D3DRS_SRCBLEND, &oldSrc);
		m_dev->GetRenderState(D3DRS_DESTBLEND, &oldDst);
		m_dev->GetRenderState(D3DRS_BLENDOP, &oldBop);
		m_dev->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &oldSepAb);
		m_dev->GetRenderState(D3DRS_SRCBLENDALPHA, &oldSrcA);
		m_dev->GetRenderState(D3DRS_DESTBLENDALPHA, &oldDstA);
		m_dev->GetRenderState(D3DRS_COLORWRITEENABLE, &oldCwe);
		m_dev->GetRenderState(D3DRS_ZENABLE, &oldZe);
		m_dev->GetRenderState(D3DRS_ZWRITEENABLE, &oldZw);
		m_dev->GetRenderState(D3DRS_STENCILENABLE, &oldSt);
		m_dev->GetRenderState(D3DRS_ALPHATESTENABLE, &oldAt);
		m_dev->GetRenderState(D3DRS_CULLMODE, &oldCull);
		m_dev->GetRenderState(D3DRS_FOGENABLE, &oldFog);
		m_dev->GetRenderState(D3DRS_LIGHTING, &oldLight);
		m_dev->GetSamplerState(0, D3DSAMP_MINFILTER, &oldMin);
		m_dev->GetSamplerState(0, D3DSAMP_MAGFILTER, &oldMag);
		m_dev->GetSamplerState(0, D3DSAMP_MIPFILTER, &oldMip);
		m_dev->GetSamplerState(0, D3DSAMP_ADDRESSU, &oldAu);
		m_dev->GetSamplerState(0, D3DSAMP_ADDRESSV, &oldAv);
		m_dev->GetTextureStageState(0, D3DTSS_COLOROP, &oldCop0);
		m_dev->GetTextureStageState(0, D3DTSS_COLORARG1, &oldCa1);
		m_dev->GetTextureStageState(0, D3DTSS_COLORARG2, &oldCa2);
		m_dev->GetTextureStageState(0, D3DTSS_ALPHAOP, &oldAop0);
		m_dev->GetTextureStageState(0, D3DTSS_ALPHAARG1, &oldAa1);
		m_dev->GetTextureStageState(0, D3DTSS_ALPHAARG2, &oldAa2);
		m_dev->GetTextureStageState(0, D3DTSS_TEXCOORDINDEX, &oldTci0);
		m_dev->GetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, &oldTtf0);
		m_dev->GetTextureStageState(1, D3DTSS_COLOROP, &oldCop1);
		m_dev->GetTextureStageState(1, D3DTSS_ALPHAOP, &oldAop1);

		m_dev->SetVertexShader(nullptr);
		m_dev->SetPixelShader(nullptr);
		m_dev->SetTexture(0, atlasTex);
		m_dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_POINT);
		m_dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
		m_dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
		m_dev->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
		m_dev->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
		m_dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
		m_dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
		m_dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
		m_dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
		m_dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
		m_dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
		m_dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
		m_dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
		m_dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
		m_dev->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
		m_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
		m_dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
		m_dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
		m_dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
		// Keep destination alpha intact on transparent offscreen RTs (SetObjectMaterialText) and inherit caller scissor.
		m_dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
		m_dev->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
		m_dev->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
		m_dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xFu);
		m_dev->SetRenderState(D3DRS_ZENABLE, FALSE);
		m_dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
		m_dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
		m_dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
		m_dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		m_dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
		m_dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		m_dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
		m_dev->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0,
		                              static_cast<UINT>(m_verts.size()),
		                              static_cast<UINT>(m_indices.size() / 3u),
		                              m_indices.data(), D3DFMT_INDEX16,
		                              m_verts.data(), sizeof(TextVert));

		m_dev->SetTextureStageState(1, D3DTSS_ALPHAOP, oldAop1);
		m_dev->SetTextureStageState(1, D3DTSS_COLOROP, oldCop1);
		m_dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, oldTtf0);
		m_dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, oldTci0);
		m_dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, oldAa2);
		m_dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, oldAa1);
		m_dev->SetTextureStageState(0, D3DTSS_ALPHAOP, oldAop0);
		m_dev->SetTextureStageState(0, D3DTSS_COLORARG2, oldCa2);
		m_dev->SetTextureStageState(0, D3DTSS_COLORARG1, oldCa1);
		m_dev->SetTextureStageState(0, D3DTSS_COLOROP, oldCop0);
		m_dev->SetSamplerState(0, D3DSAMP_ADDRESSV, oldAv);
		m_dev->SetSamplerState(0, D3DSAMP_ADDRESSU, oldAu);
		m_dev->SetSamplerState(0, D3DSAMP_MIPFILTER, oldMip);
		m_dev->SetSamplerState(0, D3DSAMP_MAGFILTER, oldMag);
		m_dev->SetSamplerState(0, D3DSAMP_MINFILTER, oldMin);
		m_dev->SetRenderState(D3DRS_LIGHTING, oldLight);
		m_dev->SetRenderState(D3DRS_FOGENABLE, oldFog);
		m_dev->SetRenderState(D3DRS_CULLMODE, oldCull);
		m_dev->SetRenderState(D3DRS_ALPHATESTENABLE, oldAt);
		m_dev->SetRenderState(D3DRS_STENCILENABLE, oldSt);
		m_dev->SetRenderState(D3DRS_ZWRITEENABLE, oldZw);
		m_dev->SetRenderState(D3DRS_ZENABLE, oldZe);
		m_dev->SetRenderState(D3DRS_COLORWRITEENABLE, oldCwe);
		m_dev->SetRenderState(D3DRS_DESTBLENDALPHA, oldDstA);
		m_dev->SetRenderState(D3DRS_SRCBLENDALPHA, oldSrcA);
		m_dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, oldSepAb);
		m_dev->SetRenderState(D3DRS_BLENDOP, oldBop);
		m_dev->SetRenderState(D3DRS_DESTBLEND, oldDst);
		m_dev->SetRenderState(D3DRS_SRCBLEND, oldSrc);
		m_dev->SetRenderState(D3DRS_ALPHABLENDENABLE, oldAb);
		if (oldDecl) {
			m_dev->SetVertexDeclaration(oldDecl);
			oldDecl->Release();
		} else if (oldFvf) {
			m_dev->SetFVF(oldFvf);
		} else {
			m_dev->SetVertexDeclaration(nullptr);
		}
		m_dev->SetStreamSource(0, oldVb0, oldVbOff0, oldVbStr0);
		m_dev->SetIndices(oldIb);
		m_dev->SetVertexShader(oldVs);
		m_dev->SetPixelShader(oldPs);
		m_dev->SetTexture(0, oldTex);
		if (oldVb0) oldVb0->Release();
		if (oldIb)  oldIb->Release();
		if (oldTex) oldTex->Release();
		if (oldVs)  oldVs->Release();
		if (oldPs)  oldPs->Release();
		return retH;
	}

	volatile LONG                  m_ref = 1;
	IDirect3DDevice9              *m_dev;
	ID3DXFontRaw                  *m_real;
	bool                           m_sampFont;
	bool                           m_realFailed    = false;
	bool                           m_lostDevice    = false;
	bool                           m_canReturnReal = false;
	size_t                         m_realSlot      = 0u;
	uint32_t                       m_realMips      = 0u;
	FontAtlasKey                   m_returnKey{};
	int                            m_lineHeight = 16;
	std::shared_ptr<FontAtlasCore> m_core;
	std::vector<TextVert>          m_verts;
	std::vector<uint16_t>          m_indices;
	std::vector<wchar_t>           m_wideText;
};

using CreateFontAFn    = HRESULT(WINAPI *)(IDirect3DDevice9 *, INT, UINT, UINT, UINT, BOOL, DWORD, DWORD, DWORD, DWORD, LPCSTR, ID3DXFontRaw **);
using CreateFontWFn    = HRESULT(WINAPI *)(IDirect3DDevice9 *, INT, UINT, UINT, UINT, BOOL, DWORD, DWORD, DWORD, DWORD, LPCWSTR, ID3DXFontRaw **);
using CreateFontIndAFn = HRESULT(WINAPI *)(IDirect3DDevice9 *, const D3DXFontDescA *, ID3DXFontRaw **);
using CreateFontIndWFn = HRESULT(WINAPI *)(IDirect3DDevice9 *, const D3DXFontDescW *, ID3DXFontRaw **);

SRWLOCK           g_sampFontLock   = SRWLOCK_INIT;
SampWorldFontSpec g_sampWorldFont{};
int32_t           g_lastMainFontH  = 0;
uint32_t          g_lastMainFontW  = 0;
uint32_t          g_lastMainFontCnt = 0;
wchar_t           g_lastMainFace[32] = {};
thread_local int  g_sampFontCreateDepth = 0;

bool IsAddressInModule(const void *addr, HMODULE mod)
{
	if (!addr || !mod) return false;
	HMODULE fm = nullptr;
	if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
	                        static_cast<LPCSTR>(addr), &fm))
		return false;
	return fm == mod;
}

HMODULE GetSampModule()
{
	HMODULE hSamp = GetModuleHandleA("samp.dll");
	if (!hSamp) hSamp = GetModuleHandleA("azmp.dll");
	return hSamp;
}

bool IsCallReturnSite(const void *addr)
{
	const auto *p = static_cast<const uint8_t *>(addr);
	__try {
		if (p[-5] == 0xE8u) return true;
		if (p[-6] == 0xFFu && p[-5] == 0x15u) return true;
		if (p[-2] == 0xFFu && ((p[-1] & 0xF8u) == 0xD0u || (p[-1] & 0xF8u) == 0x10u)) return true;
		if (p[-3] == 0xFFu && (p[-2] & 0xF8u) == 0x50u) return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	return false;
}

bool IsCallerSampDll(HMODULE d3dxMod, const void *retAddr, void *retAddrSlot)
{
	if (g_sampFontCreateDepth > 0) return true;
	HMODULE hSamp = GetSampModule();
	if (!hSamp) return false;
	if (IsAddressInModule(retAddr, hSamp)) return true;
	if (!d3dxMod || !retAddrSlot || !IsAddressInModule(retAddr, d3dxMod))
		return false;
	const auto *tib = reinterpret_cast<const NT_TIB *>(NtCurrentTeb());
	const uintptr_t stackBase  = tib ? reinterpret_cast<uintptr_t>(tib->StackBase) : 0u;
	const uintptr_t stackLimit = tib ? reinterpret_cast<uintptr_t>(tib->StackLimit) : 0u;
	const auto *sp = static_cast<const uintptr_t *>(retAddrSlot);
	__try {
		for (size_t i = 1u; i <= 40u; ++i) {
			const uintptr_t slotAddr = reinterpret_cast<uintptr_t>(sp + i);
			if (slotAddr < stackLimit || slotAddr + sizeof(uintptr_t) > stackBase) break;
			const void *cand = reinterpret_cast<const void *>(sp[i]);
			if (IsAddressInModule(cand, hSamp) && reinterpret_cast<uintptr_t>(cand) >= reinterpret_cast<uintptr_t>(hSamp) + 0x1000u && IsCallReturnSite(cand))
				return true;
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
	return false;
}

void ObserveSampFontCreate(int32_t height, uint32_t width, uint32_t weight, uint32_t mipLevels,
                           BOOL italic, BYTE charSet, BYTE quality, BYTE pitchAndFamily,
                           const wchar_t *faceW, const char *faceAForLog)
{
	if (width != 0u || height < 4 || height > 48 || mipLevels != 1u ||
	    quality != ANTIALIASED_QUALITY || charSet == SYMBOL_CHARSET ||
	    !faceW || faceW[0] == L'\0' || _wcsnicmp(faceW, L"GTAWEAP", 7) == 0) {
		return;
	}
	bool captured = false;
	AcquireSRWLockExclusive(&g_sampFontLock);
	if (g_lastMainFontCnt >= 2u && g_lastMainFontH == height + 2 && g_lastMainFontW == weight &&
	    _wcsicmp(g_lastMainFace, faceW) == 0) {
		g_sampWorldFont.lfHeight       = height;
		g_sampWorldFont.weight         = weight;
		g_sampWorldFont.italic         = italic ? 1u : 0u;
		g_sampWorldFont.charSet        = charSet;
		g_sampWorldFont.quality        = quality;
		g_sampWorldFont.pitchAndFamily = pitchAndFamily;
		wcsncpy_s(g_sampWorldFont.faceName, faceW, _TRUNCATE);
		++g_sampWorldFont.generation;
		g_lastMainFontH   = 0;
		g_lastMainFontCnt = 0;
		captured = true;
	} else if (g_lastMainFontH == height && g_lastMainFontW == weight &&
	           _wcsicmp(g_lastMainFace, faceW) == 0) {
		++g_lastMainFontCnt;
	} else {
		g_lastMainFontH   = height;
		g_lastMainFontW   = weight;
		g_lastMainFontCnt = 1u;
		wcsncpy_s(g_lastMainFace, faceW, _TRUNCATE);
	}
	ReleaseSRWLockExclusive(&g_sampFontLock);
	if (captured) {
		LogInfo("FontAtlas: captured SA-MP world font ('%s', lfHeight=%d, weight=%u)",
		        faceAForLog ? faceAForLog : "Arial", height, weight);
	}
}

FontAtlasKey BuildFontKeyFromDescW(const void *dev, const D3DXFontDescW &d)
{
	FontAtlasKey k{};
	k.dev             = dev;
	k.height          = d.Height;
	k.width           = d.Width;
	k.weight          = d.Weight;
	k.italic          = d.Italic ? 1u : 0u;
	k.charSet         = d.CharSet;
	k.outputPrecision = d.OutputPrecision;
	k.quality         = d.Quality;
	k.pitchAndFamily  = d.PitchAndFamily;
	NormalizeFontFaceLower(k.faceName, d.FaceName);
	return k;
}

constexpr size_t kMaxFontDllSlots = 8u;
HMODULE          g_hookedFontMods[kMaxFontDllSlots] = {};
CreateFontAFn    g_origCreateFontA[kMaxFontDllSlots] = {};
CreateFontWFn    g_origCreateFontW[kMaxFontDllSlots] = {};
CreateFontIndAFn g_origCreateFontIndA[kMaxFontDllSlots] = {};
CreateFontIndWFn g_origCreateFontIndW[kMaxFontDllSlots] = {};
size_t           g_hookedFontModCount = 0;

template <size_t Slot>
HRESULT WINAPI hkCreateFontA(IDirect3DDevice9 *dev, INT h, UINT w, UINT weight, UINT mips, BOOL italic,
                             DWORD charSet, DWORD outPrec, DWORD quality, DWORD pitchFam, LPCSTR face, ID3DXFontRaw **pp)
{
	const bool fromSamp = IsAddressInModule(_ReturnAddress(), GetSampModule());
	if (fromSamp) ++g_sampFontCreateDepth;
	const HRESULT hr = g_origCreateFontA[Slot](dev, h, w, weight, mips, italic, charSet, outPrec, quality, pitchFam, face, pp);
	if (fromSamp) --g_sampFontCreateDepth;
	return hr;
}

template <size_t Slot>
HRESULT WINAPI hkCreateFontW(IDirect3DDevice9 *dev, INT h, UINT w, UINT weight, UINT mips, BOOL italic,
                             DWORD charSet, DWORD outPrec, DWORD quality, DWORD pitchFam, LPCWSTR face, ID3DXFontRaw **pp)
{
	const bool fromSamp = IsAddressInModule(_ReturnAddress(), GetSampModule());
	if (fromSamp) ++g_sampFontCreateDepth;
	const HRESULT hr = g_origCreateFontW[Slot](dev, h, w, weight, mips, italic, charSet, outPrec, quality, pitchFam, face, pp);
	if (fromSamp) --g_sampFontCreateDepth;
	return hr;
}

template <size_t Slot>
HRESULT WINAPI hkCreateFontIndirectA(IDirect3DDevice9 *dev, const D3DXFontDescA *desc, ID3DXFontRaw **pp)
{
	// LF_FACESIZE bytes of ANSI never need more than LF_FACESIZE wide units, but the terminating null
	// does not fit in a 32-unit buffer: passing -1 there made the call fail and left the name empty, and
	// an empty face name means the driver picks the default font without a word in the log.
	wchar_t faceW[64]{};
	if (desc)
		CodePageToWide(desc->FaceName, CP_ACP, faceW, 64);
	const bool fromSamp = desc && IsCallerSampDll(g_hookedFontMods[Slot], _ReturnAddress(), _AddressOfReturnAddress());
	const bool bypass   = (!g_cfg.fontAtlas && !fromSamp) ||
	                      (desc && (desc->CharSet == SYMBOL_CHARSET || _strnicmp(desc->FaceName, "GTAWEAP", 7) == 0));
	FontAtlasKey key{};
	const FontAtlasKey *keyPtr = nullptr;
	IDirect3DDevice9 *cacheDev = (!bypass && desc && pp) ? ResolveFontAtlasCacheDevice(dev) : nullptr;
	if (cacheDev) {
		D3DXFontDescW dw{ desc->Height, desc->Width, desc->Weight, desc->MipLevels, desc->Italic,
		                  desc->CharSet, desc->OutputPrecision, desc->Quality, desc->PitchAndFamily, {} };
		wcsncpy_s(dw.FaceName, faceW, _TRUNCATE);
		key = BuildFontKeyFromDescW(cacheDev, dw);
		keyPtr = &key;
		if (ID3DXFontRaw *borrowed = BorrowCachedRealFont(key, Slot, dev, desc->MipLevels)) {
			if (fromSamp) {
				ObserveSampFontCreate(desc->Height, desc->Width, desc->Weight, desc->MipLevels,
				                      desc->Italic, desc->CharSet, desc->Quality, desc->PitchAndFamily,
				                      faceW, desc->FaceName);
			}
			*pp = new ProxyID3DXFont(dev, borrowed, fromSamp, keyPtr, cacheDev, Slot, desc->MipLevels, true);
			borrowed->Release();
			return D3D_OK;
		}
	}
	ID3DXFontRaw *real = nullptr;
	const HRESULT hr = g_origCreateFontIndA[Slot](dev, desc, &real);
	if (FAILED(hr) || !real || !pp) {
		if (pp) *pp = real;
		return hr;
	}
	if (fromSamp) {
		ObserveSampFontCreate(desc->Height, desc->Width, desc->Weight, desc->MipLevels,
		                      desc->Italic, desc->CharSet, desc->Quality, desc->PitchAndFamily,
		                      faceW, desc->FaceName);
	}
	if (bypass) {
		*pp = real;
		return D3D_OK;
	}
	*pp = new ProxyID3DXFont(dev, real, fromSamp, keyPtr, cacheDev, Slot, desc ? desc->MipLevels : 0u, keyPtr != nullptr);
	real->Release();
	return D3D_OK;
}

template <size_t Slot>
HRESULT WINAPI hkCreateFontIndirectW(IDirect3DDevice9 *dev, const D3DXFontDescW *desc, ID3DXFontRaw **pp)
{
	const bool fromSamp = desc && IsCallerSampDll(g_hookedFontMods[Slot], _ReturnAddress(), _AddressOfReturnAddress());
	const bool bypass   = (!g_cfg.fontAtlas && !fromSamp) ||
	                      (desc && (desc->CharSet == SYMBOL_CHARSET || _wcsnicmp(desc->FaceName, L"GTAWEAP", 7) == 0));
	FontAtlasKey key{};
	const FontAtlasKey *keyPtr = nullptr;
	IDirect3DDevice9 *cacheDev = (!bypass && desc && pp) ? ResolveFontAtlasCacheDevice(dev) : nullptr;
	if (cacheDev) {
		key = BuildFontKeyFromDescW(cacheDev, *desc);
		keyPtr = &key;
		if (ID3DXFontRaw *borrowed = BorrowCachedRealFont(key, Slot, dev, desc->MipLevels)) {
			if (fromSamp) {
				char faceA[32]{};
				WideCharToMultiByte(CP_ACP, 0, desc->FaceName, -1, faceA, 32, nullptr, nullptr);
				faceA[31] = '\0';
				ObserveSampFontCreate(desc->Height, desc->Width, desc->Weight, desc->MipLevels,
				                      desc->Italic, desc->CharSet, desc->Quality, desc->PitchAndFamily,
				                      desc->FaceName, faceA);
			}
			*pp = new ProxyID3DXFont(dev, borrowed, fromSamp, keyPtr, cacheDev, Slot, desc->MipLevels, true);
			borrowed->Release();
			return D3D_OK;
		}
	}
	ID3DXFontRaw *real = nullptr;
	const HRESULT hr = g_origCreateFontIndW[Slot](dev, desc, &real);
	if (FAILED(hr) || !real || !pp) {
		if (pp) *pp = real;
		return hr;
	}
	if (fromSamp) {
		char faceA[32]{};
		WideCharToMultiByte(CP_ACP, 0, desc->FaceName, -1, faceA, 32, nullptr, nullptr);
		faceA[31] = '\0';
		ObserveSampFontCreate(desc->Height, desc->Width, desc->Weight, desc->MipLevels,
		                      desc->Italic, desc->CharSet, desc->Quality, desc->PitchAndFamily,
		                      desc->FaceName, faceA);
	}
	if (bypass) {
		*pp = real;
		return D3D_OK;
	}
	*pp = new ProxyID3DXFont(dev, real, fromSamp, keyPtr, cacheDev, Slot, desc ? desc->MipLevels : 0u, keyPtr != nullptr);
	real->Release();
	return D3D_OK;
}

struct D3DXProjVec3 { float x, y, z; };
using D3DXVec3ProjectFn = D3DXProjVec3 *(WINAPI *)(D3DXProjVec3 *, const D3DXProjVec3 *, const D3DVIEWPORT9 *, const D3DMATRIX *, const D3DMATRIX *, const D3DMATRIX *);
D3DXVec3ProjectFn g_origVec3Project[kMaxFontDllSlots] = {};
std::atomic<FontAtlasScreenAnchorFn> g_screenAnchorFn{ nullptr };

template <size_t Slot>
D3DXProjVec3 *WINAPI hkVec3Project(D3DXProjVec3 *pOut, const D3DXProjVec3 *pV, const D3DVIEWPORT9 *pVp,
                                   const D3DMATRIX *pProj, const D3DMATRIX *pView, const D3DMATRIX *pWorld)
{
	D3DXProjVec3 *ret = g_origVec3Project[Slot](pOut, pV, pVp, pProj, pView, pWorld);
	if (ret && pV && pProj && pView && fabsf(pProj->_34) > 0.5f && fabsf(pProj->_44) < 0.5f &&
	    (!pVp || (pVp->Width >= 320u && pVp->Height >= 240u)) &&
	    isfinite(ret->x) && isfinite(ret->y) && isfinite(ret->z) && ret->z > 1e-4f && ret->z < 1.0f) {
		float wx = pV->x, wy = pV->y, wz = pV->z;
		if (pWorld) {
			wx = pV->x * pWorld->_11 + pV->y * pWorld->_21 + pV->z * pWorld->_31 + pWorld->_41;
			wy = pV->x * pWorld->_12 + pV->y * pWorld->_22 + pV->z * pWorld->_32 + pWorld->_42;
			wz = pV->x * pWorld->_13 + pV->y * pWorld->_23 + pV->z * pWorld->_33 + pWorld->_43;
		}
		const float clipW = (wx * pView->_13 + wy * pView->_23 + wz * pView->_33 + pView->_43) * pProj->_34;
		if (isfinite(wx) && isfinite(wy) && isfinite(wz) && isfinite(clipW) && clipW > 0.35f) {
			if (auto fn = g_screenAnchorFn.load(std::memory_order_acquire))
				fn(wx, wy, wz, ret->x, ret->y, clipW);
		}
	}
	return ret;
}

void *const kVec3ProjThunks[kMaxFontDllSlots] = {
	reinterpret_cast<void *>(&hkVec3Project<0>), reinterpret_cast<void *>(&hkVec3Project<1>), reinterpret_cast<void *>(&hkVec3Project<2>), reinterpret_cast<void *>(&hkVec3Project<3>),
	reinterpret_cast<void *>(&hkVec3Project<4>), reinterpret_cast<void *>(&hkVec3Project<5>), reinterpret_cast<void *>(&hkVec3Project<6>), reinterpret_cast<void *>(&hkVec3Project<7>),
};
void *const kFontCreateThunksA[kMaxFontDllSlots] = {
	reinterpret_cast<void *>(&hkCreateFontA<0>), reinterpret_cast<void *>(&hkCreateFontA<1>), reinterpret_cast<void *>(&hkCreateFontA<2>), reinterpret_cast<void *>(&hkCreateFontA<3>),
	reinterpret_cast<void *>(&hkCreateFontA<4>), reinterpret_cast<void *>(&hkCreateFontA<5>), reinterpret_cast<void *>(&hkCreateFontA<6>), reinterpret_cast<void *>(&hkCreateFontA<7>),
};
void *const kFontCreateThunksW[kMaxFontDllSlots] = {
	reinterpret_cast<void *>(&hkCreateFontW<0>), reinterpret_cast<void *>(&hkCreateFontW<1>), reinterpret_cast<void *>(&hkCreateFontW<2>), reinterpret_cast<void *>(&hkCreateFontW<3>),
	reinterpret_cast<void *>(&hkCreateFontW<4>), reinterpret_cast<void *>(&hkCreateFontW<5>), reinterpret_cast<void *>(&hkCreateFontW<6>), reinterpret_cast<void *>(&hkCreateFontW<7>),
};
void *const kFontThunksA[kMaxFontDllSlots] = {
	reinterpret_cast<void *>(&hkCreateFontIndirectA<0>), reinterpret_cast<void *>(&hkCreateFontIndirectA<1>), reinterpret_cast<void *>(&hkCreateFontIndirectA<2>), reinterpret_cast<void *>(&hkCreateFontIndirectA<3>),
	reinterpret_cast<void *>(&hkCreateFontIndirectA<4>), reinterpret_cast<void *>(&hkCreateFontIndirectA<5>), reinterpret_cast<void *>(&hkCreateFontIndirectA<6>), reinterpret_cast<void *>(&hkCreateFontIndirectA<7>),
};
void *const kFontThunksW[kMaxFontDllSlots] = {
	reinterpret_cast<void *>(&hkCreateFontIndirectW<0>), reinterpret_cast<void *>(&hkCreateFontIndirectW<1>), reinterpret_cast<void *>(&hkCreateFontIndirectW<2>), reinterpret_cast<void *>(&hkCreateFontIndirectW<3>),
	reinterpret_cast<void *>(&hkCreateFontIndirectW<4>), reinterpret_cast<void *>(&hkCreateFontIndirectW<5>), reinterpret_cast<void *>(&hkCreateFontIndirectW<6>), reinterpret_cast<void *>(&hkCreateFontIndirectW<7>),
};

} // namespace

void ObserveFontAtlasDeviceProbe(const void *devPtr) noexcept
{
	if (t_fontDevProbeArmed && !t_fontDevProbeResult)
		t_fontDevProbeResult = devPtr;
}

void RegisterFontAtlasCacheDevice(const void *devPtr)
{
	if (!devPtr) return;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	g_registeredCacheDevs.insert(devPtr);
	ReleaseSRWLockExclusive(&g_fontCacheLock);
}

void UnregisterFontAtlasCacheDevice(const void *devPtr)
{
	if (!devPtr) return;
	std::vector<std::shared_ptr<FontAtlasCore>> doomed;
	std::vector<ID3DXFontRaw *> doomedReals;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	g_registeredCacheDevs.erase(devPtr);
	for (auto it = g_fontCacheDevAliases.begin(); it != g_fontCacheDevAliases.end(); ) {
		if (it->second == devPtr) it = g_fontCacheDevAliases.erase(it);
		else ++it;
	}
	size_t write = 0;
	for (size_t i = 0; i < g_fontAtlasCache.size(); ++i) {
		if (g_fontAtlasCache[i].key.dev == devPtr) {
			if (g_fontAtlasCache[i].idleReal) doomedReals.push_back(g_fontAtlasCache[i].idleReal);
			doomed.push_back(std::move(g_fontAtlasCache[i].core));
		} else {
			if (write != i) g_fontAtlasCache[write] = std::move(g_fontAtlasCache[i]);
			++write;
		}
	}
	g_fontAtlasCache.resize(write);
	g_fontCacheActiveCount.store(static_cast<uint32_t>(g_fontAtlasCache.size()), std::memory_order_release);
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	for (auto *r : doomedReals) r->Release();
	doomed.clear();
}

void InvalidateFontAtlasCache(const void *devPtr)
{
	std::vector<std::shared_ptr<FontAtlasCore>> doomed;
	std::vector<ID3DXFontRaw *> doomedReals;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	size_t write = 0;
	for (size_t i = 0; i < g_fontAtlasCache.size(); ++i) {
		if (!devPtr || g_fontAtlasCache[i].key.dev == devPtr) {
			if (g_fontAtlasCache[i].core) g_fontAtlasCache[i].core->MarkInvalidated();
			if (g_fontAtlasCache[i].idleReal) doomedReals.push_back(g_fontAtlasCache[i].idleReal);
			doomed.push_back(std::move(g_fontAtlasCache[i].core));
		} else {
			if (write != i) g_fontAtlasCache[write] = std::move(g_fontAtlasCache[i]);
			++write;
		}
	}
	g_fontAtlasCache.resize(write);
	g_fontCacheActiveCount.store(static_cast<uint32_t>(g_fontAtlasCache.size()), std::memory_order_release);
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	for (auto *r : doomedReals) r->Release();
	doomed.clear();
	if (!devPtr) g_sharedGlyphDib.ReleaseAll();
}

void TrimIdleFontAtlasCache(const void *devPtr)
{
	if (g_fontCacheActiveCount.load(std::memory_order_acquire) == 0u) return;
	std::vector<std::shared_ptr<FontAtlasCore>> doomed;
	std::vector<ID3DXFontRaw *> doomedReals;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	size_t write = 0;
	for (size_t i = 0; i < g_fontAtlasCache.size(); ++i) {
		const bool matchDev = (!devPtr || g_fontAtlasCache[i].key.dev == devPtr);
		if (matchDev && g_fontAtlasCache[i].core.use_count() == 1) {
			if (g_fontAtlasCache[i].idleReal) doomedReals.push_back(g_fontAtlasCache[i].idleReal);
			doomed.push_back(std::move(g_fontAtlasCache[i].core));
		} else {
			if (write != i) g_fontAtlasCache[write] = std::move(g_fontAtlasCache[i]);
			++write;
		}
	}
	g_fontAtlasCache.resize(write);
	g_fontCacheActiveCount.store(static_cast<uint32_t>(g_fontAtlasCache.size()), std::memory_order_release);
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	for (auto *r : doomedReals) r->Release();
	doomed.clear();
}

void ReleaseFontAtlasCacheIfOnlyRefs(const void *devPtr, uint32_t remainingRefs)
{
	if (!devPtr || g_fontCacheActiveCount.load(std::memory_order_acquire) == 0u) return;
	std::vector<std::shared_ptr<FontAtlasCore>> doomed;
	std::vector<ID3DXFontRaw *> doomedReals;
	AcquireSRWLockExclusive(&g_fontCacheLock);
	uint32_t idleRefs = 0u;
	bool hasLiveShared = false;
	for (const auto &e : g_fontAtlasCache) {
		if (e.key.dev != devPtr || !e.core) continue;
		if (e.core.use_count() > 1) { hasLiveShared = true; break; }
		if (e.core->HasLiveAtlasTex()) ++idleRefs;
		if (e.idleReal) ++idleRefs;
	}
	if (!hasLiveShared && idleRefs > 0u && remainingRefs <= idleRefs) {
		size_t write = 0;
		for (size_t i = 0; i < g_fontAtlasCache.size(); ++i) {
			if (g_fontAtlasCache[i].key.dev == devPtr && g_fontAtlasCache[i].core.use_count() == 1) {
				if (g_fontAtlasCache[i].idleReal) doomedReals.push_back(g_fontAtlasCache[i].idleReal);
				doomed.push_back(std::move(g_fontAtlasCache[i].core));
			} else {
				if (write != i) g_fontAtlasCache[write] = std::move(g_fontAtlasCache[i]);
				++write;
			}
		}
		g_fontAtlasCache.resize(write);
		g_fontCacheActiveCount.store(static_cast<uint32_t>(g_fontAtlasCache.size()), std::memory_order_release);
	}
	ReleaseSRWLockExclusive(&g_fontCacheLock);
	// Release outside lock: final D11Texture9/ID3DXFont::Release drops ProxyD3D11Device9::m_ref to 0 cleanly.
	for (auto *r : doomedReals) r->Release();
	doomed.clear();
}

void HookD3DX9FontExports(HMODULE hD3DX)
{
	if (!hD3DX) return;
	for (size_t i = 0; i < g_hookedFontModCount; ++i) {
		if (g_hookedFontMods[i] == hD3DX)
			return;
	}
	if (g_hookedFontModCount >= kMaxFontDllSlots)
		return;
	const size_t slot = g_hookedFontModCount++;
	g_hookedFontMods[slot] = hD3DX;
	PatchExportJump5(hD3DX, "D3DXCreateFontA", kFontCreateThunksA[slot],
	                 reinterpret_cast<void **>(&g_origCreateFontA[slot]));
	PatchExportJump5(hD3DX, "D3DXCreateFontW", kFontCreateThunksW[slot],
	                 reinterpret_cast<void **>(&g_origCreateFontW[slot]));
	if (PatchExportJump5(hD3DX, "D3DXCreateFontIndirectA", kFontThunksA[slot],
	                     reinterpret_cast<void **>(&g_origCreateFontIndA[slot]))) {
		LogInfo("FontAtlas: hooked D3DXCreateFontIndirectA (slot=%zu mod=%p)", slot, static_cast<void *>(hD3DX));
	}
	if (PatchExportJump5(hD3DX, "D3DXCreateFontIndirectW", kFontThunksW[slot],
	                     reinterpret_cast<void **>(&g_origCreateFontIndW[slot]))) {
		LogInfo("FontAtlas: hooked D3DXCreateFontIndirectW (slot=%zu mod=%p)", slot, static_cast<void *>(hD3DX));
	}
	if (PatchExportJump5(hD3DX, "D3DXVec3Project", kVec3ProjThunks[slot],
	                     reinterpret_cast<void **>(&g_origVec3Project[slot]))) {
		LogInfo("World2DAnchors: hooked D3DXVec3Project (slot=%zu mod=%p)", slot, static_cast<void *>(hD3DX));
	}
}

void SetFontAtlasScreenAnchorCallback(FontAtlasScreenAnchorFn fn)
{
	g_screenAnchorFn.store(fn, std::memory_order_release);
}

bool GetSampWorldFontSpec(SampWorldFontSpec &out)
{
	AcquireSRWLockShared(&g_sampFontLock);
	out = g_sampWorldFont;
	ReleaseSRWLockShared(&g_sampFontLock);
	return out.generation != 0u;
}

} // namespace mc::gfx
