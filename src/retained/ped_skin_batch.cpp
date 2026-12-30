// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "ped_skin_batch.h"
#include "geometry_cache.h"
#include "ped_skin_pack.h"
#include "rw_quat_math.h"
#include "vertex_alpha.h"
#include "local_live_pose.h"
#include "../input/camera_1000hz.h"
#include "motion_tracker.h"
#include "im3d_shadow_motion.h"
#include "world2d_anchors.h"
#include "../core/config.h"
#include "../core/gta_addrs.h"
#include "../core/job_system.h"
#include "../core/patch.h"
#include "../gfx/d3d11_device9.h"

#include <algorithm>
#include <math.h>
#include <string.h>
#include <xmmintrin.h>

namespace mc::retained {

namespace {

using FrameGetLtmFn = rw::RwMatrix *(__cdecl *)(rw::RwFrame *frame);

__forceinline void StoreBoneTransposed3x4(const rw::RwMatrix &m, float *dst12) noexcept
{
	__m128 r0 = _mm_loadu_ps(&m.right.x);
	__m128 r1 = _mm_loadu_ps(&m.up.x);
	__m128 r2 = _mm_loadu_ps(&m.at.x);
	__m128 r3 = _mm_loadu_ps(&m.pos.x);
	_MM_TRANSPOSE4_PS(r0, r1, r2, r3);
	_mm_storeu_ps(dst12 + 0, r0);
	_mm_storeu_ps(dst12 + 4, r1);
	_mm_storeu_ps(dst12 + 8, r2);
}

void Vec3NormSk(float v[3])
{
	const float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if (l > 1e-6f) { const float inv = 1.0f / l; v[0] *= inv; v[1] *= inv; v[2] *= inv; }
}

void ExtractNodePoseSk(const rw::RwMatrix &m, float outPos[3], float outQuat[4], uint8_t &outFlipped)
{
	float c0[3] = { m.right.x, m.right.y, m.right.z };
	float c1[3] = { m.up.x,    m.up.y,    m.up.z };
	float c2[3] = { m.at.x,    m.at.y,    m.at.z };
	Vec3NormSk(c0); Vec3NormSk(c1); Vec3NormSk(c2);
	const float cr[3] = {
		c0[1] * c1[2] - c0[2] * c1[1],
		c0[2] * c1[0] - c0[0] * c1[2],
		c0[0] * c1[1] - c0[1] * c1[0]
	};
	const bool flipped = (cr[0] * c2[0] + cr[1] * c2[1] + cr[2] * c2[2]) < 0.0f;
	if (flipped) { c0[0] = -c0[0]; c0[1] = -c0[1]; c0[2] = -c0[2]; }
	BasisToQuat(c0, c1, c2, outQuat);
	outPos[0] = m.pos.x; outPos[1] = m.pos.y; outPos[2] = m.pos.z;
	outFlipped = flipped ? 1u : 0u;
}

mc::gfx::D11Texture9 *ExtractSkinTex(mc::gfx::ProxyD3D11Device9 *dev, const rw::RwTexture *rwTex,
                                     bool &outHasAlpha, bool &outSwapped)
{
	outHasAlpha = false;
	outSwapped  = false;
	if (!dev || !rwTex || !rwTex->raster || reinterpret_cast<uintptr_t>(rwTex->raster) < 0x10000u)
		return nullptr;
	static int32_t s_extOff = 0;
	if (s_extOff <= 0) {
		SafeReadBytes(reinterpret_cast<const void *>(gta::kRwD3D9RasterExtOffset), &s_extOff, 4);
		if (s_extOff <= 0) return nullptr;
	}
	const auto *ext = reinterpret_cast<const rw::RwD3D9RasterExt *>(
		reinterpret_cast<const uint8_t *>(rwTex->raster) + s_extOff);
	if (!ext->texture)
		return nullptr;
	outHasAlpha = (ext->alpha != 0);
	IDirect3DDevice9 *rwDev = *reinterpret_cast<IDirect3DDevice9 * const *>(gta::kRwD3D9Device);
	return dev->ResolveExternalTexture(static_cast<IDirect3DTexture9 *>(ext->texture), rwDev, outSwapped, true);
}

} // namespace

PedSkinBatcher &PedSkinBatcher::Instance()
{
	static PedSkinBatcher s_inst;
	return s_inst;
}

PedSkinBatcher::PedSkinBatcher()
{
	m_vbFree.push_back({ 0u, m_maxVerts });
	m_ibFree.push_back({ 0u, m_maxIndices });
	m_draws.reserve(512);
	m_jobs.reserve(256);
	m_snapMats.reserve(8192);
	m_boneFloat4s.reserve(8192 * 3 * 4);
}

void PedSkinBatcher::SetCapacity(uint32_t maxVerts, uint32_t maxIndices, uint32_t maxBoneFloat4s)
{
	if (maxVerts == 0u || maxIndices == 0u || maxBoneFloat4s == 0u) return;
	if (m_maxVerts == maxVerts && m_maxIndices == maxIndices && m_maxBoneFloat4s == maxBoneFloat4s) return;
	m_maxVerts       = maxVerts;
	m_maxIndices     = maxIndices;
	m_maxBoneFloat4s = maxBoneFloat4s;
	ClearCache();
}

bool PedSkinBatcher::AllocSpan(std::vector<Span> &freeList, uint32_t count, uint32_t &outOffset)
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

void PedSkinBatcher::FreeSpan(std::vector<Span> &freeList, uint32_t offset, uint32_t count)
{
	if (count == 0) return;
	auto it = std::lower_bound(freeList.begin(), freeList.end(), offset,
	                           [](const Span &s, uint32_t off) { return s.offset < off; });
	it = freeList.insert(it, { offset, count });
	if (it + 1 != freeList.end() && it->offset + it->count == (it + 1)->offset) {
		it->count += (it + 1)->count;
		freeList.erase(it + 1);
	}
	if (it != freeList.begin() && (it - 1)->offset + (it - 1)->count == it->offset) {
		(it - 1)->count += it->count;
		freeList.erase(it);
	}
}

void PedSkinBatcher::DrainDeferred(uint64_t curFid)
{
	auto drain = [&](std::vector<DeferredSpan> &q, std::vector<Span> &fl) {
		size_t w = 0;
		for (size_t i = 0; i < q.size(); ++i) {
			if (curFid >= q[i].retireFid) FreeSpan(fl, q[i].offset, q[i].count);
			else q[w++] = q[i];
		}
		q.resize(w);
	};
	if (!m_vbDeferred.empty()) drain(m_vbDeferred, m_vbFree);
	if (!m_ibDeferred.empty()) drain(m_ibDeferred, m_ibFree);
}

void PedSkinBatcher::EvictGeometry(const rw::RpGeometry *geom)
{
	auto &fs = m_geomFast[(reinterpret_cast<uintptr_t>(geom) >> 4u) & kGeomFastMask];
	if (fs.geom == geom) { fs.geom = nullptr; fs.cg = nullptr; }
	auto it = m_cache.find(geom);
	if (it == m_cache.end()) return;
	const uint64_t retireAt = m_lastFid + kRetireDelayFrames;
	m_vbDeferred.push_back({ it->second.baseVertex, it->second.vertCount, retireAt });
	m_ibDeferred.push_back({ it->second.firstIndex, it->second.totalIndices, retireAt });
	m_cache.erase(it);
}

void PedSkinBatcher::ClearCache()
{
	m_lastHardPass = {};
	m_cache.clear();
	memset(m_geomFast, 0, sizeof(m_geomFast));
	m_prevBones.clear();
	m_posesBuf[0].clear(); m_posesBuf[1].clear();
	m_posesFrameId[0] = m_posesFrameId[1] = UINT64_MAX;
	m_framePatchJobs.clear();
	m_frameDeltas.clear();
	m_framePatchId = UINT64_MAX;
	m_vbFree.clear(); m_ibFree.clear(); m_vbDeferred.clear(); m_ibDeferred.clear();
	m_vbFree.push_back({ 0u, m_maxVerts });
	m_ibFree.push_back({ 0u, m_maxIndices });
	ResetFrame();
}

void PedSkinBatcher::ResetFrame()
{
	m_draws.clear();
	m_jobs.clear();
	m_snapMats.clear();
	m_totalBones = 0;
}

const CachedSkinnedGeometry *PedSkinBatcher::GetOrExtract(mc::gfx::ProxyD3D11Device9 *dev,
                                                          const rw::RpGeometry *geom, const rw::RpSkin *skin)
{
	if (!dev || !geom || !skin || geom->numVertices <= 0 || geom->numVertices > 65535 ||
	    geom->numMorphTargets > 1 || (geom->flags & 0x03000000u) != 0u ||
	    !geom->morphTarget || !geom->morphTarget[0].verts || !geom->mesh || geom->mesh->numMeshes == 0 ||
	    !skin->vertexMaps.matrixIndices || !skin->vertexMaps.matrixWeights ||
	    !skin->boneData.invBoneToSkinMat ||
	    skin->boneData.numBones == 0 || skin->boneData.numBones > 256u) {
		return nullptr;
	}

	// A cache hit also pins both spans for replay. Advance before lookup or eviction
	// can recycle geometry still referenced by draws from this frame.
	const uint64_t curFid = dev->CurrentFrameId();
	if (curFid != m_lastFid) { m_lastFid = curFid; DrainDeferred(curFid); }

	// O(1) direct-mapped fast path (hits ~99% of active ped skins without unordered_map bucket chasing).
	auto &fs = m_geomFast[(reinterpret_cast<uintptr_t>(geom) >> 4u) & kGeomFastMask];
	if (geom->lockedSinceLastInst == 0 && fs.geom == geom && fs.cg && fs.cg->meshSerial == geom->mesh->serialNum) {
		fs.cg->lastUsedFid = curFid;
		return fs.cg;
	}

	if (geom->lockedSinceLastInst != 0) {
		if (HasPending())
			Flush(dev);
		EvictGeometry(geom);
		if (geom->repEntry != nullptr)
			return nullptr;
	}

	auto it = m_cache.find(geom);
	if (it != m_cache.end()) {
		if (it->second.meshSerial == geom->mesh->serialNum) {
			it->second.lastUsedFid = curFid;
			fs.geom = geom; fs.cg = &it->second;
			return &it->second;
		}
		if (HasPending())
			Flush(dev);
		EvictGeometry(geom);
	}

	const uint32_t nVerts = static_cast<uint32_t>(geom->numVertices);
	const uint32_t nSkinBones = skin->boneData.numBones;
	const rw::RpMeshHeader *mh = geom->mesh;
	if ((mh->flags & rw::kRpMeshHeaderLinelist) != 0)
		return nullptr;

	const rw::RwV3d  *pos   = geom->morphTarget[0].verts;
	const rw::RwV3d  *norms = (geom->flags & rw::kRpGeomNormals) ? geom->morphTarget[0].normals : nullptr;
	const rw::RwRGBA *cols  = (geom->flags & rw::kRpGeomPrelit) ? geom->preLitLum : nullptr;
	const rw::RwV2d  *uv0   = geom->texCoords[0];
	const uint32_t   *bIdx  = skin->vertexMaps.matrixIndices;
	const float      *bWts  = skin->vertexMaps.matrixWeights;
	const uint32_t    maxW  = skin->vertexMaps.maxWeights;
	const uint32_t    nUsed = skin->boneData.numUsedBones;
	const uint8_t    *uList = skin->boneData.usedBoneList;

	struct SkinVertPackCtx {
		const rw::RwV3d  *pos;
		const rw::RwV3d  *norms;
		const rw::RwRGBA *cols;
		const rw::RwV2d  *uv0;
		const uint32_t   *bIdx;
		const float      *bWts;
		uint32_t          maxW;
		uint32_t          nSkinBones;
		uint32_t          nUsedBones;
		const uint8_t    *usedBoneList;
		mc::gfx::CanonicalSkinnedVertex *dst;
	};
	m_scratchVerts.resize(nVerts);
	SkinVertPackCtx vctx{ pos, norms, cols, uv0, bIdx, bWts, maxW, nSkinBones, nUsed, uList, m_scratchVerts.data() };
	JobSystem::Instance().ParallelFor(nVerts, 1024u, [](uint32_t begin, uint32_t end, void *p) {
		const auto &c = *static_cast<const SkinVertPackCtx *>(p);
		for (uint32_t i = begin; i < end; ++i) {
			auto &v = c.dst[i];
			v.base.pos[0] = c.pos[i].x;
			v.base.pos[1] = c.pos[i].y;
			v.base.pos[2] = c.pos[i].z;
			v.base.packedNormal = c.norms ? PackSnorm10(c.norms[i])
			                              : PackSnorm10(0.0f, 0.0f, 1.0f);
			const uint32_t col = c.cols
				? (static_cast<uint32_t>(c.cols[i].r) | (static_cast<uint32_t>(c.cols[i].g) << 8u) |
				   (static_cast<uint32_t>(c.cols[i].b) << 16u) | (static_cast<uint32_t>(c.cols[i].a) << 24u))
				: 0xFFFFFFFFu;
			v.base.dayCol   = col;
			v.base.nightCol = col;
			v.base.uv0[0]   = c.uv0 ? c.uv0[i].u : 0.0f;
			v.base.uv0[1]   = c.uv0 ? c.uv0[i].v : 0.0f;

			PackSkinVertexWeights(&c.bWts[i * 4], c.bIdx[i], c.maxW, c.nSkinBones, c.nUsedBones, c.usedBoneList,
			                      v.packedWeights, v.packedBones);
		}
	}, &vctx);

	uint32_t maxExpanded = 0u;
	if (!ComputeBoundedExpandedIndices(*mh, m_maxIndices, maxExpanded))
		return nullptr;

	m_scratchIndices.clear();
	m_scratchIndices.reserve(maxExpanded);
	const rw::RpMesh *rwMeshes = rw::FirstMesh(mh);
	const bool isStrip = (mh->flags & rw::kRpMeshHeaderTristrip) != 0;
	const bool isFan   = (mh->flags & rw::kRpMeshHeaderTrifan) != 0;

	CachedSkinnedGeometry entry{};
	entry.vertCount  = nVerts;
	entry.meshSerial = mh->serialNum;
	entry.numBones   = nSkinBones;
	entry.hasNormals = (norms != nullptr);
	entry.invBind.assign(skin->boneData.invBoneToSkinMat, skin->boneData.invBoneToSkinMat + nSkinBones);
	entry.submeshes.resize(mh->numMeshes);

	for (uint16_t m = 0; m < mh->numMeshes; ++m) {
		const rw::RpMesh &rm = rwMeshes[m];
		auto &cs = entry.submeshes[m];
		cs.indexStart = static_cast<uint32_t>(m_scratchIndices.size());
		if (rm.indices && rm.numIndices >= 3u) {
			if (isStrip) {
				for (uint32_t k = 0; k + 2u < rm.numIndices; ++k) {
					const uint16_t i0 = rm.indices[k], i1 = rm.indices[k + 1], i2 = rm.indices[k + 2];
					if (i0 == i1 || i1 == i2 || i0 == i2) continue;
					if ((k & 1u) == 0u) {
						m_scratchIndices.push_back(i0); m_scratchIndices.push_back(i1); m_scratchIndices.push_back(i2);
					} else {
						m_scratchIndices.push_back(i0); m_scratchIndices.push_back(i2); m_scratchIndices.push_back(i1);
					}
				}
			} else if (isFan) {
				const uint16_t i0 = rm.indices[0];
				for (uint32_t k = 1u; k + 1u < rm.numIndices; ++k) {
					const uint16_t i1 = rm.indices[k], i2 = rm.indices[k + 1];
					if (i0 == i1 || i1 == i2 || i0 == i2) continue;
					m_scratchIndices.push_back(i0); m_scratchIndices.push_back(i1); m_scratchIndices.push_back(i2);
				}
			} else {
				for (uint32_t k = 0; k + 2u < rm.numIndices; k += 3u) {
					const uint16_t i0 = rm.indices[k], i1 = rm.indices[k + 1], i2 = rm.indices[k + 2];
					if (i0 == i1 || i1 == i2 || i0 == i2) continue;
					m_scratchIndices.push_back(i0); m_scratchIndices.push_back(i1); m_scratchIndices.push_back(i2);
				}
			}
		}
		cs.indexCount = static_cast<uint32_t>(m_scratchIndices.size()) - cs.indexStart;
		if (cols) {
			for (uint32_t k = 0; k < cs.indexCount; ++k) {
				const uint32_t vi = m_scratchIndices[cs.indexStart + k];
				if (vi < nVerts && cols[vi].a < 255u) { cs.hasVertexAlpha = true; break; }
			}
		}
	}

	const uint32_t totalIdx = static_cast<uint32_t>(m_scratchIndices.size());
	if (totalIdx == 0) return nullptr;

	auto tryEvictLru = [&]() -> bool {
		// Evict oldest unused geometry (>32 frames old, strictly beyond kRetireDelayFrames=16) and reclaim
		// its VB/IB spans immediately so the retry AllocSpan() succeeds on the very next iteration.
		auto oldestIt = m_cache.end();
		uint64_t oldestFid = UINT64_MAX;
		for (auto it = m_cache.begin(); it != m_cache.end(); ++it) {
			if (curFid > it->second.lastUsedFid + 32u && it->second.lastUsedFid < oldestFid) {
				oldestFid = it->second.lastUsedFid;
				oldestIt  = it;
			}
		}
		if (oldestIt == m_cache.end()) return false;
		const rw::RpGeometry *geomKey = oldestIt->first;
		auto &fs = m_geomFast[(reinterpret_cast<uintptr_t>(geomKey) >> 4u) & kGeomFastMask];
		if (fs.geom == geomKey) { fs.geom = nullptr; fs.cg = nullptr; }
		FreeSpan(m_vbFree, oldestIt->second.baseVertex, oldestIt->second.vertCount);
		FreeSpan(m_ibFree, oldestIt->second.firstIndex, oldestIt->second.totalIndices);
		m_cache.erase(oldestIt);
		return true;
	};
	uint32_t baseV = 0, firstI = 0;
	while (!AllocSpan(m_vbFree, nVerts, baseV)) {
		if (!tryEvictLru()) return nullptr;
	}
	while (!AllocSpan(m_ibFree, totalIdx, firstI)) {
		if (!tryEvictLru()) {
			FreeSpan(m_vbFree, baseV, nVerts);
			return nullptr;
		}
	}
	entry.lastUsedFid = curFid;

	entry.baseVertex   = baseV;
	entry.firstIndex   = firstI;
	entry.totalIndices = totalIdx;
	for (auto &cs : entry.submeshes)
		cs.indexStart += firstI;

	if (!dev->RecordRetainedUploadSkinnedMesh(baseV, m_scratchVerts.data(), nVerts,
	                                          firstI, m_scratchIndices.data(), totalIdx)) {
		FreeSpan(m_vbFree, baseV, nVerts);
		FreeSpan(m_ibFree, firstI, totalIdx);
		return nullptr;
	}
	if (geom->lockedSinceLastInst != 0)
		const_cast<rw::RpGeometry *>(geom)->lockedSinceLastInst = 0;
	auto res = m_cache.emplace(geom, std::move(entry));
	fs.geom = geom; fs.cg = &res.first->second;
	return &res.first->second;
}

bool PedSkinBatcher::CaptureSkinnedAtomic(mc::gfx::ProxyD3D11Device9 *dev, rw::RpAtomic *atomic,
                                          const rw::RpSkin *skin, const rw::RpHAnimHierarchy *hier)
{
	const SkinHardPass first = m_lastHardPass;
	m_lastHardPass = {};
	auto *trace = (g_manualTrace.load(std::memory_order_relaxed) && dev) ? &dev->SkinCaptureStats() : nullptr;
	if (!dev || !atomic || !atomic->geometry || !atomic->object.object.parent || !skin || !hier ||
	    !skin->boneData.invBoneToSkinMat || hier->numNodes <= 0 || hier->numNodes > 256) {
		if (trace) ++trace->poseFallback;
		return false;
	}

	const CachedSkinnedGeometry *cg = GetOrExtract(dev, atomic->geometry, skin);
	if (!cg || cg->submeshes.size() != atomic->geometry->mesh->numMeshes ||
	    static_cast<uint32_t>(hier->numNodes) < cg->numBones || cg->invBind.size() < cg->numBones) {
		if (trace) ++trace->geometryFallback;
		return false;
	}

	const uint32_t nBones = cg->numBones;
	if (nBones == 0) {
		if (trace) ++trace->poseFallback;
		return false;
	}
	// Reserve 2x3 = 6 float4s/bone so curr+prev bone palettes fit cleanly in one batch.
	if ((m_totalBones + nBones) * 6u > m_maxBoneFloat4s ||
	    m_draws.size() + atomic->geometry->mesh->numMeshes > mc::gfx::RetainedGpuRenderer::kMaxDrawsPerBatch) {
		Flush(dev);
	}

	auto fnGetLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm);
	auto *atmFr = static_cast<rw::RwFrame *>(atomic->object.object.parent);
	const rw::RwMatrix *atmLtm = rw::IsFrameLtmClean(atmFr) ? &atmFr->ltm : fnGetLtm(atmFr);
	if (!atmLtm) {
		if (trace) ++trace->poseFallback;
		return false;
	}

