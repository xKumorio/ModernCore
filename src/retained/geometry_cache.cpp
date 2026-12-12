// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "geometry_cache.h"
#include "leaf_capture.h"
#include "../core/gta_addrs.h"
#include "../core/job_system.h"
#include "../core/patch.h"
#include "../gfx/d3d11_device9.h"

#include <algorithm>
#include <math.h>
#include <string.h>

namespace mc::retained {

namespace {

uint32_t PackSnorm10(float x, float y, float z)
{
	auto enc = [](float v) -> uint32_t {
		if (v < -1.0f) v = -1.0f;
		if (v >  1.0f) v =  1.0f;
		const int32_t q = static_cast<int32_t>(v * 511.0f + (v >= 0.0f ? 0.5f : -0.5f));
		return static_cast<uint32_t>(q) & 0x3FFu;
	};
	return enc(x) | (enc(y) << 10u) | (enc(z) << 20u);
}

uint32_t PackRgba(const rw::RwRGBA &c)
{
	return static_cast<uint32_t>(c.r) |
	       (static_cast<uint32_t>(c.g) << 8u) |
	       (static_cast<uint32_t>(c.b) << 16u) |
	       (static_cast<uint32_t>(c.a) << 24u);
}

uint16_t FloatToHalfGc(float f)
{
	uint32_t x = 0;
	memcpy(&x, &f, 4);
	const uint32_t sign = (x >> 16u) & 0x8000u;
	int32_t  exp  = static_cast<int32_t>((x >> 23u) & 0xFFu) - 127;
	uint32_t mant = x & 0x007FFFFFu;
	if (exp == 128 && mant != 0u) return 0u;
	if (exp < -14) return static_cast<uint16_t>(sign);
	mant += 0x00001000u;
	if (mant & 0x00800000u) { mant = 0u; ++exp; }
	if (exp > 15) return static_cast<uint16_t>(sign | 0x7BFFu);
	return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp + 15) << 10u) | (mant >> 13u));
}

struct VertexPackCtx {
	const rw::RwV3d  *verts;
	const rw::RwV3d  *normals;
	const rw::RwRGBA *dayCols;
	const rw::RwRGBA *nightCols;
	const rw::RwV2d  *uv0;
	const rw::RwV2d  *uv1;
	mc::gfx::CanonicalRigidVertex *out;
};

void PackVertRange(uint32_t begin, uint32_t end, void *rawCtx)
{
	const auto *c = static_cast<const VertexPackCtx *>(rawCtx);
	for (uint32_t i = begin; i < end; ++i) {
		auto &v = c->out[i];
		v.pos[0] = c->verts[i].x;
		v.pos[1] = c->verts[i].y;
		v.pos[2] = c->verts[i].z;
		v.packedNormal = c->normals
			? PackSnorm10(c->normals[i].x, c->normals[i].y, c->normals[i].z)
			: PackSnorm10(0.0f, 0.0f, 1.0f);
		v.dayCol   = c->dayCols   ? PackRgba(c->dayCols[i])   : 0xFFFFFFFFu;
		v.nightCol = c->nightCols
			? PackRgba(c->nightCols[i])
			: (c->uv1 ? (static_cast<uint32_t>(FloatToHalfGc(c->uv1[i].u)) | (static_cast<uint32_t>(FloatToHalfGc(c->uv1[i].v)) << 16u)) : v.dayCol);
		v.uv0[0]   = c->uv0 ? c->uv0[i].u : 0.0f;
		v.uv0[1]   = c->uv0 ? c->uv0[i].v : 0.0f;
	}
}

