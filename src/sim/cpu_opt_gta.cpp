// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "cpu_opt_gta.h"

#include "../core/config.h"
#include "../core/job_system.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/rw_types.h"
#include "../core/sentinel.h"

#include <algorithm>
#include <atomic>
#include <immintrin.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <vector>
#include <windows.h>

namespace mc::sim {

namespace {

struct Vec3 {
	float x;
	float y;
	float z;
};

using StoreStaticShadowFn = bool(__cdecl *)(
	uint32_t id, uint8_t type, void *tex, const Vec3 *coors,
	float fwdX, float fwdY, float sideX, float sideY,
	int16_t brightness, uint8_t red, uint8_t green, uint8_t blue,
	float shadowDepth, float texScale, float maxDist,
	bool bFromTree, float margin);

constexpr uintptr_t kStoreStaticShadow   = 0x70BA00u;
constexpr uintptr_t kRenderStaticShadows = 0x708300u;
constexpr uintptr_t kTimeMsAddr          = 0xB7CB84u;

constexpr uintptr_t kOcclusionProcess    = 0x7201C0u;
constexpr uintptr_t kIsEntityOccluded    = 0x71FAE0u;
constexpr uintptr_t kNumActiveOccluders  = 0xC73CC0u;
constexpr uintptr_t kUpdateAtomicDnCols  = 0x5D6850u;
constexpr uintptr_t kExtraVertColOffAddr = 0x8D12BCu;
constexpr uintptr_t kRpGeometryLockAddr  = 0x74C7D0u;
constexpr uintptr_t kRpGeometryUnlockAddr = 0x74C800u;

constexpr uint32_t kSets      = 512u;
constexpr uint32_t kWays      = 4u;
constexpr DWORD    kShadowTtl = 1000u;

struct EmptyShadowEntry {
	uint32_t id;
	float    x, y, z;
	float    fx, fy, sx, sy;
	float    depth;
	DWORD    expireMs;
	uint8_t  valid;
};

using IsEntityOccludedFn = bool(__fastcall *)(void *self, void *edx);
using RpGeomLockFn       = void *(__cdecl *)(void *geom, int32_t lockMode);
using RpGeomUnlockFn     = void *(__cdecl *)(void *geom);

StoreStaticShadowFn g_origStore          = nullptr;
IsEntityOccludedFn  g_origIsOccluded     = nullptr;
EmptyShadowEntry    g_cache[kSets][kWays]{};
bool                g_shadowInstalled    = false;
bool                g_occlusionInstalled = false;
bool                g_dnVertColInstalled = false;
bool                g_dnVertColRetained  = true;

inline int32_t Rel32(const void *from, const void *to)
{
	return static_cast<int32_t>(reinterpret_cast<intptr_t>(to) - (reinterpret_cast<intptr_t>(from) + 5));
}

inline DWORD GtaTimeMs()
{
	return *reinterpret_cast<const volatile DWORD *>(kTimeMsAddr);
}

inline uint32_t HashId(uint32_t id)
{
	id ^= id >> 16;
	id *= 0x85EBCA6Bu;
	id ^= id >> 13;
	return id & (kSets - 1u);
}

bool __cdecl HkStoreStaticShadow(
	uint32_t id, uint8_t type, void *tex, const Vec3 *coors,
	float fwdX, float fwdY, float sideX, float sideY,
	int16_t brightness, uint8_t red, uint8_t green, uint8_t blue,
	float shadowDepth, float texScale, float maxDist,
	bool bFromTree, float margin)
{
	if (*reinterpret_cast<const volatile uint8_t *>(kRenderStaticShadows) == 0xC3u)
		return true;

	if (!coors || !g_origStore) {
		return g_origStore
			? g_origStore(id, type, tex, coors, fwdX, fwdY, sideX, sideY,
			              brightness, red, green, blue, shadowDepth, texScale, maxDist, bFromTree, margin)
			: true;
	}

	const DWORD now = GtaTimeMs();
	EmptyShadowEntry *set = g_cache[HashId(id)];
	int matchIdx = -1;
	int victimIdx = 0;
	DWORD oldestExpire = 0xFFFFFFFFu;

	for (int w = 0; w < static_cast<int>(kWays); ++w) {
		const EmptyShadowEntry &e = set[w];
		if (!e.valid) {
			if (victimIdx == 0 && oldestExpire != 0u) {
				victimIdx = w;
				oldestExpire = 0u;
			}
			continue;
		}
		if (e.id == id) {
			matchIdx = w;
			if (static_cast<int32_t>(e.expireMs - now) > 0 &&
			    fabsf(coors->x - e.x) < 0.15f &&
			    fabsf(coors->y - e.y) < 0.15f &&
			    fabsf(coors->z - e.z) < 0.50f &&
			    fabsf(fwdX - e.fx) < 0.05f &&
			    fabsf(fwdY - e.fy) < 0.05f &&
			    fabsf(sideX - e.sx) < 0.05f &&
			    fabsf(sideY - e.sy) < 0.05f &&
			    fabsf(shadowDepth - e.depth) < 0.10f) {
				return false;
			}
		} else if (oldestExpire != 0u) {
			if (static_cast<int32_t>(e.expireMs - now) <= 0) {
				victimIdx = w;
				oldestExpire = 0u;
			} else if (e.expireMs < oldestExpire) {
				victimIdx = w;
				oldestExpire = e.expireMs;
			}
		}
	}

	const bool ok = g_origStore(id, type, tex, coors, fwdX, fwdY, sideX, sideY,
	                            brightness, red, green, blue, shadowDepth, texScale, maxDist, bFromTree, margin);
	if (!ok) {
		const int slot = (matchIdx >= 0) ? matchIdx : victimIdx;
		EmptyShadowEntry &dst = set[slot];
		dst.id       = id;
		dst.x        = coors->x;
		dst.y        = coors->y;
		dst.z        = coors->z;
		dst.fx       = fwdX;
		dst.fy       = fwdY;
		dst.sx       = sideX;
		dst.sy       = sideY;
		dst.depth    = shadowDepth;
		dst.expireMs = now + kShadowTtl + (((id >> 4) & 127u) * 4u);
		dst.valid    = 1u;
	} else if (matchIdx >= 0) {
		set[matchIdx].valid = 0u;
	}
	return ok;
}

void __cdecl HkOcclusionProcess()
{
	*reinterpret_cast<int32_t *>(kNumActiveOccluders) = 0;
}

bool __fastcall HkIsEntityOccluded(void *self, void *edx)
{
	if (*reinterpret_cast<const int32_t *>(kNumActiveOccluders) == 0)
		return false;
	return g_origIsOccluded ? g_origIsOccluded(self, edx) : false;
}

void __cdecl HkUpdateAtomicVertCols(rw::RpAtomic *atomic, float dnBalance)
{
	if (!atomic || !atomic->geometry)
		return;
	rw::RpGeometry *geom = atomic->geometry;
	const int32_t extOff = *reinterpret_cast<const int32_t *>(kExtraVertColOffAddr);
	if (extOff <= 0)
		return;
	auto *ext = reinterpret_cast<rw::CDNGeomExtension *>(reinterpret_cast<uint8_t *>(geom) + extOff);
	ext->currentDNValue = dnBalance;

	const auto *nightCols = reinterpret_cast<const uint8_t *>(ext->nightColTable);
	const auto *dayCols   = reinterpret_cast<const uint8_t *>(ext->dayColTable);
	auto       *dstCols   = reinterpret_cast<uint8_t *>(geom->preLitLum);
	const int32_t nVerts  = geom->numVertices;
	if (!nightCols || !dayCols || !dstCols || nVerts <= 0)
		return;

	// Retained L3 already packs both dayCol & nightCol in Mega-VB and blends them on the GPU via camPosDn.w.
	// Skipping RpGeometryLock(8) + CPU lerp avoids GeometryCache eviction & Mega-VB re-upload on every time tick!
	if (g_dnVertColRetained && g_cfg.retainedStatic && SentinelLevel() >= DegradeLevel::kL3CoupledRetained &&
	    geom->mesh && geom->mesh->numMeshes > 0) {
		bool hasMatFx = false;
		const rw::RpMesh *meshes = rw::FirstMesh(geom->mesh);
		for (uint16_t m = 0; m < geom->mesh->numMeshes; ++m) {
			const rw::RpMaterial *mat = meshes[m].material;
			if (!mat) continue;
			if (mat->pipeline != nullptr) {
				hasMatFx = true;
				break;
			}
			uint32_t passMask = 0;
			memcpy(&passMask, &mat->surfaceProps.specular, sizeof(passMask));
			if ((passMask & 0x1u) != 0u) {
				hasMatFx = true;
				break;
			}
		}
		if (!hasMatFx)
			return;
	}

	reinterpret_cast<RpGeomLockFn>(kRpGeometryLockAddr)(geom, 8);

	float t = dnBalance;
	if (t < 0.0f) t = 0.0f;
	else if (t > 1.0f) t = 1.0f;
	const uint16_t wNight = static_cast<uint16_t>(t * 256.0f + 0.5f);
	const uint16_t wDay   = static_cast<uint16_t>(256u - wNight);

	struct DnBlendCtx {
		const uint8_t *nightCols;
		const uint8_t *dayCols;
		uint8_t       *dstCols;
		uint16_t       wNight;
		uint16_t       wDay;
	} bctx{ nightCols, dayCols, dstCols, wNight, wDay };
	JobSystem::Instance().ParallelFor(static_cast<uint32_t>(nVerts), 1024u, [](uint32_t begin, uint32_t end, void *p) {
		const auto &c = *static_cast<const DnBlendCtx *>(p);
		const __m128i zero   = _mm_setzero_si128();
		const __m128i vwN    = _mm_set1_epi16(static_cast<short>(c.wNight));
		const __m128i vwD    = _mm_set1_epi16(static_cast<short>(c.wDay));
		const __m128i vRound = _mm_set1_epi16(128);
		uint32_t i = begin;
		for (; i + 4u <= end; i += 4u) {
			const size_t off = static_cast<size_t>(i) * 4u;
			const __m128i dn16 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(c.nightCols + off));
			const __m128i dd16 = _mm_loadu_si128(reinterpret_cast<const __m128i *>(c.dayCols + off));
			const __m128i nLo = _mm_unpacklo_epi8(dn16, zero);
			const __m128i dLo = _mm_unpacklo_epi8(dd16, zero);
			const __m128i rLo = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(nLo, vwN), _mm_mullo_epi16(dLo, vwD)), vRound), 8);
			const __m128i nHi = _mm_unpackhi_epi8(dn16, zero);
			const __m128i dHi = _mm_unpackhi_epi8(dd16, zero);
			const __m128i rHi = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(nHi, vwN), _mm_mullo_epi16(dHi, vwD)), vRound), 8);
			_mm_storeu_si128(reinterpret_cast<__m128i *>(c.dstCols + off), _mm_packus_epi16(rLo, rHi));
		}
		for (; i < end; ++i) {
			const size_t off = static_cast<size_t>(i) * 4u;
			for (size_t ch = 0; ch < 4u; ++ch)
				c.dstCols[off + ch] = static_cast<uint8_t>((c.nightCols[off + ch] * c.wNight + c.dayCols[off + ch] * c.wDay + 128u) >> 8u);
		}
	}, &bctx);

	reinterpret_cast<RpGeomUnlockFn>(kRpGeometryUnlockAddr)(geom);
}

} // namespace

