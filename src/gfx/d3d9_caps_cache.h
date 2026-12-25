// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>

#include "caps_query_table.h"

namespace mc::gfx {

class D3D9CapsCache;

// The device only holds IDirect3D9, so Reset and device-loss recovery reach the live cache through this hook.
inline D3D9CapsCache *&ActiveD3D9CapsCachePtr() noexcept
{
	static D3D9CapsCache *active = nullptr;
	return active;
}

// Thread-safe immutable adapter/format capability cache for ProxyDirect3D9.
// Eliminates repeated d3d9.dll -> kernel round-trips when d3dx9_*.dll creates textures or fonts (#258 / #398209).
class D3D9CapsCache {
public:
	D3D9CapsCache() noexcept { ActiveD3D9CapsCachePtr() = this; }
	~D3D9CapsCache() noexcept { if (ActiveD3D9CapsCachePtr() == this) ActiveD3D9CapsCachePtr() = nullptr; }
	D3D9CapsCache(const D3D9CapsCache &) = delete;
	D3D9CapsCache &operator=(const D3D9CapsCache &) = delete;

	// Reset / device-loss recovery drops adapter-level answers as well: after a TDR the driver can come back
	// with fewer formats or MSAA levels, and a stale "yes" makes the game recreate resources that now fail.
	void Invalidate() noexcept
	{
		AcquireSRWLockExclusive(&m_lock);
		m_capsCount = 0u;
		for (auto &f : m_formats) f.valid = false;
		m_queries.Clear();
		ReleaseSRWLockExclusive(&m_lock);
	}

	template <class QueryFn>
	HRESULT GetDeviceCaps(UINT adapter, D3DDEVTYPE devType, D3DCAPS9 *outCaps, QueryFn &&query)
	{
		if (!outCaps) return query(adapter, devType, nullptr);
		AcquireSRWLockShared(&m_lock);
		for (uint32_t i = 0; i < m_capsCount; ++i) {
			if (m_caps[i].adapter == adapter && m_caps[i].devType == devType) {
				const HRESULT hr = m_caps[i].hr;
				if (SUCCEEDED(hr)) *outCaps = m_caps[i].caps;
				ReleaseSRWLockShared(&m_lock);
				return hr;
			}
		}
		ReleaseSRWLockShared(&m_lock);

		D3DCAPS9 caps{};
		const HRESULT hr = query(adapter, devType, &caps);
		if (SUCCEEDED(hr)) {
			caps.Caps2 |= D3DCAPS2_FULLSCREENGAMMA;
			*outCaps = caps;
		}
		AcquireSRWLockExclusive(&m_lock);
		bool exists = false;
		for (uint32_t i = 0; i < m_capsCount; ++i) {
			if (m_caps[i].adapter == adapter && m_caps[i].devType == devType) {
				exists = true;
				break;
			}
		}
		if (!exists && m_capsCount < kMaxCapsEntries)
			m_caps[m_capsCount++] = { adapter, devType, hr, caps };
		ReleaseSRWLockExclusive(&m_lock);
		return hr;
	}

	template <class QueryFn>
	HRESULT CheckDeviceFormat(UINT adapter, D3DDEVTYPE devType, D3DFORMAT adapterFmt, DWORD usage,
	                          D3DRESOURCETYPE rType, D3DFORMAT checkFmt, QueryFn &&query)
	{
		const uint32_t idx = HashFormatKey(adapter, devType, adapterFmt, usage, rType, checkFmt) & (kFormatSlots - 1u);
		AcquireSRWLockShared(&m_lock);
		const FormatEntry &e = m_formats[idx];
		if (e.valid && e.adapter == adapter && e.devType == devType && e.adapterFmt == adapterFmt &&
		    e.usage == usage && e.rType == rType && e.checkFmt == checkFmt) {
			const HRESULT hr = e.hr;
			ReleaseSRWLockShared(&m_lock);
			return hr;
		}
		ReleaseSRWLockShared(&m_lock);

		const HRESULT hr = query(adapter, devType, adapterFmt, usage, rType, checkFmt);
		AcquireSRWLockExclusive(&m_lock);
		m_formats[idx] = { true, adapter, devType, adapterFmt, usage, rType, checkFmt, hr };
		ReleaseSRWLockExclusive(&m_lock);
		return hr;
	}

	// CheckDeviceMultiSampleType / CheckDeviceFormatConversion / CheckDepthStencilMatch: same idea as the two
	// caches above, but keyed by the full argument tuple (a mod asking per texture must not hit d3d9.dll).
	static bool IsCacheableCapsHr(HRESULT hr) noexcept
	{
		return SUCCEEDED(hr) || hr == D3DERR_NOTAVAILABLE || hr == D3DERR_INVALIDCALL;
	}

	template <class QueryFn>
	HRESULT CheckDeviceMultiSampleType(UINT adapter, D3DDEVTYPE devType, D3DFORMAT surfaceFmt, BOOL windowed,
	                                   D3DMULTISAMPLE_TYPE msType, DWORD *qualityLevels, QueryFn &&query)
	{
		const CapsQueryKey key{ 0u, adapter, static_cast<uint32_t>(devType), static_cast<uint32_t>(surfaceFmt),
		                        windowed ? 1u : 0u, static_cast<uint32_t>(msType) };
		AcquireSRWLockShared(&m_lock);
		CapsQueryResult cached{};
		const bool hit = m_queries.Find(key, cached);
		ReleaseSRWLockShared(&m_lock);
		if (hit) {
			const HRESULT cachedHr = static_cast<HRESULT>(cached.hr);
			if (SUCCEEDED(cachedHr) && qualityLevels) *qualityLevels = cached.quality;
			return cachedHr;
		}
		DWORD levels = 0u;
		const HRESULT hr = query(adapter, devType, surfaceFmt, windowed, msType, &levels);
		if (IsCacheableCapsHr(hr)) {
			AcquireSRWLockExclusive(&m_lock);
			m_queries.Insert(key, CapsQueryResult{ static_cast<int32_t>(hr), SUCCEEDED(hr) ? levels : 0u });
			ReleaseSRWLockExclusive(&m_lock);
		}
		if (SUCCEEDED(hr) && qualityLevels) *qualityLevels = levels;
		return hr;
	}