void ComputeSubmeshBounds(const rw::RwV3d *verts, uint32_t numVerts,
                          const uint32_t *idx, uint32_t idxCount,
                          const rw::RwRGBA *dayCols, const rw::RwRGBA *nightCols,
                          float outSphere[4], bool &outVertexAlpha)
{
	outVertexAlpha = false;
	if (!verts || !idx || idxCount == 0) {
		outSphere[0] = outSphere[1] = outSphere[2] = 0.0f;
		outSphere[3] = 1.0f;
		return;
	}
	float minX = 1e30f, minY = 1e30f, minZ = 1e30f;
	float maxX = -1e30f, maxY = -1e30f, maxZ = -1e30f;
	for (uint32_t i = 0; i < idxCount; ++i) {
		const uint32_t vi = idx[i];
		if (vi >= numVerts) continue;
		const auto &p = verts[vi];
		if (p.x < minX) minX = p.x; if (p.x > maxX) maxX = p.x;
		if (p.y < minY) minY = p.y; if (p.y > maxY) maxY = p.y;
		if (p.z < minZ) minZ = p.z; if (p.z > maxZ) maxZ = p.z;
		// GTA:SA CCustomBuildingDNPipeline only uses dayCols.a for vertex alpha; nightCols.a (ExtraVertColour)
		// is unused / often 0 in GTA & custom DFFs and must NEVER turn opaque storefronts transparent.
		if (dayCols && dayCols[vi].a < 255u) outVertexAlpha = true;
		(void)nightCols;
	}
	const float cx = 0.5f * (minX + maxX);
	const float cy = 0.5f * (minY + maxY);
	const float cz = 0.5f * (minZ + maxZ);
	float maxR2 = 0.0f;
	for (uint32_t i = 0; i < idxCount; ++i) {
		const uint32_t vi = idx[i];
		if (vi >= numVerts) continue;
		const float dx = verts[vi].x - cx;
		const float dy = verts[vi].y - cy;
		const float dz = verts[vi].z - cz;
		const float d2 = dx * dx + dy * dy + dz * dz;
		if (d2 > maxR2) maxR2 = d2;
	}
	outSphere[0] = cx;
	outSphere[1] = cy;
	outSphere[2] = cz;
	outSphere[3] = sqrtf(maxR2) + 0.05f;
}

const rw::RpGeometry *TombstoneKey()
{
	return reinterpret_cast<const rw::RpGeometry *>(static_cast<uintptr_t>(1u));
}

uint64_t ComputeFastGeomHash(const rw::RwV3d *verts, const rw::RwRGBA *dayCols,
                             const rw::RwRGBA *nightCols, const rw::RwV2d *uv0, uint32_t nVerts)
{
	uint64_t h = 14695981039346656037ull ^ nVerts;
	const uint32_t step = (nVerts > 32u) ? (nVerts >> 5u) : 1u;
	auto mix = [&](uint32_t v) { h ^= v; h *= 1099511628211ull; };
	auto fbits = [](float f) -> uint32_t { uint32_t u = 0; memcpy(&u, &f, 4); return u; };
	auto rgbaBits = [](const rw::RwRGBA &c) -> uint32_t {
		uint32_t u = 0; memcpy(&u, &c, 4); return u;
	};
	for (uint32_t i = 0; i < nVerts; i += step) {
		mix(fbits(verts[i].x)); mix(fbits(verts[i].y)); mix(fbits(verts[i].z));
		if (dayCols)   mix(rgbaBits(dayCols[i]));
		if (nightCols) mix(rgbaBits(nightCols[i]));
		if (uv0)       { mix(fbits(uv0[i].u)); mix(fbits(uv0[i].v)); }
	}
	const uint32_t last = nVerts - 1u;
	mix(fbits(verts[last].x)); mix(fbits(verts[last].y)); mix(fbits(verts[last].z));
	if (dayCols)   mix(rgbaBits(dayCols[last]));
	if (nightCols) mix(rgbaBits(nightCols[last]));
	if (uv0)       { mix(fbits(uv0[last].u)); mix(fbits(uv0[last].v)); }
	return h;
}

} // namespace

GeometryCache::GeometryCache()
{
	Clear();
}