bool InstallStaticShadowCache()
{
	if (g_shadowInstalled)
		return true;
	if (!g_cfg.staticShadowCache) {
		LogInfo("StaticShadowCache: disabled in ModernCore.ini");
		return false;
	}
	if (!IsGta10US()) {
		LogInfo("StaticShadowCache: non-1.0US exe - skipped");
		return false;
	}
	if (GetModuleHandleA("ModernFpsBoost.asi") != nullptr) {
		LogInfo("StaticShadowCache: ModernFpsBoost.asi detected - skipped to avoid double hook");
		return false;
	}

	const auto *fn = reinterpret_cast<const uint8_t *>(kStoreStaticShadow);
	if (!IsReadableRange(fn, 5)) {
		LogWarn("StaticShadowCache: 0x%08X unreadable - skipped", static_cast<unsigned>(kStoreStaticShadow));
		return false;
	}

	bool chained = false;
	if (fn[0] == 0xE9u) {
		int32_t prevRel = 0;
		memcpy(&prevRel, fn + 1, 4);
		const uintptr_t prevTarget = (kStoreStaticShadow + 5u) + static_cast<uintptr_t>(static_cast<intptr_t>(prevRel));
		g_origStore = reinterpret_cast<StoreStaticShadowFn>(prevTarget);
		chained = true;
	} else if (fn[0] == 0xA1u && fn[1] == 0x3Cu && fn[2] == 0xF0u && fn[3] == 0xB6u && fn[4] == 0x00u) {
		auto *tr = static_cast<uint8_t *>(VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!tr) {
			LogWarn("StaticShadowCache: trampoline alloc failed - skipped");
			return false;
		}
		memcpy(tr, fn, 5);
		tr[5] = 0xE9u;
		const int32_t backRel = Rel32(tr + 5, reinterpret_cast<const void *>(kStoreStaticShadow + 5u));
		memcpy(tr + 6, &backRel, 4);
		FlushInstructionCache(GetCurrentProcess(), tr, 10);
		g_origStore = reinterpret_cast<StoreStaticShadowFn>(tr);
	} else {
		LogInfo("StaticShadowCache: unexpected bytes at 0x70BA00 (%02X %02X %02X %02X %02X) - skipped",
		        fn[0], fn[1], fn[2], fn[3], fn[4]);
		return false;
	}

	uint8_t jmp[5] = { 0xE9u, 0, 0, 0, 0 };
	const int32_t rel = Rel32(fn, reinterpret_cast<const void *>(&HkStoreStaticShadow));
	memcpy(jmp + 1, &rel, 4);
	if (!PatchBytes(kStoreStaticShadow, nullptr, jmp, 5)) {
		LogWarn("StaticShadowCache: PatchBytes(0x70BA00) failed");
		return false;
	}

	g_shadowInstalled = true;
	LogInfo("StaticShadowCache: active on CShadows::StoreStaticShadow (chained=%d, ttl=%u ms)",
	        chained ? 1 : 0, static_cast<unsigned>(kShadowTtl));
	return true;
}