	const uint32_t srcMatOff = static_cast<uint32_t>(m_snapMats.size());
	const bool noMats = (hier->flags & rw::kHAnimNoMatrices) != 0;
	const bool localSpace = !noMats && ((hier->flags & rw::kHAnimLocalSpaceMat) != 0);

	m_snapMats.resize(srcMatOff + nBones);
	if (noMats) {
		if (!hier->pNodeInfo) {
			if (trace) ++trace->poseFallback;
			m_snapMats.resize(srcMatOff);
			return false;
		}
		for (uint32_t b = 0; b < nBones; ++b) {
			const rw::RwMatrix *ltm = hier->pNodeInfo[b].pFrame ? fnGetLtm(hier->pNodeInfo[b].pFrame) : atmLtm;
			m_snapMats[srcMatOff + b] = ltm ? *ltm : *atmLtm;
		}
	} else {
		if (!hier->pMatrixArray) {
			if (trace) ++trace->poseFallback;
			m_snapMats.resize(srcMatOff);
			return false;
		}
		memcpy(&m_snapMats[srcMatOff], hier->pMatrixArray, nBones * sizeof(rw::RwMatrix));
	}

	// Compute conservative world bounding sphere enclosing all live bone positions (+1.5m padding for limbs/accessories).
	float pedSphere[4] = { atmLtm->pos.x, atmLtm->pos.y, atmLtm->pos.z, 2.0f };
	float headPos[3]   = { atmLtm->pos.x, atmLtm->pos.y, atmLtm->pos.z };
	float headOffsetZ  = 0.95f;
	{
		float minX = 1e30f, minY = 1e30f, minZ = 1e30f;
		float maxX = -1e30f, maxY = -1e30f, maxZ = -1e30f;
		float topX = atmLtm->pos.x, topY = atmLtm->pos.y, topZ = atmLtm->pos.z;
		for (uint32_t b = 0; b < nBones; ++b) {
			const rw::RwV3d &p = m_snapMats[srcMatOff + b].pos;
			float wx = p.x, wy = p.y, wz = p.z;
			if (localSpace) {
				wx = p.x * atmLtm->right.x + p.y * atmLtm->up.x + p.z * atmLtm->at.x + atmLtm->pos.x;
				wy = p.x * atmLtm->right.y + p.y * atmLtm->up.y + p.z * atmLtm->at.y + atmLtm->pos.y;
				wz = p.x * atmLtm->right.z + p.y * atmLtm->up.z + p.z * atmLtm->at.z + atmLtm->pos.z;
			}
			if (wx < minX) minX = wx;
			if (wy < minY) minY = wy;
			if (wz < minZ) minZ = wz;
			if (wx > maxX) maxX = wx;
			if (wy > maxY) maxY = wy;
			if (wz > maxZ) { maxZ = wz; topX = wx; topY = wy; topZ = wz; }
		}
		if (minX <= maxX) {
			pedSphere[0] = 0.5f * (minX + maxX);
			pedSphere[1] = 0.5f * (minY + maxY);
			pedSphere[2] = 0.5f * (minZ + maxZ);
			const float hx = 0.5f * (maxX - minX);
			const float hy = 0.5f * (maxY - minY);
			const float hz = 0.5f * (maxZ - minZ);
			pedSphere[3] = sqrtf(hx * hx + hy * hy + hz * hz) + 1.5f;
			headPos[0]   = topX;
			headPos[1]   = topY;
			headPos[2]   = topZ;
			headOffsetZ  = 0.25f;
		}
	}