void GeometryCache::Clear()
{
	m_slots.assign(2048u, Slot{});
	m_entries.clear();
	m_freeEntries.clear();
	m_count = 0;
	m_used  = 0;
	m_budgetFrameId  = 0;
	m_frameNewGeoms  = 0;
	m_frameNewVerts  = 0;
	m_totalExtracted = 0;
	m_vbFree.clear();
	m_ibFree.clear();
	m_vbFree.push_back({ 0u, mc::gfx::RetainedGpuRenderer::kMegaVbMaxVerts });
	m_ibFree.push_back({ 0u, mc::gfx::RetainedGpuRenderer::kMegaIbMaxIndices });
}

GeometryCache::Slot *GeometryCache::FindSlot(const rw::RpGeometry *geom)
{
	const size_t mask = m_slots.size() - 1u;
	size_t idx = HashGeom(geom) & mask;
	for (;;) {
		Slot &s = m_slots[idx];
		if (s.key == geom) return &s;
		if (s.key == nullptr) return nullptr;
		idx = (idx + 1u) & mask;
	}
}

void GeometryCache::Rehash(size_t newCap)
{
	std::vector<Slot> next(newCap, Slot{});
	const size_t mask = newCap - 1u;
	const auto *tomb = TombstoneKey();
	for (const Slot &s : m_slots) {
		if (!s.key || s.key == tomb) continue;
		size_t idx = HashGeom(s.key) & mask;
		while (next[idx].key != nullptr)
			idx = (idx + 1u) & mask;
		next[idx] = s;
	}
	m_slots.swap(next);
	m_used = m_count;
}

CachedGeometry *GeometryCache::InsertEntry(const rw::RpGeometry *geom, CachedGeometry &&entry)
{
	if ((static_cast<size_t>(m_used) + 1u) * 10u >= m_slots.size() * 7u) {
		const size_t nextCap = (static_cast<size_t>(m_count) * 2u >= m_slots.size())
			? (m_slots.size() * 2u) : m_slots.size();
		Rehash(nextCap);
	}
	uint32_t eIdx = 0;
	if (!m_freeEntries.empty()) {
		eIdx = m_freeEntries.back();
		m_freeEntries.pop_back();
		m_entries[eIdx] = std::move(entry);
	} else {
		eIdx = static_cast<uint32_t>(m_entries.size());
		m_entries.push_back(std::move(entry));
	}
	const size_t mask = m_slots.size() - 1u;
	const auto *tomb = TombstoneKey();
	size_t idx = HashGeom(geom) & mask;
	size_t firstTomb = SIZE_MAX;
	for (;;) {
		Slot &s = m_slots[idx];
		if (s.key == nullptr) {
			if (firstTomb != SIZE_MAX) {
				m_slots[firstTomb] = { geom, eIdx };
			} else {
				s = { geom, eIdx };
				++m_used;
			}
			++m_count;
			return &m_entries[eIdx];
		}
		if (s.key == tomb && firstTomb == SIZE_MAX)
			firstTomb = idx;
		idx = (idx + 1u) & mask;
	}
}

bool GeometryCache::AllocSpan(std::vector<Span> &freeList, uint32_t count, uint32_t &outOffset)
{
	for (size_t i = 0; i < freeList.size(); ++i) {
		if (freeList[i].count >= count) {
			outOffset = freeList[i].offset;
			freeList[i].offset += count;
			freeList[i].count  -= count;
			if (freeList[i].count == 0)
				freeList.erase(freeList.begin() + static_cast<ptrdiff_t>(i));
			return true;
		}
	}
	return false;
}