bool InstallOcclusionOff()
{
	if (g_occlusionInstalled)
		return true;
	if (!g_cfg.occlusionOff) {
		LogInfo("OcclusionOff: disabled in ModernCore.ini");
		return false;
	}
	if (!IsGta10US()) {
		LogInfo("OcclusionOff: non-1.0US exe - skipped");
		return false;
	}

	static constexpr uint8_t kExpect[14] = {
		0x51, 0xA1, 0x14, 0x29, 0xB7, 0x00, 0x53, 0x55, 0x56, 0x57, 0x33, 0xFF, 0x3B, 0xC7
	};
	if (!IsReadableRange(reinterpret_cast<const void *>(kOcclusionProcess), sizeof(kExpect)) ||
	    memcmp(reinterpret_cast<const void *>(kOcclusionProcess), kExpect, sizeof(kExpect)) != 0) {
		LogInfo("OcclusionOff: 0x7201C0 already patched or non-standard - skipped");
		return false;
	}

	uint8_t jmp[5] = { 0xE9u, 0, 0, 0, 0 };
	const int32_t rel = Rel32(reinterpret_cast<const void *>(kOcclusionProcess),
	                          reinterpret_cast<const void *>(&HkOcclusionProcess));
	memcpy(jmp + 1, &rel, 4);
	if (!PatchBytes(kOcclusionProcess, nullptr, jmp, 5)) {
		LogWarn("OcclusionOff: PatchBytes(0x7201C0) failed");
		return false;
	}

	g_occlusionInstalled = true;

	// Also early-out CEntity::IsEntityOccluded (0x71FAE0) before it computes GetBoundCentre -> TransformFromObjectSpace.
	static constexpr uint8_t kExpectOcc[6] = { 0x81, 0xEC, 0xAC, 0x00, 0x00, 0x00 };
	const bool occFastOk = PatchTrampoline(kIsEntityOccluded, 6, kExpectOcc,
	                                       reinterpret_cast<void *>(&HkIsEntityOccluded),
	                                       reinterpret_cast<void **>(&g_origIsOccluded));
	LogInfo("OcclusionOff: 2004 PS2 CPU software occlusion disabled (IsEntityOccluded earlyOut=%d)", occFastOk ? 1 : 0);
	return true;
}

