// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/debug_diag.h"
#include <algorithm>
#include <atomic>
#include <d3d11.h>
#include <utility>
#include <vector>

namespace mc::gfx {

// A map load can miss the reuse pool hundreds of times before any texture retires.
// Only prepare descriptors previously requested in a burst, never game pixels or context work.
class MapTextureReserve {
public:
	MapTextureReserve() = default;
	MapTextureReserve(const MapTextureReserve &) = delete;
	MapTextureReserve &operator=(const MapTextureReserve &) = delete;
	~MapTextureReserve() { Stop(); }

	static bool Supported(ID3D11Device *dev, bool heavyCustomMap, bool virtualGpu, unsigned vramMb,
	                      unsigned sharedMb = 0u)
	{
		const bool memOk = (vramMb >= 1792u) || (vramMb <= 512u && sharedMb >= 2048u);
		if (!dev || !heavyCustomMap || virtualGpu || !memOk ||
		    (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) return false;
		D3D11_FEATURE_DATA_THREADING threading{};
		return SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &threading, sizeof(threading))) &&
		       threading.DriverConcurrentCreates;
	}

	// Pause and drain the GPU texture reserve only under critical 32-bit VA exhaustion (< critThresholdMb),
	// not on soft VA trims (~450-550 MB free) which are normal on Arizona/custom maps (#469/#520081).
	static constexpr bool ShouldDisableForVa(bool wantTrimPools, uint32_t freeVaMb, uint32_t critThresholdMb)
	{
		return wantTrimPools && freeVaMb > 0u && freeVaMb < critThresholdMb;
	}

	// Resume background pre-warming with 64 MB hysteresis once 32-bit VA recovers after a brief dip (#469/#521704).
	static constexpr bool ShouldResumeForVa(uint32_t freeVaMb, uint32_t critThresholdMb)
	{
		return freeVaMb >= critThresholdMb + 64u;
	}

	static constexpr unsigned kMaxBins = 96u;
	static constexpr unsigned kMaxOverflow = 32u;
	static constexpr unsigned kBatch = 1024u;