	const uint32_t boneOffset = m_totalBones;
	const size_t drawStart = m_draws.size();
	const rw::RpMesh *rwMeshes = rw::FirstMesh(atomic->geometry->mesh);
	if ((*reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyRsCount) |
	     *reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyTssCount)) != 0u) {
		reinterpret_cast<void(__cdecl *)()>(gta::kRwD3D9RenderStateFlush)();
	}
	const auto &rs = dev->SnapshotRetainedRenderStates();
	const bool compatibleBlend = !rs.alphaBlend || (rs.srcBlend == D3DBLEND_SRCALPHA &&
	                             rs.dstBlend == D3DBLEND_INVSRCALPHA && rs.blendOp == D3DBLENDOP_ADD);
	const uint64_t curFid = dev->CurrentFrameId();
	const bool softPass = IsSkinSoftPass(first, atomic, curFid, rs.alphaRef, rs.alphaFuncLess, rs.zWrite, compatibleBlend);
	const SkinHardPass next = rs.alphaFuncGreaterEqual && rs.zWrite && compatibleBlend
		? SkinHardPass{ atomic, curFid, rs.alphaRef + static_cast<uint32_t>(rs.alphaFuncActive) } : SkinHardPass{};
	if (rs.nonLinearFog || !rs.zEnable || rs.stencilEnable || (rs.colorWriteMask & 0xFu) != 0xFu || (rs.alphaFuncUnsupported && !softPass)) {
		if (trace) ++trace->poseFallback;
		m_snapMats.resize(srcMatOff);
		return false;
	}
	const uint32_t geomFlags = atomic->geometry->flags;
	const bool modMatCol = (geomFlags & rw::kRpGeomModulateMatCol) != 0;
	const bool hasPrelit = (geomFlags & rw::kRpGeomPrelit) != 0;
	const bool hasLight  = (geomFlags & rw::kRpGeomLight) != 0;
	if (!hasLight && !hasPrelit) {
		if (trace) ++trace->geometryFallback;
		m_snapMats.resize(srcMatOff);
		return false;
	}

	// Sample live RenderWare pAmbient & pDirect set by CPed::SetupLighting() (runs inside TryCaptureSkinnedSeh's
	// __try/__except boundary — zero VirtualQuery syscalls per ped).
	float ambRgb[3] = { 0.45f, 0.45f, 0.45f };
	float sunRgb[3] = { 0.0f,  0.0f,  0.0f  };
	float sunDir[3] = { 0.0f,  0.0f, -1.0f  };
	const rw::RpLight *pAmb = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightAmbient);
	const rw::RpLight *pDir = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightDirect);
	if (pAmb && reinterpret_cast<uintptr_t>(pAmb) >= 0x10000u) {
		if (pAmb->object.object.flags & rw::kRpLightAtomicsFlag) {
			ambRgb[0] = pAmb->color.r;
			ambRgb[1] = pAmb->color.g;
			ambRgb[2] = pAmb->color.b;
		} else {
			ambRgb[0] = ambRgb[1] = ambRgb[2] = 0.0f;
		}
	}
	if (pDir && reinterpret_cast<uintptr_t>(pDir) >= 0x10000u &&
	    (pDir->object.object.flags & rw::kRpLightAtomicsFlag)) {
		sunRgb[0] = pDir->color.r;
		sunRgb[1] = pDir->color.g;
		sunRgb[2] = pDir->color.b;
		if (pDir->object.object.parent) {
			auto *lFr = static_cast<rw::RwFrame *>(pDir->object.object.parent);
			const rw::RwMatrix *lLtm = rw::IsFrameLtmClean(lFr) ? &lFr->ltm : fnGetLtm(lFr);
			if (lLtm) {
				sunDir[0] = lLtm->at.x;
				sunDir[1] = lLtm->at.y;
				sunDir[2] = lLtm->at.z;
			}
		}
	}

	// Point lights near the ped: GTA adds them as up to 6 extra directional RpLights (CPointLights::
	// GenerateLightsAffectingObject -> AddAnExtraDirectionalLight) and vanilla RW lights the skin with them.
	// Folded into one light weighted by strength (exact for a single lamp); the part that cancels out goes to ambient.
	float exCol[3] = { 0.0f, 0.0f, 0.0f }, exAmb[3] = { 0.0f, 0.0f, 0.0f }, exDir[3] = { 0.0f, 0.0f, -1.0f };
	{
		const rw::RpLight *const *pEx = reinterpret_cast<const rw::RpLight *const *>(gta::kLightExtraDirs);
		float sum[3] = { 0.0f, 0.0f, 0.0f }, col[3] = { 0.0f, 0.0f, 0.0f }, wSum = 0.0f;
		for (int i = 0; i < 6; ++i) {
			const rw::RpLight *l = pEx[i];
			if (!l || reinterpret_cast<uintptr_t>(l) < 0x10000u || !(l->object.object.flags & rw::kRpLightAtomicsFlag) ||
			    !l->object.object.parent) continue;
			auto *fr = static_cast<rw::RwFrame *>(l->object.object.parent);
			const rw::RwMatrix *lm = rw::IsFrameLtmClean(fr) ? &fr->ltm : fnGetLtm(fr);
			const float w = (std::max)((std::max)(l->color.r, l->color.g), l->color.b);
			if (!lm || !(w > 0.0f)) continue;
			sum[0] += w * lm->at.x; sum[1] += w * lm->at.y; sum[2] += w * lm->at.z; wSum += w;
			col[0] += l->color.r; col[1] += l->color.g; col[2] += l->color.b;
		}
		if (wSum > 0.0f) {
			const float len = sqrtf(sum[0] * sum[0] + sum[1] * sum[1] + sum[2] * sum[2]);
			const float k = (len > 1e-4f) ? (std::min)(len / wSum, 1.0f) : 0.0f;
			for (int c = 0; c < 3; ++c) {
				if (len > 1e-4f) exDir[c] = sum[c] / len;
				exCol[c] = col[c] * k;
				exAmb[c] = col[c] * (1.0f - k) * 0.5f;
			}
		}
	}

	for (uint16_t m = 0; m < atomic->geometry->mesh->numMeshes; ++m) {
		const auto &cs = cg->submeshes[m];
		if (cs.indexCount == 0) {
			if (trace) ++trace->noIndices;
			continue;
		}
		const rw::RpMaterial *mat = rwMeshes[m].material;
		const rw::RwRGBA mCol = (mat && modMatCol) ? mat->color : rw::RwRGBA{ 255, 255, 255, 255 };
		if (modMatCol && mCol.a == 0) {
			if (trace) ++trace->alphaZero;
			continue;
		}

		bool texHasAlpha = false, swapped = false;
		const bool hasSkinUv = (atomic->geometry->flags & (rw::kRpGeomTextured | rw::kRpGeomTextured2)) != 0;
		const rw::RwTexture *skinTex = (hasSkinUv && mat) ? mat->texture : nullptr;
		mc::gfx::D11Texture9 *pTex = skinTex ? ExtractSkinTex(dev, skinTex, texHasAlpha, swapped) : nullptr;
		if ((skinTex && (!pTex || !pTex->Srv())) || (swapped && dev->HasCustomPixelShaderBound())) {
			if (trace) ++trace->textureFallback;
			m_draws.resize(drawStart);
			m_snapMats.resize(srcMatOff);
			return false;
		}

		const SkinLightingProps lp = ComputeSkinLightingProps(
			geomFlags, cg->hasNormals, mat != nullptr,
			mat ? mat->surfaceProps.ambient : 1.0f,
			mat ? mat->surfaceProps.diffuse : 1.0f);
		const float ambS  = lp.ambientScale;
		const float diffS = lp.diffuseScale;

		mc::gfx::SkinnedDrawSubmit sd{};
		memcpy(sd.boundSphere, pedSphere, 16);
		sd.indexStart     = cs.indexStart;
		sd.indexCount     = cs.indexCount;
		sd.baseVertex     = cg->baseVertex;
		sd.boneOffset     = boneOffset;
		sd.prevBoneOffset = boneOffset;
		sd.matColor   = static_cast<uint32_t>(mCol.r) | (static_cast<uint32_t>(mCol.g) << 8u) |
		                (static_cast<uint32_t>(mCol.b) << 16u) | (static_cast<uint32_t>(mCol.a) << 24u);
		sd.ambientRgb[0]  = ambRgb[0] * ambS + exAmb[0] * diffS;
		sd.ambientRgb[1]  = ambRgb[1] * ambS + exAmb[1] * diffS;
		sd.ambientRgb[2]  = ambRgb[2] * ambS + exAmb[2] * diffS;
		{
			auto q = [](float v, float range, uint32_t maxQ) {
				const float t = (std::min)((std::max)(v / range, 0.0f), 1.0f);
				return static_cast<uint32_t>(t * static_cast<float>(maxQ) + 0.5f);
			};
			const uint32_t pc = (q(exCol[0] * diffS, 2.0f, 127u) << 14u) | (q(exCol[1] * diffS, 2.0f, 127u) << 7u) |
			                    q(exCol[2] * diffS, 2.0f, 127u);
			if (pc != 0u) {
				sd.extraLight[0] = static_cast<float>(pc);
				sd.extraLight[1] = static_cast<float>((q(exDir[0] + 1.0f, 2.0f, 2047u) << 11u) | q(exDir[1] + 1.0f, 2.0f, 2047u));
				sd.extraLight[2] = exDir[2];
			}
		}
		sd.sunColorRgb[0] = sunRgb[0] * diffS;
		sd.sunColorRgb[1] = sunRgb[1] * diffS;
		sd.sunColorRgb[2] = sunRgb[2] * diffS;
		sd.sunDir[0]      = sunDir[0];
		sd.sunDir[1]      = sunDir[1];
		sd.sunDir[2]      = sunDir[2];
		const bool isTranslucent = texHasAlpha || VertAlphaBlends(cs.hasVertexAlpha, hasPrelit) || (mCol.a < 255u);
		uint32_t flags = 0;
		if (pTex) flags |= 1u;
		if (lp.useLighting) flags |= 4u;
		flags |= SkinAlphaTestFlags(isTranslucent, rs.alphaFuncActive, softPass);
		if (rs.fogEnable) flags |= 16u;
		if (hasPrelit) flags |= 32u;
		sd.flags      = flags;
		sd.alphaRef   = rs.alphaRefF;
		sd.alphaBlend = (!rs.zWrite || isTranslucent) ? 1u : 0u;
		sd.zWrite     = (!rs.zWrite || (mCol.a < 255u && rs.alphaRef == 0u)) ? 0u : 1u;
		sd.cullMode   = (rs.cullMode <= D3DCULL_NONE) ? 1u : ((rs.cullMode == D3DCULL_CW) ? 2u : 0u);
		if (pTex) {
			dev->RetainTextureInCmd(pTex);
			sd.srcTex       = pTex->D3DTex();
			sd.srcSrv       = pTex->Srv();
			sd.texKey       = pTex->UniqueId();
			sd.texRev       = pTex->ContentRevision();
			sd.texValidMips = static_cast<uint8_t>(pTex->ValidMipCount());
		}
		m_draws.push_back(sd);
	}

	if (m_draws.size() == drawStart) {
		if (trace) trace->Empty(cg->vertCount, nBones);
		m_snapMats.resize(srcMatOff);
		return true;
	}

	const uint32_t drawCnt = static_cast<uint32_t>(m_draws.size() - drawStart);
	static uint64_t s_plRootFid = 0u;
	static const void *s_plRoot = nullptr;
	if (s_plRootFid != curFid) {
		s_plRootFid = curFid;
		s_plRoot    = nullptr;
		const auto *pPlayer = *reinterpret_cast<const uint8_t *const *>(0x00B6F5F0u);
		if (pPlayer && reinterpret_cast<uintptr_t>(pPlayer) >= 0x10000u) {
			const auto *rwObj = *reinterpret_cast<const rw::RwObject *const *>(pPlayer + 0x18u);
			if (rwObj && reinterpret_cast<uintptr_t>(rwObj) >= 0x10000u &&
			    rwObj->parent && reinterpret_cast<uintptr_t>(rwObj->parent) >= 0x10000u) {
				const auto *plFr = static_cast<const rw::RwFrame *>(rwObj->parent);
				s_plRoot = (plFr->root && reinterpret_cast<uintptr_t>(plFr->root) >= 0x10000u)
					? static_cast<const void *>(plFr->root) : static_cast<const void *>(plFr);
			}
		}
	}
	const void *atmRoot = nullptr;
	if (atomic->object.object.parent) {
		const auto *atmFr2 = static_cast<const rw::RwFrame *>(atomic->object.object.parent);
		atmRoot = (atmFr2->root && reinterpret_cast<uintptr_t>(atmFr2->root) >= 0x10000u)
			? static_cast<const void *>(atmFr2->root) : static_cast<const void *>(atmFr2);
	}
	const bool isLocalPlayer = (s_plRoot && atmRoot == s_plRoot);
	if (isLocalPlayer) {
		const auto *pPlayer = *reinterpret_cast<const uint8_t *const *>(0x00B6F5F0u);
		const void *clump = pPlayer ? *reinterpret_cast<const void *const *>(pPlayer + 0x18u) : nullptr;
		bool promoted = false;
		if (RegisterLocalPedSkeleton(clump, hier, static_cast<const rw::RwFrame *>(atomic->object.object.parent),
		                             cg->invBind.data(), nBones, localSpace, noMats, curFid, &promoted)) {
			if (promoted) {
				for (size_t di = 0; di < drawStart; ++di) m_draws[di].flags &= ~0x00100000u;
			}
			for (size_t di = drawStart; di < m_draws.size(); ++di) m_draws[di].flags |= 0x00100000u;
		}
	}
	// Deduplicate bone palettes for modular/multi-atomic custom skins (e.g. Amazing RP 7-atomic peds #175):
	// consecutive atomics of the same clump sharing (hier, boneCount, localSpace, atomicLtm, invBind) reuse
	// the exact same bone slot instead of uploading 7x duplicate palettes and overflowing kMaxBoneFloat4s.
	bool reusedBones = false;
	if (!m_jobs.empty()) {
		BoneJob &prevJob = m_jobs.back();
		if (prevJob.hier == hier && prevJob.boneCount == nBones && prevJob.localSpace == localSpace &&
		    prevJob.drawStart + prevJob.drawCount == static_cast<uint32_t>(drawStart) &&
		    memcmp(&prevJob.atomicLtm, atmLtm, sizeof(rw::RwMatrix)) == 0 &&
		    (prevJob.invBind == cg->invBind.data() ||
		     memcmp(prevJob.invBind, cg->invBind.data(), nBones * sizeof(rw::RwMatrix)) == 0)) {
			for (size_t di = drawStart; di < m_draws.size(); ++di) {
				m_draws[di].boneOffset     = prevJob.dstBoneOffset;
				m_draws[di].prevBoneOffset = prevJob.dstBoneOffset;
			}
			prevJob.drawCount += drawCnt;
			m_snapMats.resize(srcMatOff);
			reusedBones = true;
		}
	}
	if (!reusedBones) {
		m_jobs.push_back({ cg->invBind.data(), reinterpret_cast<uintptr_t>(atomic), srcMatOff, nBones,
		                   boneOffset, static_cast<uint32_t>(drawStart), drawCnt, *atmLtm, localSpace, isLocalPlayer, hier });
		m_totalBones += nBones;
	}
	if (IsSubTickInterpActive()) {
		float pedDispPad = 0.0f;
		const uint32_t pedMotionId = MotionTracker::Instance().TrackAtomic(atomic, dev->CurrentFrameId(), pedDispPad, false, atmLtm);
		if (pedMotionId != 0u) RecordRenderedPedMotion(pedSphere, pedMotionId);
		if (!isLocalPlayer && pedMotionId != 0u && IsLocalVehOccupantRoot(static_cast<const rw::RwFrame *>(atmRoot)))
			for (size_t di = drawStart; di < m_draws.size(); ++di) { m_draws[di].motionId = pedMotionId; m_draws[di].boundSphere[3] += 6.0f; }
		World2DAnchorCollector::Instance().RecordPedAnchor(headPos, headOffsetZ, pedMotionId);
	}
	m_lastHardPass = next;
	return true;
}