void GeometryCache::FreeSpan(std::vector<Span> &freeList, uint32_t offset, uint32_t count)
{
	if (count == 0) return;
	auto it = std::lower_bound(freeList.begin(), freeList.end(), offset,
	                           [](const Span &s, uint32_t off) { return s.offset < off; });
	it = freeList.insert(it, { offset, count });
	// Coalesce with next span.
	if (it + 1 != freeList.end() && it->offset + it->count == (it + 1)->offset) {
		it->count += (it + 1)->count;
		freeList.erase(it + 1);
	}
	// Coalesce with previous span.
	if (it != freeList.begin() && (it - 1)->offset + (it - 1)->count == it->offset) {
		(it - 1)->count += it->count;
		freeList.erase(it);
	}
}

void GeometryCache::Evict(const rw::RpGeometry *geom)
{
	if (!geom || m_slots.empty()) return;
	Slot *slot = FindSlot(geom);
	if (!slot)
		return;
	CachedGeometry &cg = m_entries[slot->entryIdx];
	if (cg.vertCount > 0u) {
		FreeSpan(m_vbFree, cg.baseVertex, cg.vertCount);
		FreeSpan(m_ibFree, cg.firstIndex, cg.totalIndices);
	}
	cg.submeshes.clear();
	m_freeEntries.push_back(slot->entryIdx);
	slot->key = TombstoneKey();
	--m_count;
}