bool InstallBuildingDnVertColOpt(bool retainedGpuActive)
{
	g_dnVertColRetained = retainedGpuActive;
	if (g_dnVertColInstalled)
		return true;
	if (!IsGta10US())
		return false;

	static constexpr uint8_t kExpectDn[16] = {
		0x83, 0xEC, 0x28, 0x8B, 0x44, 0x24, 0x2C, 0xD9,
		0x44, 0x24, 0x30, 0x8B, 0x40, 0x18, 0x8B, 0x0D
	};
	if (!IsReadableRange(reinterpret_cast<const void *>(kUpdateAtomicDnCols), sizeof(kExpectDn)) ||
	    memcmp(reinterpret_cast<const void *>(kUpdateAtomicDnCols), kExpectDn, sizeof(kExpectDn)) != 0) {
		LogInfo("BuildingDnVertColOpt: 0x5D6850 prologue mismatch - skipped");
		return false;
	}

	uint8_t jmp[5] = { 0xE9u, 0, 0, 0, 0 };
	const int32_t rel = Rel32(reinterpret_cast<const void *>(kUpdateAtomicDnCols),
	                          reinterpret_cast<const void *>(&HkUpdateAtomicVertCols));
	memcpy(jmp + 1, &rel, 4);
	if (!PatchBytes(kUpdateAtomicDnCols, nullptr, jmp, 5)) {
		LogWarn("BuildingDnVertColOpt: PatchBytes(0x5D6850) failed");
		return false;
	}

	g_dnVertColInstalled = true;
	LogInfo("BuildingDnVertColOpt: 0x5D6850 hooked (Retained GPU zero-lock skip + SSE2 MatFX fallback)");
	return true;
}