void PedSkinBatcher::SolveBoneJobsRange(uint32_t begin, uint32_t end, void *ctx)
{
	auto *self = static_cast<PedSkinBatcher *>(ctx);
	const bool doSubTick = self->m_solveSubTick;
	for (uint32_t j = begin; j < end; ++j) {
		const BoneJob &job = self->m_jobs[j];
		const rw::RwMatrix *invBind = job.invBind;
		BonePose *currPoses = doSubTick ? (self->m_posesBuf[self->m_solvePoseBuf].data() + self->m_solvePoseBase + job.dstBoneOffset) : nullptr;
		const BoneJobOut &inOut = self->m_jobOut[j];
		const bool computeDelta = doSubTick && (inOut.deltaBoneOff != 0xFFFFFFFFu) && inOut.prevSnap && inOut.prevPoses;
		bool anyMoved = false;
		float maxBd2 = 0.0f;

		for (uint32_t b = 0; b < job.boneCount; ++b) {
			const rw::RwMatrix &srcMat = self->m_snapMats[job.srcMatOffset + b];
			rw::RwMatrix tmp{}, worldM{};
			MulRwMatrixSse2(invBind[b], srcMat, tmp);
			if (job.localSpace)
				MulRwMatrixSse2(tmp, job.atomicLtm, worldM);
			else
				worldM = tmp;
			StoreBoneTransposed3x4(worldM, &self->m_solveBonesDst[(job.dstBoneOffset + b) * 12u]);

			if (currPoses) {
				rw::RwMatrix nodeWorld{};
				if (job.localSpace)
					MulRwMatrixSse2(srcMat, job.atomicLtm, nodeWorld);
				else
					nodeWorld = srcMat;
				BonePose &curr = currPoses[b];
				ExtractNodePoseSk(nodeWorld, curr.pos, curr.quat, curr.flipped);

				if (computeDelta) {
					float *dst = self->m_solveBonesDst + static_cast<size_t>(inOut.deltaBoneOff + b) * 12u;
					const BonePose &prev = inOut.prevPoses[b];
					const bool aimLock = job.isLocalPlayer && self->m_solveLocalAiming;
					const float ndx = aimLock ? (inOut.prevSnap->rootPos[0] - job.atomicLtm.pos.x) : (prev.pos[0] - curr.pos[0]);
					const float ndy = aimLock ? (inOut.prevSnap->rootPos[1] - job.atomicLtm.pos.y) : (prev.pos[1] - curr.pos[1]);
					const float ndz = aimLock ? (inOut.prevSnap->rootPos[2] - job.atomicLtm.pos.z) : (prev.pos[2] - curr.pos[2]);
					const float bd2 = ndx * ndx + ndy * ndy + ndz * ndz;
					float backQ[4];
					if (aimLock) {
						backQ[0] = 0.0f; backQ[1] = 0.0f; backQ[2] = 0.0f; backQ[3] = 1.0f;
					} else {
						QuatMulConjB(prev.quat, curr.quat, backQ);
					}
					if (prev.flipped == curr.flipped && bd2 <= self->m_solveMaxDistSq && backQ[3] >= 0.258f &&
					    (bd2 > 1e-8f || backQ[3] < 0.9999995f)) {
						dst[0] = curr.pos[0]; dst[1] = curr.pos[1]; dst[2] = curr.pos[2]; dst[3] = 0.0f;
						dst[4] = ndx;         dst[5] = ndy;         dst[6] = ndz;         dst[7] = 0.0f;
						dst[8] = backQ[0];    dst[9] = backQ[1];    dst[10] = backQ[2];   dst[11] = backQ[3];
						anyMoved = true;
						if (bd2 > maxBd2) maxBd2 = bd2;
					} else {
						dst[0] = 0.0f; dst[1] = 0.0f; dst[2]  = 0.0f; dst[3]  = 0.0f;
						dst[4] = 0.0f; dst[5] = 0.0f; dst[6]  = 0.0f; dst[7]  = 0.0f;
						dst[8] = 0.0f; dst[9] = 0.0f; dst[10] = 0.0f; dst[11] = 1.0f;
					}
				}
			}
		}

		if (doSubTick) {
			self->m_jobOut[j].anyMoved = anyMoved;
			self->m_jobOut[j].dispPad  = anyMoved ? sqrtf(maxBd2) : 0.0f;
		}
	}
}