	template <class QueryFn>
	HRESULT CheckDeviceFormatConversion(UINT adapter, D3DDEVTYPE devType, D3DFORMAT srcFmt, D3DFORMAT dstFmt, QueryFn &&query)
	{
		const CapsQueryKey key{ 1u, adapter, static_cast<uint32_t>(devType), static_cast<uint32_t>(srcFmt),
		                        static_cast<uint32_t>(dstFmt), 0u };
		AcquireSRWLockShared(&m_lock);
		CapsQueryResult cached{};
		const bool hit = m_queries.Find(key, cached);
		ReleaseSRWLockShared(&m_lock);
		if (hit) return static_cast<HRESULT>(cached.hr);
		const HRESULT hr = query(adapter, devType, srcFmt, dstFmt);
		if (IsCacheableCapsHr(hr)) {
			AcquireSRWLockExclusive(&m_lock);
			m_queries.Insert(key, CapsQueryResult{ static_cast<int32_t>(hr), 0u });
			ReleaseSRWLockExclusive(&m_lock);
		}
		return hr;
	}

	template <class QueryFn>
	HRESULT CheckDepthStencilMatch(UINT adapter, D3DDEVTYPE devType, D3DFORMAT adapterFmt, D3DFORMAT rtFmt,
	                               D3DFORMAT dsFmt, QueryFn &&query)
	{
		const CapsQueryKey key{ 2u, adapter, static_cast<uint32_t>(devType), static_cast<uint32_t>(adapterFmt),
		                        static_cast<uint32_t>(rtFmt), static_cast<uint32_t>(dsFmt) };
		AcquireSRWLockShared(&m_lock);
		CapsQueryResult cached{};
		const bool hit = m_queries.Find(key, cached);
		ReleaseSRWLockShared(&m_lock);
		if (hit) return static_cast<HRESULT>(cached.hr);
		const HRESULT hr = query(adapter, devType, adapterFmt, rtFmt, dsFmt);
		if (IsCacheableCapsHr(hr)) {
			AcquireSRWLockExclusive(&m_lock);
			m_queries.Insert(key, CapsQueryResult{ static_cast<int32_t>(hr), 0u });
			ReleaseSRWLockExclusive(&m_lock);
		}
		return hr;
	}

private:
	static constexpr uint32_t kMaxCapsEntries = 8u;
	static constexpr uint32_t kFormatSlots    = 128u;

	struct CapsEntry {
		UINT       adapter;
		D3DDEVTYPE devType;
		HRESULT    hr;
		D3DCAPS9   caps;
	};

	struct FormatEntry {
		bool            valid;
		UINT            adapter;
		D3DDEVTYPE      devType;
		D3DFORMAT       adapterFmt;
		DWORD           usage;
		D3DRESOURCETYPE rType;
		D3DFORMAT       checkFmt;
		HRESULT         hr;
	};

	static uint32_t HashFormatKey(UINT adapter, D3DDEVTYPE devType, D3DFORMAT adapterFmt, DWORD usage,
	                              D3DRESOURCETYPE rType, D3DFORMAT checkFmt) noexcept
	{
		uint32_t h = 2166136261u;
		auto mix = [&](uint32_t v) { h ^= v; h *= 16777619u; };
		mix(adapter);
		mix(static_cast<uint32_t>(devType));
		mix(static_cast<uint32_t>(adapterFmt));
		mix(usage);
		mix(static_cast<uint32_t>(rType));
		mix(static_cast<uint32_t>(checkFmt));
		h ^= h >> 16u;
		return h;
	}

	SRWLOCK     m_lock      = SRWLOCK_INIT;
	uint32_t    m_capsCount = 0;
	CapsEntry   m_caps[kMaxCapsEntries]{};
	FormatEntry m_formats[kFormatSlots]{};
	CapsQueryTable m_queries;
};

inline void InvalidateActiveD3D9CapsCache() noexcept
{
	if (D3D9CapsCache *active = ActiveD3D9CapsCachePtr()) active->Invalidate();
}

// Per-device cached D3DCAPS9 snapshot invalidated on Reset / device-loss recovery.
class DeviceCapsCache {
public:
	void Invalidate() noexcept
	{
		AcquireSRWLockExclusive(&m_lock);
		m_valid = false;
		ReleaseSRWLockExclusive(&m_lock);
	}

	template <class FillFn>
	HRESULT Get(D3DCAPS9 *out, FillFn &&fill)
	{
		if (!out) return D3DERR_INVALIDCALL;
		AcquireSRWLockShared(&m_lock);
		if (m_valid) {
			*out = m_caps;
			ReleaseSRWLockShared(&m_lock);
			return D3D_OK;
		}
		ReleaseSRWLockShared(&m_lock);

		D3DCAPS9 fresh{};
		const HRESULT hr = fill(fresh);
		if (FAILED(hr)) return hr;
		*out = fresh;
		AcquireSRWLockExclusive(&m_lock);
		m_caps  = fresh;
		m_valid = true;
		ReleaseSRWLockExclusive(&m_lock);
		return D3D_OK;
	}

private:
	SRWLOCK  m_lock  = SRWLOCK_INIT;
	bool     m_valid = false;
	D3DCAPS9 m_caps{};
};

} // namespace mc::gfx