namespace {

constexpr uintptr_t kGetModelInfoFromHashKeyAddr = 0x004C59B0u;
constexpr uintptr_t kGetModelInfoRangeAddr       = 0x004C5A20u;
constexpr uintptr_t kGetUppercaseKeyAddr         = 0x0053CF30u;

using GetUppercaseKeyFn = uint32_t(__cdecl *)(const char *);

struct ModelInfoHashIndex {
	static constexpr uint32_t kHashSize = 65536u;
	static constexpr uint32_t kHashMask = kHashSize - 1u;
	static constexpr int32_t  kEmpty    = -1;

	void *const *ptrs       = nullptr;
	int32_t      limit      = 20000;
	int32_t      indexedMax = -1;
	DWORD        lastBuild  = 0;
	bool         built      = false;
	std::vector<int32_t> head;       // [kHashSize] -> first model index in bucket
	std::vector<int32_t> nextInBkt;  // [indexedMax+1] -> next model index in bucket

	static inline uint32_t ReadKey(const void *mi)
	{
		return *reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(mi) + 4u);
	}

	static inline uint32_t HashKey(uint32_t k)
	{
		k ^= k >> 16u;
		k *= 0x85EBCA6Bu;
		k ^= k >> 13u;
		return k & kHashMask;
	}

	void Rebuild(int32_t maxNeeded)
	{
		const int32_t cap = (std::max)(limit, maxNeeded + 1);
		if (cap <= 0 || cap > 524288)
			return;
		head.assign(kHashSize, kEmpty);
		nextInBkt.assign(static_cast<size_t>(cap), kEmpty);
		// Insert in reverse index order so bucket chains iterate in ascending model index order (matches vanilla!).
		for (int32_t i = cap - 1; i >= 0; --i) {
			const void *mi = ptrs[i];
			if (!mi) continue;
			const uint32_t b = HashKey(ReadKey(mi));
			nextInBkt[static_cast<size_t>(i)] = head[b];
			head[b] = i;
		}
		indexedMax = cap - 1;
		lastBuild  = GetTickCount();
		built      = true;
	}