void PedSkinBatcher::Flush(mc::gfx::ProxyD3D11Device9 *dev)
{
	if (!dev || m_draws.empty() || m_jobs.empty() || m_totalBones == 0) {
		ResetFrame();
		return;
	}

	const uint32_t nJobs = static_cast<uint32_t>(m_jobs.size());
	const bool subTick = IsSubTickInterpActive();
	const bool localAiming = subTick && mc::input::Camera1000Hz::Instance().IsSimAimingYawLocked();
	m_solveSubTick     = subTick;
	m_solveLocalAiming = localAiming;
	m_solveMaxDistSq   = subTick ? MotionTracker::Instance().FrameMaxDistSq() : 144.0f;
	uint32_t totalBonesUploaded = m_totalBones;

	uint32_t boneArenaOff = UINT32_MAX;
	auto acquireBoneDst = [&](uint32_t bones) -> float * {
		if (float *p = dev->AllocRetainedSkinnedBones(bones * 3u, boneArenaOff))
			return p;
		m_boneFloat4s.resize(static_cast<size_t>(bones) * 12u);
		return m_boneFloat4s.data();
	};

	if (subTick) {
		const uint64_t curFrame = dev->CurrentFrameId();
		const uint32_t maxBones = m_maxBoneFloat4s / 3u;
		const uint8_t curBuf = static_cast<uint8_t>(curFrame & 1u);
		if (m_posesFrameId[curBuf] != curFrame) {
			m_posesBuf[curBuf].clear();
			m_posesFrameId[curBuf] = curFrame;
		}
		const uint32_t batchPoseBase = static_cast<uint32_t>(m_posesBuf[curBuf].size());
		m_posesBuf[curBuf].resize(batchPoseBase + m_totalBones);
		m_solvePoseBuf  = curBuf;
		m_solvePoseBase = batchPoseBase;
		m_jobOut.resize(nJobs);
		// Pre-resolve map entries & assign disjoint delta slots BEFORE ParallelFor (zero map mutation on workers!).
		for (uint32_t j = 0; j < nJobs; ++j) {
			const BoneJob &job = m_jobs[j];
			auto &history = m_prevBones[job.atomicKey];
			BoneJobOut &jo = m_jobOut[j];
			jo.mutSnap      = &history;
			jo.prevSnap     = nullptr;
			jo.prevPoses    = nullptr;
			jo.deltaBoneOff = 0xFFFFFFFFu;
			jo.dispPad      = 0.0f;
			jo.anyMoved     = false;

			// Another flush may have submitted this atomic already. Only read the previous tick's pose.
			const uint8_t pb = curBuf ^ 1u;
			const BoneFrame &snap = history.poses[pb];
			if (snap.frameId + 1u == curFrame && snap.boneCount == job.boneCount &&
			    m_posesFrameId[pb] == snap.frameId &&
			    snap.poseOff + snap.boneCount <= m_posesBuf[pb].size() &&
			    totalBonesUploaded + job.boneCount <= maxBones) {
				const float rdx = snap.rootPos[0] - job.atomicLtm.pos.x;
				const float rdy = snap.rootPos[1] - job.atomicLtm.pos.y;
				const float rdz = snap.rootPos[2] - job.atomicLtm.pos.z;
				if (rdx * rdx + rdy * rdy + rdz * rdz <= m_solveMaxDistSq) {
					jo.prevSnap     = &snap;
					jo.prevPoses    = m_posesBuf[pb].data() + snap.poseOff;
					jo.deltaBoneOff = totalBonesUploaded;
					totalBonesUploaded += job.boneCount;
				}
			}
		}
		m_solveBonesDst = acquireBoneDst(totalBonesUploaded);
		JobSystem::Instance().ParallelFor(nJobs, 12u, &SolveBoneJobsRange, this);

		for (uint32_t j = 0; j < nJobs; ++j) {
			const BoneJob &job = m_jobs[j];
			const BoneJobOut &jo = m_jobOut[j];
			const uint32_t prevOff = (jo.anyMoved && jo.deltaBoneOff != 0xFFFFFFFFu)
				? jo.deltaBoneOff : job.dstBoneOffset;
			for (uint32_t di = 0; di < job.drawCount; ++di) {
				auto &d = m_draws[job.drawStart + di];
				d.prevBoneOffset  = prevOff;
				d.boundSphere[3] += jo.dispPad;
				if (job.isLocalPlayer && localAiming)
					d.flags |= 65536u;
			}
			BoneFrame &snap = jo.mutSnap->poses[curBuf];
			snap.frameId    = curFrame;
			snap.boneCount  = job.boneCount;
			snap.poseOff    = batchPoseBase + job.dstBoneOffset;
			snap.rootPos[0] = job.atomicLtm.pos.x;
			snap.rootPos[1] = job.atomicLtm.pos.y;
			snap.rootPos[2] = job.atomicLtm.pos.z;
		}
		if ((curFrame & 0xFFu) == 0u) {
			for (auto it = m_prevBones.begin(); it != m_prevBones.end(); ) {
				const auto &poses = it->second.poses;
				if (curFrame > poses[0].frameId + 64u && curFrame > poses[1].frameId + 64u)
					it = m_prevBones.erase(it);
				else ++it;
			}
		}
	} else {
		m_solveBonesDst = acquireBoneDst(m_totalBones);
		JobSystem::Instance().ParallelFor(nJobs, 12u, &SolveBoneJobsRange, this);
	}

	size_t patchJobStart = m_framePatchJobs.size();
	if (subTick) {
		const uint64_t curFrame = dev->CurrentFrameId();
		if (m_framePatchId != curFrame) {
			m_framePatchJobs.clear();
			m_frameDeltas.clear();
			m_framePatchId = curFrame;
		}
		patchJobStart = m_framePatchJobs.size();
		for (uint32_t j = 0; j < nJobs; ++j) {
			const BoneJob &job = m_jobs[j];
			const BoneJobOut &jo = m_jobOut[j];
			jo.mutSnap->lastDeltaOff = UINT32_MAX;
			if (jo.anyMoved && jo.deltaBoneOff != 0xFFFFFFFFu) {
				const uint32_t dataOff = static_cast<uint32_t>(m_frameDeltas.size());
				jo.mutSnap->lastDeltaOff = dataOff;
				const size_t nFloats = static_cast<size_t>(job.boneCount) * 12u;
				const float *src = m_solveBonesDst + static_cast<size_t>(jo.deltaBoneOff) * 12u;
				m_frameDeltas.resize(dataOff + nFloats);
				memcpy(m_frameDeltas.data() + dataOff, src, nFloats * sizeof(float));
				m_framePatchJobs.push_back({ job.atomicKey, UINT32_MAX, jo.deltaBoneOff, job.boneCount, dataOff, job.isLocalPlayer });
			}
		}
	}

	mc::gfx::RetainedFrameEnv env{};
	dev->FillRetainedFrameEnv(env);
	const uint32_t sliceIdx = (boneArenaOff != UINT32_MAX)
		? dev->SubmitRetainedSkinnedBatchPrealloc(env, m_draws.data(), static_cast<uint32_t>(m_draws.size()),
		                                          boneArenaOff, totalBonesUploaded * 3u)
		: dev->SubmitRetainedSkinnedBatch(env, m_draws.data(), static_cast<uint32_t>(m_draws.size()),
		                                  m_solveBonesDst, totalBonesUploaded * 3u);
	if (g_manualTrace.load(std::memory_order_relaxed)) {
		auto &stats = dev->SkinCaptureStats();
		if (sliceIdx == UINT32_MAX) stats.failedItems += static_cast<uint32_t>(m_draws.size());
		else stats.bones += totalBonesUploaded;
	}
	m_solveBonesDst = nullptr;
	if (subTick) {
		if (sliceIdx != UINT32_MAX) {
			for (size_t k = patchJobStart; k < m_framePatchJobs.size(); ++k)
				m_framePatchJobs[k].sliceIdx = sliceIdx;
		} else {
			m_framePatchJobs.resize(patchJobStart);
		}
	}
	ResetFrame();
}