	bool Start(ID3D11Device *dev, unsigned budgetPages = 256u, unsigned maxBins = 16u, unsigned maxDim = 512u)
	{
		if (m_work || m_disabled.load(std::memory_order_acquire) || !dev || (dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) return false;
		m_budgetPages = (budgetPages >= 64u) ? budgetPages : 256u;
		m_freePages   = m_budgetPages;
		m_binCount    = (std::clamp)(maxBins, 4u, kMaxBins);
		m_maxDim      = (maxDim >= 1024u) ? 1024u : 512u;
		m_work = CreateThreadpoolWork(&Fill, this, nullptr);
		if (!m_work) return false;
		m_device = dev;
		dev->AddRef();
		return true;
	}

	void Stop()
	{
		if (!m_work) return;
		m_fatalDisabled.store(true, std::memory_order_release);
		m_disabled.store(true, std::memory_order_release);
		WaitForThreadpoolWorkCallbacks(m_work, TRUE);
		CloseThreadpoolWork(m_work);
		m_work = nullptr;
		Clear();
		m_device->Release();
		m_device = nullptr;
	}

	// [SimThread] A busy worker, empty bin or unsupported description uses normal creation.
	static bool IsSupportedFormat(DXGI_FORMAT fmt)
	{
		return fmt == DXGI_FORMAT_BC1_UNORM || fmt == DXGI_FORMAT_BC2_UNORM || fmt == DXGI_FORMAT_BC3_UNORM ||
		       fmt == DXGI_FORMAT_B8G8R8A8_UNORM || fmt == DXGI_FORMAT_B8G8R8X8_UNORM;
	}

	MapReserveResult Take(const D3D11_TEXTURE2D_DESC &td, ID3D11Texture2D *&tex, ID3D11ShaderResourceView *&srv,
	                      ID3D11ShaderResourceView *&mip0)
	{
		if (!m_work || m_disabled.load(std::memory_order_acquire)) return MapReserveResult::Unavailable;
		const bool isBc = (td.Format == DXGI_FORMAT_BC1_UNORM || td.Format == DXGI_FORMAT_BC2_UNORM ||
		                   td.Format == DXGI_FORMAT_BC3_UNORM);
		const bool bindOk = (td.BindFlags == D3D11_BIND_SHADER_RESOURCE) ||
		                    (!isBc && td.BindFlags == (D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET));
		const bool isPow2 = td.Width && td.Height &&
		                    ((td.Width & (td.Width - 1u)) == 0u) && ((td.Height & (td.Height - 1u)) == 0u);
		// Keep one-off non-pow2 uncompressed UI/plate banners (e.g. 377x85, 512x118, #258/#458498) out of
		// the reserve bins while allowing repeating pow2 BGRA8 textures including 2x2 (#258/#459727).
		const bool dimOk = isBc ? (((td.Width | td.Height) & 3u) == 0u) : isPow2;
		if (!IsSupportedFormat(td.Format) || !bindOk ||
		    td.MiscFlags || td.Usage != D3D11_USAGE_DEFAULT ||
		    td.ArraySize != 1 || td.CPUAccessFlags || td.SampleDesc.Count != 1 || td.SampleDesc.Quality ||
		    !td.Width || !td.Height || td.Width > m_maxDim || td.Height > m_maxDim || !td.MipLevels ||
		    !dimOk) return MapReserveResult::Unsupported;
		if (!TryAcquireSRWLockExclusive(&m_lock)) return MapReserveResult::Contended;
		const auto result = m_disabled.load(std::memory_order_acquire) ? MapReserveResult::Unavailable
		                                                                : TakeLocked(td, tex, srv, mip0);
		ReleaseSRWLockExclusive(&m_lock);
		return result;
	}

	unsigned Hits() const { return m_hits; }

	// [SimThread] Pre-register high-frequency compressed streaming shapes so the first EndFrame()
	// warms them asynchronously on the background worker during boot before the first map burst (#258).
	void Seed(const D3D11_TEXTURE2D_DESC &td, unsigned count)
	{
		if (!m_work || !count || m_disabled.load(std::memory_order_acquire)) return;
		if (!IsSupportedFormat(td.Format) || td.Usage != D3D11_USAGE_DEFAULT ||
		    td.ArraySize != 1 || td.CPUAccessFlags || td.SampleDesc.Count != 1 || td.SampleDesc.Quality ||
		    !td.Width || !td.Height || td.Width > m_maxDim || td.Height > m_maxDim || !td.MipLevels)
			return;
		AcquireSRWLockExclusive(&m_lock);
		if (!m_disabled.load(std::memory_order_acquire)) {
			Bin *available = nullptr, *match = nullptr;
			for (unsigned i = 0; i < m_binCount; ++i) {
				auto &bin = m_bins[i];
				if (&bin == m_replace.victim) continue;
				if (SameShape(bin.desc, td)) { match = &bin; break; }
				if (!bin.desc.Width && !available) available = &bin;
			}
			if (!match && available) {
				match = available;
				match->desc = td;
			}
			if (match) {
				match->lastUse = ++m_lastUse;
				Grow(*match, (std::min)(count, kBatch));
				if (match->ready < match->goal) m_dirty = true;
			}
		}
		ReleaseSRWLockExclusive(&m_lock);
	}

	// [SimThread] Publish demand after submission, outside the burst that measured it.
	void EndFrame(bool trim, bool allowResume = false)
	{
		if (!m_work) return;
		if (trim) m_disabled.store(true, std::memory_order_release);
		const bool wantResume = !trim && allowResume && m_disabled.load(std::memory_order_acquire) &&
		                        !m_fatalDisabled.load(std::memory_order_acquire);
		if ((!m_dirty && !trim && !wantResume) || !TryAcquireSRWLockExclusive(&m_lock)) {
			if (trim) m_dirty = true;
			return;
		}
		if (wantResume && !m_busy && !m_fatalDisabled.load(std::memory_order_acquire)) {
			m_disabled.store(false, std::memory_order_release);
			m_dirty = false;
			ReleaseSRWLockExclusive(&m_lock);
			return;
		}
		m_dirty = false;
		bool need = m_disabled.load(std::memory_order_acquire);
		if (need && m_busy) {
			ReleaseSRWLockExclusive(&m_lock);
			return;
		}
		if (!need) need = PublishDemand();
		const bool launch = need && !m_busy;
		if (launch) m_busy = true;
		ReleaseSRWLockExclusive(&m_lock);
		if (launch) SubmitThreadpoolWork(m_work);
	}

private:
	struct Entry {
		ID3D11Texture2D *tex = nullptr;
		ID3D11ShaderResourceView *srv = nullptr, *mip0 = nullptr;

		void Release()
		{
			if (mip0) mip0->Release();
			if (srv) srv->Release();
			if (tex) tex->Release();
			*this = {};
		}
	};

	struct Bin {
		D3D11_TEXTURE2D_DESC desc{};
		std::vector<Entry> entries;
		unsigned ready = 0, demand = 0, goal = 0;
		uint64_t lastUse = 0;
	};
	struct Demand {
		D3D11_TEXTURE2D_DESC desc{};
		unsigned count = 0;
	};
	struct Replacement {
		Bin *victim = nullptr, *target = nullptr;
		Demand demand{};
	};

	static bool SameShape(const D3D11_TEXTURE2D_DESC &a, const D3D11_TEXTURE2D_DESC &b)
	{
		return a.Width == b.Width && a.Height == b.Height && a.MipLevels == b.MipLevels &&
		       a.Format == b.Format && a.BindFlags == b.BindFlags;
	}

	static unsigned Pages(const D3D11_TEXTURE2D_DESC &td)
	{
		// Charge in exact ceiling 64 KiB chunks including room for mip levels across BC1/BC2/BC3/BGRA8.
		unsigned bytes = td.Width * td.Height * 4u;
		if (td.Format == DXGI_FORMAT_BC1_UNORM) bytes = (td.Width * td.Height) / 2u;
		else if (td.Format == DXGI_FORMAT_BC2_UNORM || td.Format == DXGI_FORMAT_BC3_UNORM) bytes = td.Width * td.Height;
		const unsigned total = bytes + (td.MipLevels > 1 ? bytes / 3u : 0u);
		return (std::max)(1u, (total + 65535u) / 65536u);
	}

	void Grow(Bin &bin, unsigned goal)
	{
		const unsigned pages = Pages(bin.desc);
		// Cap per-bin stock on larger textures while allowing dense compressed map tiles (e.g. 512x512 BC1 m1 = 2 pages,
		// Arizona CR single-frame bursts up to ~890 textures, #258/#451064/#498529) and 512x512 BGRA8 sign bursts.
		const unsigned maxForShape = (pages >= 32u) ? 8u : ((pages >= 16u) ? 32u : ((pages >= 8u) ? 64u : ((pages >= 4u) ? 512u : kBatch)));
		const unsigned targetGoal = (std::min)(goal, maxForShape);
		if (targetGoal <= bin.goal) return;
		const unsigned added = (std::min)(targetGoal - bin.goal, m_freePages / pages);
		if (!added) return;
		const unsigned nextGoal = bin.goal + added;
		if (bin.entries.size() < nextGoal) bin.entries.resize(nextGoal);
		m_freePages -= added * pages;
		bin.goal = nextGoal;
	}

	MapReserveResult TakeLocked(const D3D11_TEXTURE2D_DESC &td, ID3D11Texture2D *&tex,
	                            ID3D11ShaderResourceView *&srv, ID3D11ShaderResourceView *&mip0)
	{
		Bin *available = nullptr, *match = nullptr;
		for (unsigned i = 0; i < m_binCount; ++i) {
			auto &bin = m_bins[i];
			if (&bin == m_replace.victim) continue;
			if (SameShape(bin.desc, td)) { match = &bin; break; }
			if (!bin.desc.Width && !available) available = &bin;
		}
		if (!match && m_replace.victim && SameShape(m_replace.demand.desc, td)) return MapReserveResult::NoSlot;
		m_dirty = true;
		if (!match) {
			if (!available) {
				for (auto &d : m_overflow) {
					if (!d.count) { d = {td, 1}; break; }
					if (SameShape(d.desc, td)) { if (d.count < kBatch) ++d.count; break; }
				}
				return MapReserveResult::NoSlot;
			}
			match = available;
			match->desc = td;
		}
		match->lastUse = ++m_lastUse;
		if (match->demand < kBatch) ++match->demand;
		if (!match->ready)
			return !match->goal && m_freePages < Pages(td) ? MapReserveResult::Budget : MapReserveResult::Empty;
		auto &entry = match->entries[--match->ready];
		tex = entry.tex;
		srv = entry.srv;
		mip0 = entry.mip0;
		entry = {};
		++m_hits;
		return MapReserveResult::Ready;
	}

	bool PublishDemand()
	{
		bool need = false;
		Bin *cold = nullptr, *target = nullptr;
		Demand waiting{};
		for (unsigned i = 0; i < m_binCount; ++i) {
			auto &bin = m_bins[i];
			if (&bin == m_replace.victim) continue;
			if (bin.demand >= 2) {
				// Scale proactively whenever a bin empties under a burst (including cold first bursts >= 8
				// and exact goal exhaustion, #258/#462017/#463344: 72 -> 213 512x512 DXT1 CR burst):
				// compact <= 4-page shapes scale 3x on heavy bursts (>= 32) and 2x on medium bursts (>= 8).
				const bool exhausted = !bin.ready && ((bin.goal && bin.demand >= bin.goal) || (!bin.goal && bin.demand >= 8u));
				const unsigned scale = exhausted ? ((bin.demand >= 32u && Pages(bin.desc) <= 4u) ? 3u : 2u) : 1u;
				const unsigned desired = (scale > 1u) ? (std::min)(kBatch, bin.demand * scale) : bin.demand;
				Grow(bin, desired);
				if (bin.goal < bin.demand && bin.demand > waiting.count) {
					waiting = {bin.desc, bin.demand};
					target = &bin;
				}
			}
			if (bin.goal && !bin.demand && (!cold || bin.lastUse < cold->lastUse)) cold = &bin;
			if (bin.ready < bin.goal) need = true;
		}
		for (auto &d : m_overflow) {
			if (d.count >= 2 && d.count > waiting.count) {
				waiting = d;
				target = nullptr;
			}
			d = {};
		}
		if (!m_replace.victim && !target && waiting.count && Pages(waiting.desc) <= m_freePages)
			for (unsigned i = 0; i < m_binCount; ++i) {
				auto &bin = m_bins[i];
				if (!bin.goal && bin.demand < 2) {
					bin.desc = waiting.desc;
					bin.lastUse = ++m_lastUse;
					Grow(bin, waiting.count);
					waiting = {};
					need = true;
					break;
				}
			}
		// Only reclaim idle capacity in response to repeated demand we could not serve.
		if (!m_replace.victim && cold && waiting.count)
			m_replace = {cold, target ? target : cold, waiting};
		for (unsigned i = 0; i < m_binCount; ++i) {
			auto &bin = m_bins[i];
			bin.demand = 0;
			if (!bin.goal && &bin != m_replace.victim && &bin != m_replace.target) bin.desc = {};
		}
		return need || m_replace.victim;
	}

	bool Create(const D3D11_TEXTURE2D_DESC &td, Entry &out)
	{
		if (FAILED(m_device->CreateTexture2D(&td, nullptr, &out.tex))) return false;
		D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
		sd.Format = td.Format;
		sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		sd.Texture2D.MipLevels = td.MipLevels;
		if (FAILED(m_device->CreateShaderResourceView(out.tex, &sd, &out.srv))) return false;
		if (td.MipLevels == 1) return true;
		sd.Texture2D.MipLevels = 1;
		return SUCCEEDED(m_device->CreateShaderResourceView(out.tex, &sd, &out.mip0));
	}

	void Clear()
	{
		for (unsigned i = 0; i < m_binCount; ++i) {
			while (m_bins[i].ready) m_bins[i].entries[--m_bins[i].ready].Release();
			m_bins[i].entries.clear();
		}
	}

	static void CALLBACK Fill(PTP_CALLBACK_INSTANCE, void *context, PTP_WORK)
	{
		auto &self = *static_cast<MapTextureReserve *>(context);
		for (;;) {
			Bin *request = nullptr;
			AcquireSRWLockExclusive(&self.m_lock);
			if (self.m_replace.victim && !self.m_disabled.load(std::memory_order_acquire)) {
				const auto replacement = self.m_replace;
				auto &victim = *replacement.victim;
				Bin retired = std::move(victim);
				victim = {};
				ReleaseSRWLockExclusive(&self.m_lock);
				while (retired.ready) retired.entries[--retired.ready].Release();
				AcquireSRWLockExclusive(&self.m_lock);
				self.m_freePages += retired.goal * Pages(retired.desc);
				if (!self.m_disabled.load(std::memory_order_acquire)) {
					auto &target = *replacement.target;
					target.desc = replacement.demand.desc;
					target.lastUse = ++self.m_lastUse;
					self.Grow(target, replacement.demand.count);
				}
				self.m_replace = {};
				ReleaseSRWLockExclusive(&self.m_lock);
				continue;
			}
			if (!self.m_disabled.load(std::memory_order_acquire)) {
				for (unsigned i = 0; i < self.m_binCount; ++i) {
					auto &b = self.m_bins[i];
					if (b.ready < b.goal && (!request || b.lastUse > request->lastUse)) request = &b;
				}
			}
			if (!request) {
				if (self.m_disabled.load(std::memory_order_acquire)) {
					std::vector<Entry> toRelease;
					for (unsigned i = 0; i < self.m_binCount; ++i) {
						auto &b = self.m_bins[i];
						while (b.ready) toRelease.push_back(b.entries[--b.ready]);
						b.entries.clear();
						b.goal = 0u;
						b.demand = 0u;
						b.desc = {};
					}
					for (auto &d : self.m_overflow) d = {};
					self.m_replace = {};
					self.m_freePages = self.m_budgetPages;
					self.m_busy = false;
					ReleaseSRWLockExclusive(&self.m_lock);
					for (auto &e : toRelease) e.Release();
					return;
				}
				self.m_busy = false;
			}
			ReleaseSRWLockExclusive(&self.m_lock);
			if (!request) return;
			Entry entry;
			if (!self.Create(request->desc, entry)) {
				entry.Release();
				self.m_fatalDisabled.store(true, std::memory_order_release);
				self.m_disabled.store(true, std::memory_order_release);
				continue;
			}
			AcquireSRWLockExclusive(&self.m_lock);
			request->entries[request->ready++] = entry;
			ReleaseSRWLockExclusive(&self.m_lock);
		}
	}

	ID3D11Device *m_device = nullptr; // [WorkerRO] Retained until work stops.
	PTP_WORK m_work = nullptr; // [SimThread]
	std::atomic<bool> m_disabled{false}; // [SimThread, Worker]
	std::atomic<bool> m_fatalDisabled{false}; // [SimThread, Worker] Permanent stop or CreateTexture2D failure.
	unsigned m_budgetPages = 256; // [SimThread/WorkerRO after Start] Initial budget restored after VA pause drain.
	unsigned m_freePages = 256; // [m_lock] 64 KiB pages of estimated GPU storage.
	unsigned m_binCount = 16;   // [SimThread/WorkerRO after Start] Active descriptor bin slots.
	unsigned m_maxDim = 512;    // [SimThread/WorkerRO after Start] Max texture dimension to reserve.
	uint64_t m_lastUse = 0; // [m_lock]
	bool m_dirty = false; // [SimThread]
	unsigned m_hits = 0; // [SimThread]
	SRWLOCK m_lock = SRWLOCK_INIT;
	bool m_busy = false; // [m_lock]
	Bin m_bins[kMaxBins]{}; // [m_lock] Only the worker replaces a bin with ready textures.
	Demand m_overflow[kMaxOverflow]{}; // [m_lock]
	Replacement m_replace{}; // [m_lock]
};

} // namespace mc::gfx