	void *LookupRange(uint32_t key, int32_t minIdx, int32_t maxIdx, int32_t *outIdx)
	{
		if (minIdx > maxIdx || maxIdx < 0)
			return nullptr;
		if (minIdx < 0) minIdx = 0;

		if (!built || maxIdx > indexedMax)
			Rebuild(maxIdx);

		auto probe = [&]() -> void * {
			if (!built) return nullptr;
			int32_t idx = head[HashKey(key)];
			while (idx != kEmpty) {
				if (idx >= minIdx && idx <= maxIdx) {
					void *mi = ptrs[idx];
					if (mi && ReadKey(mi) == key) {
						if (outIdx) *outIdx = idx;
						return mi;
					}
				}
				if (idx > maxIdx)
					break; // Ascending chain order: no further entry can satisfy idx <= maxIdx.
				idx = nextInBkt[static_cast<size_t>(idx)];
			}
			return nullptr;
		};

		if (void *hit = probe())
			return hit;

		// Coherency guard: if models were added dynamically since last build (>2s ago), rebuild once & re-probe.
		const DWORD now = GetTickCount();
		if (!built || (now - lastBuild) >= 2000u) {
			Rebuild((std::max)(limit - 1, maxIdx));
			return probe();
		}
		return nullptr;
	}
};

ModelInfoHashIndex g_miIndex{};
bool               g_miHashInstalled = false;

void *__cdecl HkGetModelInfoRange(const char *name, int32_t minIndex, int32_t maxIndex)
{
	if (!name || !g_miIndex.ptrs)
		return nullptr;
	const uint32_t key = reinterpret_cast<GetUppercaseKeyFn>(kGetUppercaseKeyAddr)(name);
	return g_miIndex.LookupRange(key, minIndex, maxIndex, nullptr);
}

void *__cdecl HkGetModelInfoFromHashKey(uint32_t key, int32_t *outIndex)
{
	if (!g_miIndex.ptrs)
		return nullptr;
	return g_miIndex.LookupRange(key, 0, g_miIndex.limit - 1, outIndex);
}

} // namespace

bool InstallModelInfoHashOpt()
{
	if (g_miHashInstalled)
		return true;
	if (!IsGta10US())
		return false;

	// Verify 0x4C5A20 prologue + FLA-patched mov eax, [ms_modelInfoPtrs + ecx*4] at 0x4C5A40 (8B 04 8D <imm32>).
	static constexpr uint8_t kExpectRange[11] = {
		0x8B, 0x44, 0x24, 0x04, 0x56, 0x50, 0xE8, 0x05, 0x75, 0x07, 0x00
	};
	const auto *pRange = reinterpret_cast<const uint8_t *>(kGetModelInfoRangeAddr);
	const auto *pMov   = reinterpret_cast<const uint8_t *>(0x004C5A40u);
	if (!IsReadableRange(pRange, 0x38u) ||
	    memcmp(pRange, kExpectRange, sizeof(kExpectRange)) != 0 ||
	    pMov[0] != 0x8Bu || pMov[1] != 0x04u || pMov[2] != 0x8Du) {
		LogInfo("ModelInfoHashOpt: 0x4C5A20 pattern mismatch - skipped");
		return false;
	}

	uintptr_t arrAddr = 0;
	memcpy(&arrAddr, pMov + 3, 4);
	if (arrAddr < 0x10000u || !IsReadableRange(reinterpret_cast<const void *>(arrAddr), 1024u)) {
		LogWarn("ModelInfoHashOpt: invalid ms_modelInfoPtrs=0x%08X - skipped", static_cast<unsigned>(arrAddr));
		return false;
	}

	// Read FLA-patched model limit from 0x4C59D1 (81 F9 <limit>) if present, else default 20000.
	int32_t modelLimit = 20000;
	const auto *pCmp = reinterpret_cast<const uint8_t *>(0x004C59D1u);
	if (IsReadableRange(pCmp, 6) && pCmp[0] == 0x81u && pCmp[1] == 0xF9u) {
		int32_t patchedLim = 0;
		memcpy(&patchedLim, pCmp + 2, 4);
		if (patchedLim >= 20000 && patchedLim <= 524288)
			modelLimit = patchedLim;
	}

	g_miIndex.ptrs  = reinterpret_cast<void *const *>(arrAddr);
	g_miIndex.limit = modelLimit;

	uint8_t jmp[5] = { 0xE9u, 0, 0, 0, 0 };
	int32_t rel = Rel32(pRange, reinterpret_cast<const void *>(&HkGetModelInfoRange));
	memcpy(jmp + 1, &rel, 4);
	if (!PatchBytes(kGetModelInfoRangeAddr, nullptr, jmp, 5))
		return false;

	bool hashKeyOk = false;
	static constexpr uint8_t kExpectHashKey[7] = { 0x8B, 0x54, 0x24, 0x04, 0x33, 0xC9, 0xEB };
	const auto *pHK = reinterpret_cast<const uint8_t *>(kGetModelInfoFromHashKeyAddr);
	if (IsReadableRange(pHK, 0x30u) && memcmp(pHK, kExpectHashKey, sizeof(kExpectHashKey)) == 0) {
		rel = Rel32(pHK, reinterpret_cast<const void *>(&HkGetModelInfoFromHashKey));
		memcpy(jmp + 1, &rel, 4);
		hashKeyOk = PatchBytes(kGetModelInfoFromHashKeyAddr, nullptr, jmp, 5);
	}

	g_miHashInstalled = true;
	LogInfo("ModelInfoHashOpt: O(1) hash active (range=1 hashKey=%d ptrs=0x%08X limit=%d)",
	        hashKeyOk ? 1 : 0, static_cast<unsigned>(arrAddr), modelLimit);
	return true;
}