void PedSkinBatcher::HandoffLocalPedExitCarry(mc::gfx::ProxyD3D11Device9 *dev, const LiveRigidDelta *deltas, uint32_t count)
{
	if (!dev || m_framePatchId != dev->CurrentFrameId() || m_framePatchJobs.empty()) return;
	for (const auto &pj : m_framePatchJobs) {
		if (!pj.isLocalPlayer) continue;
		auto it = m_prevBones.find(pj.atomicKey);
		if (it != m_prevBones.end()) {
			for (auto &pd : it->second.prevDeltas) pd.hasPrev = 0u;
		}
		float *raw = m_frameDeltas.data() + pj.deltaDataOff;
		const bool applyExit = (deltas != nullptr && count >= pj.boneCount);
		for (uint32_t b = 0; b < pj.boneCount; ++b) {
			float *dst = raw + static_cast<size_t>(b) * 12u;
			if (applyExit) {
				dst[0] = deltas[b].pivot[0];     dst[1] = deltas[b].pivot[1];     dst[2] = deltas[b].pivot[2];     dst[3] = 0.0f;
				dst[4] = deltas[b].deltaPos[0];  dst[5] = deltas[b].deltaPos[1];  dst[6] = deltas[b].deltaPos[2];  dst[7] = 0.0f;
				dst[8] = deltas[b].deltaQuat[0]; dst[9] = deltas[b].deltaQuat[1]; dst[10] = deltas[b].deltaQuat[2]; dst[11] = deltas[b].deltaQuat[3];
			} else {
				dst[4] = dst[5] = dst[6] = 0.0f;
				dst[8] = dst[9] = dst[10] = 0.0f; dst[11] = 1.0f;
			}
		}
		dev->PatchSubmittedSkinnedDeltas(pj.sliceIdx, pj.deltaBoneOff * 3u, raw, pj.boneCount * 3u);
	}
}

