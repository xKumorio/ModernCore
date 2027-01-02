// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/gta_addrs.h"
#include "../core/rw_types.h"
#include "../gfx/vertex_write.h"

namespace mc::retained {

// [SimThread] GTA 0x757A9F creates COLOR0 and its stream's lock bit together.
// Without the bit 0x757DB7 leaves both write bases null and 0x75803C still scans for COLOR0.
// Why the entry is or is not rebuilt - the two foreign cases mean a stale prelight stream may
// reach GTA's scan, so they are worth a log line when they happen.
enum class PrelightSkip : uint8_t {
	Rebuilt = 0,
	NothingStale,      // no instance yet, not prelit, native, multi-morph or no vertex colours
	ForeignCallbacks,  // another mod owns the instance/reinstance pair, so the entry is not ours
	ForeignEntry,      // repEntry is not the D3D9 entry GTA builds for this geometry
	AlreadyLocked,     // the prelight stream is current, there is nothing stale to rebuild
	AlreadyPending,    // serialNumber is already UINT32_MAX waiting for RW's next native pass
};

inline PrelightSkip ClassifyStalePrelight(const rw::RpGeometry &geom, const uintptr_t *callbacks)
{
	// GTA 0x75802F tests (lockedSinceLastInst & kPrelightLock), not == kPrelightLock, and 0x757623 only skips 0x01000000.
	if ((geom.lockedSinceLastInst & rw::kPrelightLock) == 0u || !geom.repEntry ||
	    (geom.flags & (0x01000000u | rw::kRpGeomPrelit)) != rw::kRpGeomPrelit ||
	    geom.numMorphTargets != 1 || geom.numVertices <= 0 || !geom.preLitLum ||
	    !geom.mesh || !geom.mesh->numMeshes || !callbacks)
		return PrelightSkip::NothingStale;

	if (callbacks[0] != gta::kD3D9DefaultInstance || callbacks[1] != gta::kD3D9DefaultReinstance)
		return PrelightSkip::ForeignCallbacks;

	const auto &entry = *static_cast<const rw::D3D9GeometryEntry *>(geom.repEntry);
	if (entry.owner != &geom || entry.ownerRef != &geom.repEntry || entry.destroyNotify != gta::kRwResEntryDestroy ||
	    entry.size != 0x40u + 0x24u * geom.mesh->numMeshes || entry.numMeshes != geom.mesh->numMeshes || !entry.vertexDeclaration)
		return PrelightSkip::ForeignEntry;
	if (entry.serialNumber == UINT32_MAX)
		return PrelightSkip::AlreadyPending;
	if (entry.serialNumber != geom.mesh->serialNum)
		return PrelightSkip::ForeignEntry;
	if ((entry.streams[0].geometryFlags | entry.streams[1].geometryFlags) & rw::kPrelightLock)
		return PrelightSkip::AlreadyLocked;
	return PrelightSkip::Rebuilt;
}

inline bool InvalidateStalePrelight(const rw::RpGeometry &geom, const uintptr_t *callbacks)
{
	if (ClassifyStalePrelight(geom, callbacks) != PrelightSkip::Rebuilt)
		return false;

	// 0x757646 compares against the zero-extended 16-bit mesh serial. Let RW own
	// the free, full reinstance and lock consumption, including for offscreen passes.
	static_cast<rw::D3D9GeometryEntry *>(geom.repEntry)->serialNumber = UINT32_MAX;
	return true;
}

enum class PrelightRoute : uint8_t { Ordinary, Observe, Client };

// [SimThread] Only reuse a client instance after seeing it upload the geometry's own
// prelight array. A 4-way set-associative cache (8192 sets x 4 ways = 32768 entries)
// prevents birthday-paradox hash evictions on large modded maps (e.g. Arizona RP) from
// permanently kicking verified geometries into slow passthrough.
class InstancePrelightCache {
	static constexpr uint32_t kNumSets = 8192u;
	static constexpr uint32_t kWays    = 4u;

	struct Entry {
		const rw::RpGeometry *geom;
		const void *instance;
		const rw::RwRGBA *colors;
		bool overridden;
	};
	Entry   m_sets[kNumSets][kWays]{};
	uint8_t m_victim[kNumSets]{};