namespace {

using RegOpenKeyExAFn = LSTATUS(WINAPI *)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
RegOpenKeyExAFn   g_origDsoundRegOpenKeyExA = nullptr;
std::atomic<int>  g_dsoundAplState{ 0 }; // 0=uninit, 1=missing, 2=exists
bool              g_dsoundAplInstalled = false;

LSTATUS WINAPI HkDsoundRegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult)
{
	if (hKey == HKEY_LOCAL_MACHINE && lpSubKey && _stricmp(lpSubKey, "SOFTWARE\\Microsoft\\APL") == 0) {
		const int st = g_dsoundAplState.load(std::memory_order_acquire);
		if (st == 1)
			return ERROR_FILE_NOT_FOUND;
		if (st == 0 && g_origDsoundRegOpenKeyExA) {
			const LSTATUS res = g_origDsoundRegOpenKeyExA(hKey, lpSubKey, ulOptions, samDesired, phkResult);
			g_dsoundAplState.store(res == ERROR_FILE_NOT_FOUND ? 1 : 2, std::memory_order_release);
			return res;
		}
	}
	return g_origDsoundRegOpenKeyExA
		? g_origDsoundRegOpenKeyExA(hKey, lpSubKey, ulOptions, samDesired, phkResult)
		: ERROR_FILE_NOT_FOUND;
}

} // namespace