void PedSkinBatcher::PatchHandoffUPrev(mc::gfx::ProxyD3D11Device9 *dev, float uPrev)
{
	if (!dev || m_framePatchId != dev->CurrentFrameId() || m_framePatchJobs.empty())
		return;
	const bool spikeClear = (uPrev < 0.0f);
	const float effU = spikeClear ? 0.0f : ((uPrev > 0.98f) ? 0.98f : uPrev);
	const bool applyCarry = (effU > 1e-4f);
	for (const auto &pj : m_framePatchJobs) {
		auto it = m_prevBones.find(pj.atomicKey);
		if (it == m_prevBones.end() || it->second.poses[m_framePatchId & 1u].boneCount != pj.boneCount)
			continue;
		PrevBoneSnap &snap = it->second;
		// Each pass consumes the same carry. Only the final pose may publish history for the next tick.
		const bool publish = pj.deltaDataOff == snap.lastDeltaOff;
		const bool useCarry = applyCarry && snap.deltaFrame + 1u == m_framePatchId;
		if (snap.prevDeltas.size() != pj.boneCount)
			snap.prevDeltas.assign(pj.boneCount, BonePrevDelta{});
		float *raw = m_frameDeltas.data() + pj.deltaDataOff;
		bool jobPatched = false;
		for (uint32_t b = 0; b < pj.boneCount; ++b) {
			float *dst = raw + static_cast<size_t>(b) * 12u;
			BonePrevDelta &pd = snap.prevDeltas[b];
			const float bd2 = dst[4] * dst[4] + dst[5] * dst[5] + dst[6] * dst[6];
			const bool boneMoved = (bd2 > 1e-12f || dst[11] < 0.9999999f);
			if (boneMoved) {
				if (pd.hasPrev && useCarry) {
					dst[4] += effU * pd.negDelta[0]; dst[5] += effU * pd.negDelta[1]; dst[6] += effU * pd.negDelta[2];
					float qc[4] = { pd.backQuat[0] * effU, pd.backQuat[1] * effU, pd.backQuat[2] * effU, (1.0f - effU) + pd.backQuat[3] * effU };
					const float qn = sqrtf(qc[0] * qc[0] + qc[1] * qc[1] + qc[2] * qc[2] + qc[3] * qc[3]);
					if (qn > 1e-6f) { const float inv = 1.0f / qn; qc[0] *= inv; qc[1] *= inv; qc[2] *= inv; qc[3] *= inv; }
					else            { qc[0] = qc[1] = qc[2] = 0.0f; qc[3] = 1.0f; }
					float rawQ[4] = { dst[8], dst[9], dst[10], dst[11] };
					QuatMul(qc, rawQ, dst + 8);
					jobPatched = true;
				}
				if (!publish) continue;
				pd.negDelta[0] = dst[4]; pd.negDelta[1] = dst[5]; pd.negDelta[2] = dst[6];
				memcpy(pd.backQuat, dst + 8, 16);
				pd.hasPrev = spikeClear ? 0u : 1u;
			} else if (publish) {
				pd.hasPrev = 0u;
			}
		}
		if (publish) snap.deltaFrame = m_framePatchId;
		if (jobPatched)
			dev->PatchSubmittedSkinnedDeltas(pj.sliceIdx, pj.deltaBoneOff * 3u, raw, pj.boneCount * 3u);
	}
	m_framePatchJobs.clear();
	m_frameDeltas.clear();
}

} // namespace mc::retained