const CachedGeometry *GeometryCache::GetOrExtract(mc::gfx::ProxyD3D11Device9 *dev, const rw::RpGeometry *geom)
{
	if (!dev || !geom || geom->numVertices <= 0 || geom->numVertices > 65535 ||
	    !geom->morphTarget || !geom->morphTarget[0].verts || !geom->mesh || geom->mesh->numMeshes == 0) {
		return nullptr;
	}

	const rw::RpMeshHeader *mh = geom->mesh;
	Slot *const fastSlot = FindSlot(geom);
	if (fastSlot) {
		CachedGeometry &cg = m_entries[fastSlot->entryIdx];
		if (cg.isDynamicBypass)
			return nullptr;
		if (cg.meshSerial == mh->serialNum && geom->lockedSinceLastInst == 0)
			return &cg;
	}

	const uint32_t nVerts = static_cast<uint32_t>(geom->numVertices);
	const uint64_t curFid = dev->CurrentFrameId();

	// Resolve extra day/night vertex color tables once (needed only on cache miss / relock validation).
	const rw::RwRGBA *dayCols   = geom->preLitLum;
	const rw::RwRGBA *nightCols = nullptr;
	static int32_t s_extraOff = -1;
	if (s_extraOff < 0) {
		int32_t off = 0;
		s_extraOff = (SafeReadBytes(reinterpret_cast<const void *>(gta::kExtraVertColPluginOff), &off, 4) && off > 0) ? off : 0;
	}
	if (s_extraOff > 0) {
		const auto *ext = reinterpret_cast<const rw::CDNGeomExtension *>(
			reinterpret_cast<const uint8_t *>(geom) + s_extraOff);
		if (ext->dayColTable)   dayCols   = ext->dayColTable;
		if (ext->nightColTable) nightCols = ext->nightColTable;
	}

	bool wasCached = false;
	uint8_t prevStreak = 0u;
	uint64_t prevRelockFid = 0u;
	uint64_t curHash = 0u;
	bool haveCurHash = false;
	if (fastSlot) {
		CachedGeometry &cg = m_entries[fastSlot->entryIdx];
		const uint32_t lockBits = static_cast<uint32_t>(geom->lockedSinceLastInst);
		const bool sameTopo = (cg.vertCount == nVerts && cg.numMeshes == mh->numMeshes &&
		                       cg.totalRawIdx == mh->totalIndicesInMesh);
		if (sameTopo) {
			// GPU shader interpolates dayCols/nightCols directly: ignore redundant CPU prelight-only locks!
			if (cg.hasDayNight && lockBits != 0u && (lockBits & ~0x08u) == 0u) {
				cg.meshSerial = mh->serialNum;
				return &cg;
			}
			// Fast sample hash: RpGeometryUnlock bumps mesh->serialNum even when vertices/colors/UVs didn't change!
			curHash = ComputeFastGeomHash(geom->morphTarget[0].verts, dayCols, nightCols, geom->texCoords[0], nVerts);
			haveCurHash = true;
			if (curHash == cg.dataHash) {
				cg.meshSerial = mh->serialNum;
				return &cg;
			}
		}
		prevStreak = (cg.lastRelockFid != 0u && curFid <= cg.lastRelockFid + 2u)
			? static_cast<uint8_t>((cg.relockStreak < 255u) ? (cg.relockStreak + 1u) : 255u) : 1u;
		prevRelockFid = curFid;
		// Flush pending draws referencing the old Mega-VB/IB span before freeing & overwriting it.
		FlushLeafCaptureBatch();
		if (prevStreak >= 3u) {
			// Truly per-frame CPU-mutated mesh: stop thrashing static Mega-VB/IB and let passthrough render it.
			FreeSpan(m_vbFree, cg.baseVertex, cg.vertCount);
			FreeSpan(m_ibFree, cg.firstIndex, cg.totalIndices);
			cg.baseVertex = 0u; cg.vertCount = 0u; cg.firstIndex = 0u; cg.totalIndices = 0u;
			cg.submeshes.clear();
			cg.isDynamicBypass = true;
			return nullptr;
		}
		Evict(geom);
		wasCached = true;
	}

	// Anti-stutter streaming upload budget: after initial scene warm-up, cap brand-new Mega-VB/IB
	// uploads per Sim frame so driving into crowded CR/AB spreads 50+ newly streamed models across
	// 2-3 frames (excess models render seamlessly via passthrough on frame 0 with 0 pop-in!).
	if (curFid != m_budgetFrameId) {
		m_budgetFrameId = curFid;
		m_frameNewGeoms = 0;
		m_frameNewVerts = 0;
	}
	if (!wasCached && m_totalExtracted >= 128u &&
	    (m_frameNewGeoms >= 24u || (m_frameNewVerts > 0u && m_frameNewVerts + nVerts > 65536u))) {
		return nullptr;
	}
	// Only handle triangle lists/strips/fans in Retained Static World.
	if ((mh->flags & rw::kRpMeshHeaderLinelist) != 0)
		return nullptr;

	// Reserve Mega-VB span BEFORE packing vertices / expanding indices / computing bounds
	// so a full/fragmented Mega-VB fails in O(1) without burning CPU every frame!
	uint32_t baseV = 0, firstI = 0;
	if (!AllocSpan(m_vbFree, nVerts, baseV))
		return nullptr;

	if (!haveCurHash)
		curHash = ComputeFastGeomHash(geom->morphTarget[0].verts, dayCols, nightCols, geom->texCoords[0], nVerts);

	m_scratchVerts.resize(nVerts);
	VertexPackCtx vctx{
		geom->morphTarget[0].verts,
		(geom->flags & rw::kRpGeomNormals) ? geom->morphTarget[0].normals : nullptr,
		dayCols,
		nightCols,
		geom->texCoords[0],
		(!nightCols && (geom->flags & rw::kRpGeomTextured2)) ? geom->texCoords[1] : nullptr,
		m_scratchVerts.data()
	};
	JobSystem::Instance().ParallelFor(nVerts, 1024u, &PackVertRange, &vctx);

	// Expand all submeshes into a single contiguous 32-bit triangle-list index slice.
	m_scratchIndices.clear();
	const rw::RpMesh *meshes = rw::FirstMesh(mh);
	const bool isStrip = (mh->flags & rw::kRpMeshHeaderTristrip) != 0;
	const bool isFan   = (mh->flags & rw::kRpMeshHeaderTrifan) != 0;

	CachedGeometry entry{};
	entry.vertCount     = nVerts;
	entry.totalRawIdx   = mh->totalIndicesInMesh;
	entry.dataHash      = curHash;
	entry.lastRelockFid = prevRelockFid;
	entry.meshSerial    = mh->serialNum;
	entry.numMeshes     = mh->numMeshes;
	entry.relockStreak  = prevStreak;
	entry.hasDayNight   = (dayCols != nullptr && nightCols != nullptr);
	entry.hasNormals    = (vctx.normals != nullptr);
	entry.submeshes.resize(mh->numMeshes);

	for (uint16_t m = 0; m < mh->numMeshes; ++m) {
		const rw::RpMesh &rm = meshes[m];
		auto &cs = entry.submeshes[m];
		cs.indexStart = static_cast<uint32_t>(m_scratchIndices.size());

		if (rm.indices && rm.numIndices >= 3u) {
			if (isStrip) {
				for (uint32_t k = 0; k + 2u < rm.numIndices; ++k) {
					const uint16_t i0 = rm.indices[k + 0u];
					const uint16_t i1 = rm.indices[k + 1u];
					const uint16_t i2 = rm.indices[k + 2u];
					if (i0 == i1 || i1 == i2 || i0 == i2)
						continue; // cull degenerate strip stitch
					if ((k & 1u) == 0u) {
						m_scratchIndices.push_back(i0);
						m_scratchIndices.push_back(i1);
						m_scratchIndices.push_back(i2);
					} else {
						// Odd strip triangle requires winding flip to preserve front-face orientation.
						m_scratchIndices.push_back(i0);
						m_scratchIndices.push_back(i2);
						m_scratchIndices.push_back(i1);
					}
				}
			} else if (isFan) {
				const uint16_t root = rm.indices[0];
				for (uint32_t k = 1u; k + 1u < rm.numIndices; ++k) {
					const uint16_t i1 = rm.indices[k];
					const uint16_t i2 = rm.indices[k + 1u];
					if (root == i1 || i1 == i2 || root == i2) continue;
					m_scratchIndices.push_back(root);
					m_scratchIndices.push_back(i1);
					m_scratchIndices.push_back(i2);
				}
			} else {
				for (uint32_t k = 0; k + 2u < rm.numIndices; k += 3u) {
					const uint16_t i0 = rm.indices[k + 0u];
					const uint16_t i1 = rm.indices[k + 1u];
					const uint16_t i2 = rm.indices[k + 2u];
					if (i0 == i1 || i1 == i2 || i0 == i2) continue;
					m_scratchIndices.push_back(i0);
					m_scratchIndices.push_back(i1);
					m_scratchIndices.push_back(i2);
				}
			}
		}

		cs.indexCount = static_cast<uint32_t>(m_scratchIndices.size()) - cs.indexStart;
		if (cs.indexCount > 0) {
			ComputeSubmeshBounds(vctx.verts, nVerts, m_scratchIndices.data() + cs.indexStart,
			                     cs.indexCount, dayCols, nightCols, cs.localSphere, cs.hasVertexAlpha);
		}
	}

	const uint32_t totalIdx = static_cast<uint32_t>(m_scratchIndices.size());
	if (totalIdx == 0) {
		FreeSpan(m_vbFree, baseV, nVerts);
		return nullptr;
	}
	if (!AllocSpan(m_ibFree, totalIdx, firstI)) {
		FreeSpan(m_vbFree, baseV, nVerts);
		return nullptr;
	}

	entry.baseVertex   = baseV;
	entry.firstIndex   = firstI;
	entry.totalIndices = totalIdx;
	for (auto &cs : entry.submeshes)
		cs.indexStart += firstI;

	dev->RecordRetainedUploadMesh(baseV, m_scratchVerts.data(), nVerts,
	                              firstI, m_scratchIndices.data(), totalIdx);
	if (!wasCached) {
		++m_frameNewGeoms;
		m_frameNewVerts += nVerts;
		++m_totalExtracted;
	}
	return InsertEntry(geom, std::move(entry));
}

} // namespace mc::retained