bool InstallDsoundAplCache()
{
	if (g_dsoundAplInstalled)
		return true;
	HMODULE hDsound = GetModuleHandleA("dsound.dll");
	if (!hDsound)
		return false;

	auto *base = reinterpret_cast<uint8_t *>(hDsound);
	const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
	if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0)
		return false;
	const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS32 *>(base + dos->e_lfanew);
	if (nt->Signature != IMAGE_NT_SIGNATURE)
		return false;
	const auto &impDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (impDir.VirtualAddress == 0u || impDir.Size == 0u)
		return false;

	const auto *imp = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(base + impDir.VirtualAddress);
	for (; imp->Name != 0u; ++imp) {
		if (!imp->OriginalFirstThunk || !imp->FirstThunk)
			continue;
		const auto *origThunk = reinterpret_cast<const IMAGE_THUNK_DATA32 *>(base + imp->OriginalFirstThunk);
		auto       *iatThunk  = reinterpret_cast<IMAGE_THUNK_DATA32 *>(base + imp->FirstThunk);
		for (; origThunk->u1.AddressOfData != 0u; ++origThunk, ++iatThunk) {
			if (IMAGE_SNAP_BY_ORDINAL32(origThunk->u1.Ordinal))
				continue;
			const auto *byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(base + origThunk->u1.AddressOfData);
			if (strcmp(reinterpret_cast<const char *>(byName->Name), "RegOpenKeyExA") != 0)
				continue;
			DWORD oldProt = 0;
			if (!VirtualProtect(&iatThunk->u1.Function, sizeof(DWORD), PAGE_READWRITE, &oldProt))
				return false;
			g_origDsoundRegOpenKeyExA = reinterpret_cast<RegOpenKeyExAFn>(static_cast<uintptr_t>(iatThunk->u1.Function));
			iatThunk->u1.Function     = static_cast<DWORD>(reinterpret_cast<uintptr_t>(&HkDsoundRegOpenKeyExA));
			VirtualProtect(&iatThunk->u1.Function, sizeof(DWORD), oldProt, &oldProt);
			g_dsoundAplInstalled = true;
			LogInfo("DsoundAplCache: hooked dsound.dll IAT RegOpenKeyExA (HKLM\\SOFTWARE\\Microsoft\\APL cached)");
			return true;
		}
	}
	return false;
}

namespace {

using VehSetEnvMapCoeffFn = void(__thiscall *)(void *self, float coeff);
VehSetEnvMapCoeffFn g_origVehSetEnvMapCoeff = nullptr;
bool                g_vehEnvCacheInstalled  = false;

struct VehEnvSlot {
	const void *clump    = nullptr;
	const void *atomHead = nullptr;
	int32_t     coeffInt = -0x7FFFFFFF;
};
constexpr uint32_t kVehEnvSlots = 256u;
VehEnvSlot g_vehEnvCache[kVehEnvSlots]{};

void __fastcall HkVehSetEnvMapCoeff(void *self, void *, float coeff)
{
	if (!self || !g_origVehSetEnvMapCoeff)
		return;
	const void *clump = *reinterpret_cast<const void *const *>(reinterpret_cast<const uint8_t *>(self) + 0x1Cu);
	if (!clump)
		return;
	const int32_t coeffInt = static_cast<int32_t>(floorf(coeff * 1000.0f));
	const void *atomHead = *reinterpret_cast<const void *const *>(reinterpret_cast<const uint8_t *>(clump) + 0x14u);
	uint32_t h = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(clump) >> 4u);
	h ^= h >> 16u; h *= 0x85EBCA6Bu; h ^= h >> 13u;
	VehEnvSlot &slot = g_vehEnvCache[h & (kVehEnvSlots - 1u)];
	if (slot.clump == clump && slot.atomHead == atomHead && slot.coeffInt == coeffInt)
		return;
	slot.clump    = clump;
	slot.atomHead = atomHead;
	slot.coeffInt = coeffInt;
	g_origVehSetEnvMapCoeff(self, coeff);
}

} // namespace

bool InstallVehEnvMapCoeffCache()
{
	if (g_vehEnvCacheInstalled)
		return true;
	if (!IsGta10US())
		return false;
	static constexpr uintptr_t kVehSetEnvMapCoeffAddr = 0x004C9800u;
	static constexpr uint8_t kExpect[11] = {
		0xD9, 0x44, 0x24, 0x04, 0x56, 0xD8, 0x0D, 0x4C, 0x8C, 0x85, 0x00
	};
	const auto *p = reinterpret_cast<const uint8_t *>(kVehSetEnvMapCoeffAddr);
	if (!IsReadableRange(p, sizeof(kExpect)) || memcmp(p, kExpect, sizeof(kExpect)) != 0)
		return false;
	if (!PatchTrampoline(kVehSetEnvMapCoeffAddr, 5u, kExpect,
	                     reinterpret_cast<void *>(&HkVehSetEnvMapCoeff),
	                     reinterpret_cast<void **>(&g_origVehSetEnvMapCoeff)))
		return false;
	g_vehEnvCacheInstalled = true;
	LogInfo("VehEnvMapCoeffCache: active on CVehicleModelInfo::SetEnvMapCoeff (0x4C9800)");
	return true;
}

} // namespace mc::sim