	static uint32_t SetIndex(const rw::RpGeometry *geom)
	{
		const auto key = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(geom) >> 4u);
		return (key * 2654435761u) >> 19u;
	}

	const Entry *Find(const rw::RpGeometry *geom) const
	{
		const auto &set = m_sets[SetIndex(geom)];
		for (uint32_t w = 0u; w < kWays; ++w) {
			if (set[w].geom == geom) return &set[w];
		}
		return nullptr;
	}

public:
	PrelightRoute Route(const rw::RpAtomic &atomic, bool externalInstance, bool externalReinstance)
	{
		const auto *geom = atomic.geometry;
		if ((!externalInstance && !externalReinstance) || !geom ||
		    (geom->flags & (rw::kRpGeomPrelit | rw::kRpGeomNormals)) != rw::kRpGeomPrelit ||
		    !(geom->flags & (rw::kRpGeomTextured | rw::kRpGeomTextured2)) || !geom->preLitLum)
			return PrelightRoute::Ordinary;

		// A custom reinstance callback can populate both COLOR0 and COLOR1 independently.
		if (externalReinstance || geom->numMorphTargets > 1 || atomic.repEntry)
			return PrelightRoute::Client;
		if (!geom->repEntry) return PrelightRoute::Observe;
		const auto *e = Find(geom);
		return e && e->instance == geom->repEntry && e->colors == geom->preLitLum && !e->overridden
			? PrelightRoute::Ordinary : PrelightRoute::Client;
	}

	bool WasOverridden(const rw::RpGeometry &geom)
	{
		const auto *e = Find(&geom);
		return e && e->instance == geom.repEntry && e->overridden;
	}

	void Remember(const rw::RpGeometry *geom, bool overridden)
	{
		const uint32_t idx = SetIndex(geom);
		auto &set = m_sets[idx];
		uint32_t emptyWay = kWays;
		for (uint32_t w = 0u; w < kWays; ++w) {
			if (set[w].geom == geom) {
				set[w] = {geom, geom->repEntry, geom->preLitLum, overridden};
				return;
			}
			if (emptyWay == kWays && !set[w].geom) emptyWay = w;
		}
		const uint32_t dst = (emptyWay < kWays) ? emptyWay : (m_victim[idx]++ & (kWays - 1u));
		set[dst] = {geom, geom->repEntry, geom->preLitLum, overridden};
	}

	void Evict(const rw::RpGeometry *geom)
	{
		auto &set = m_sets[SetIndex(geom)];
		for (uint32_t w = 0u; w < kWays; ++w) {
			if (set[w].geom == geom) {
				set[w] = {};
				return;
			}
		}
	}

	void Clear()
	{
		for (auto &set : m_sets)
			for (auto &e : set) e = {};
		for (auto &v : m_victim) v = 0u;
	}
};

class InstancePrelightProbe {
	const rw::RpGeometry &m_geom;
	const rw::RwRGBA *m_colors;
	gfx::VertexWriteObserver m_previous;
	bool m_written = false;
	bool m_changed = false;

	static void OnWrite(void *context)
	{
		auto &probe = *static_cast<InstancePrelightProbe *>(context);
		probe.m_written = true;
		probe.m_changed |= probe.m_geom.preLitLum != probe.m_colors;
	}

public:
	explicit InstancePrelightProbe(const rw::RpGeometry &geom)
		: m_geom(geom), m_colors(geom.preLitLum), m_previous(gfx::g_vertexWriteObserver)
	{
		// The client restores preLitLum before its render callback. Inspect the source at VB unlock.
		gfx::g_vertexWriteObserver = {OnWrite, this};
	}

	~InstancePrelightProbe() { gfx::g_vertexWriteObserver = m_previous; }
	InstancePrelightProbe(const InstancePrelightProbe &) = delete;
	InstancePrelightProbe &operator=(const InstancePrelightProbe &) = delete;

	bool Finish(InstancePrelightCache &cache, const rw::RpAtomic &atomic) const
	{
		if (!m_written || atomic.geometry != &m_geom || !m_geom.repEntry ||
		    m_geom.preLitLum != m_colors) return false;
		cache.Remember(&m_geom, m_changed);
		return !m_changed;
	}

	bool Changed() const { return m_changed; }
};

} // namespace mc::retained
