// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "leaf_capture.h"
#include "draw_rollback.h"
#include "instance_prelight.h"
#include "capture_policy.h"
#include "rigid_lighting.h"
#include "world_light_overflow.h"
#include "day_night_batch.h"
#include "car_envmap.h"
#include "draw_pass.h"
#include "geometry_cache.h"
#include "im3d_capture.h"
#include "im3d_shadow_motion.h"
#include "motion_tracker.h"
#include "ped_attach_lock.h"
#include "ped_skin_batch.h"
#include "ped_skin_pack.h"
#include "world2d_anchors.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/debug_session.h"
#include "../core/debug_session_cam_deep.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/rw_types.h"
#include "../core/sentinel.h"
#include "../sim/cpu_opt_gta.h"
#include "../gfx/d3d11_device9.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <xmmintrin.h>

namespace mc::retained {

namespace {

using RenderCbFn     = void(__cdecl *)(void *repEntry, void *object, uint8_t type, uint32_t flags);
using AllInOneNodeFn = int32_t(__cdecl *)(void *self, const rw::RxPipelineNodeParam *params);
using SkinNodeFn     = int32_t(__cdecl *)(void *self, const rw::RxPipelineNodeParam *params);
using GeomDestroyFn  = int32_t(__cdecl *)(rw::RpGeometry *geom);
using ClumpRenderFn  = void *(__cdecl *)(void *clump);
using VehRenderFn    = void(__fastcall *)(void *veh, void *edx);
using FrameGetLtmFn  = rw::RwMatrix *(__cdecl *)(rw::RwFrame *frame);

RenderCbFn     g_origBuildingDnCb  = nullptr;
RenderCbFn     g_origBuildingCb    = nullptr;
RenderCbFn     g_origCarEnvMapCb   = nullptr;
RenderCbFn     g_origMatFxCb       = nullptr;
RenderCbFn     g_origDefaultCb     = nullptr;
AllInOneNodeFn g_origAllInOneNode  = nullptr;
SkinNodeFn     g_origSkinNode      = nullptr;
GeomDestroyFn  g_origGeomDestroy   = nullptr;
ClumpRenderFn  g_origClumpRender   = nullptr;
VehRenderFn    g_origVehicleRender = nullptr;
bool           g_inAllInOneFallback = false, g_leafCapturedInNode = false;
int            g_inClumpRender      = 0;

using capture::g_dev;
GeometryCache              *g_geomCache = nullptr;
PedSkinBatcher             *g_skinBatch = nullptr;

struct PendingDrawBuf {
	mc::gfx::RetainedDrawSubmit *ptr = nullptr; size_t cnt = 0, cap = 0;
	void Reserve(size_t n) {
		if (n <= cap) return;
		size_t newCap = cap ? cap : 4096u; while (newCap < n) newCap *= 2u;
		if (auto *mem = static_cast<mc::gfx::RetainedDrawSubmit *>(realloc(ptr, newCap * sizeof(mc::gfx::RetainedDrawSubmit)))) { ptr = mem; cap = newCap; }
	}
	mc::gfx::RetainedDrawSubmit &PushUninitialized() { if (cnt >= cap) Reserve(cnt + 1u); return ptr[cnt++]; }
	bool empty() const { return cnt == 0; } size_t size() const { return cnt; } void clear() { cnt = 0; }
	void resize(size_t n) { if (n < cnt) cnt = n; } mc::gfx::RetainedDrawSubmit *data() { return ptr; }
	void Release() { free(ptr); ptr = nullptr; cnt = 0; cap = 0; }
};

PendingDrawBuf g_pendingAlphaDraws;
uint32_t       g_pendingStart          = 0u;
uint32_t       g_pendingCount          = 0u;
bool           g_pendingHasLit         = false;
RwLightSnap g_pendingLights{};
DayNightBatch g_pendingDn; // [SimThread]
InstancePrelightCache g_instancePrelight; // [SimThread]
uint32_t    g_sortSeq = 0;
bool        g_installed = false;
int         g_sehFaults = 0;

// [SimThread] Resolve the table once from the game's live light-selection routine, after limit adjusters.
struct PointLightBindings {
	uintptr_t lights = 0, count = 0;
};

PointLightBindings ResolvePointLights()
{
	const auto readOperand = [](uintptr_t address, uint8_t opcode, uint8_t modrm) -> uintptr_t {
		uint8_t code[6]{};
		if (!SafeReadBytes(reinterpret_cast<const void *>(address), code, sizeof(code)) ||
		    code[0] != opcode || code[1] != modrm) return 0;
		uint32_t value = 0;
		memcpy(&value, code + 2, sizeof(value));
		return value >= 0x10000u ? value : 0u;
	};
	const uintptr_t table = readOperand(gta::kPointLightPosLoad, 0xD9, 0x86);
	const uintptr_t type = readOperand(gta::kPointLightTypeLoad, 0x8A, 0x8E);
	const uintptr_t count = readOperand(gta::kPointLightCountLoad, 0x8B, 0x0D);
	if (!table || !count || type != table + offsetof(GamePointLight, type) ||
	    !IsReadableRange(reinterpret_cast<const void *>(count), sizeof(uint32_t)) ||
	    !IsReadableRange(reinterpret_cast<const void *>(table), sizeof(GamePointLight))) {
		LogWarn("WorldLights: unsupported CPointLights layout, using base world lighting");
		return {};
	}
	return {table, count};
}

const PointLightBindings &LightBindings()
{
	static const PointLightBindings src = ResolvePointLights();
	return src;
}

using AddLightFn = void(__cdecl *)(uint8_t, rw::RwV3d, rw::RwV3d, float, float, float, float, uint8_t, bool, void *);
static_assert(sizeof(rw::RwV3d) == 12);
AddLightFn g_addLight = nullptr;
std::atomic<DWORD> g_lightThread{0}; // [Atomic: SimThread -> external callers]
WorldLightOverflow g_overflow;       // [SimThread]
WorldLightSet g_lightScratch;        // [SimThread]

uint32_t ReadActiveLightCount(uintptr_t address)
{
	// Validated once from the game's live load instruction. Avoid VirtualQuery per emitter.
	__try {
		return address ? *reinterpret_cast<const uint32_t *>(address) : 0u;
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		return 0u;
	}
}

bool ReadLightCamera(float eye[3])
{
	// CPointLights::AddLight uses CPlaceable::GetPosition, before any render-thread reprojection.
	// Static GTA global + matrix pointer: avoid per-emitter VirtualQuery syscalls (#390502).
	uintptr_t matrix = 0;
	if (!FastReadGtaBytes(reinterpret_cast<const void *>(gta::kTheCamera + 0x14u), &matrix, sizeof(matrix))) return false;
	const uintptr_t pos = matrix ? matrix + 0x30u : gta::kTheCamera + 4u;
	if (!FastReadGtaBytes(reinterpret_cast<const void *>(pos), eye, 3 * sizeof(float))) return false;
	return ValidLightFloat(eye[0]) && ValidLightFloat(eye[1]) && ValidLightFloat(eye[2]);
}

void __cdecl CaptureAddLight(uint8_t type, rw::RwV3d pos, rw::RwV3d dir, float radius,
                             float r, float g, float b, uint8_t fog, bool shadows, void *owner)
{
	const bool observe = GetCurrentThreadId() == g_lightThread.load(std::memory_order_relaxed) && g_dev;
	const uintptr_t counter = observe ? LightBindings().count : 0u;
	const uint32_t before = ReadActiveLightCount(counter);
	g_addLight(type, pos, dir, radius, r, g, b, fog, shadows, owner);
	if (!counter) return;
	// Native entries up to the GPU budget come from the authoritative table. Observe
	// later registrations on limit-adjusted clients too, so near lights can displace far ones.
	const uint32_t kept = (std::min)(before, gfx::kWorldLightCount);
	if (before < kStockPointLights || (before < gfx::kWorldLightCount && before != ReadActiveLightCount(counter))) {
		if (g_overflow.nativeCount) g_overflow.Reset();
		return;
	}
	if (type > 1 || !(radius > 0.f) || !g_dev) return;
	const uint64_t id = g_dev->CurrentFrameId();
	static uint64_t s_eyeFrame = UINT64_MAX; // [SimThread]
	static float s_eyeCached[3]{};
	float eye[3];
	if (g_overflow.Matches(id, kept)) memcpy(eye, g_overflow.eye, sizeof(eye));
	else if (s_eyeFrame == id) memcpy(eye, s_eyeCached, sizeof(eye));
	else {
		if (!ReadLightCamera(eye)) return;
		s_eyeFrame = id;
		memcpy(s_eyeCached, eye, sizeof(eye));
	}
	const auto entity = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(owner));
	const GamePointLight light{{pos.x, pos.y, pos.z}, {dir.x, dir.y, dir.z}, radius, {r, g, b}, entity, type, fog, uint8_t(shadows), 0u};
	g_overflow.Add(id, kept, eye, light);
}

void InstallLightObserver()
{
	// Keep 0x007000E0..E5 (mov ecx, [0x00B6F03C]) intact: SAMP mods (GameFixer/Optimiser/crashes.asi)
	// toggle byte 0x007000E0 between 0xC3 (ret) and 0x8B post-spawn, which would corrupt an E9 at +0.
	static constexpr uint8_t kPrefix[] = {0x8B, 0x0D, 0x3C, 0xF0, 0xB6, 0x00};
	static constexpr uint8_t kMid[]    = {0x83, 0xEC, 0x10, 0x85, 0xC9}; // sub esp, 0x10; test ecx, ecx
	if (!LightBindings().count ||
	    !PatchOffsetTrampoline(gta::kPointLightAdd, kPrefix, sizeof(kPrefix), kMid, sizeof(kMid),
	                           reinterpret_cast<void *>(&CaptureAddLight), reinterpret_cast<void **>(&g_addLight)))
		LogWarn("WorldLights: overflow capture unavailable, using native light list");
	else
		LogInfo("WorldLights: overflow capture active (world budget %u)", gfx::kWorldLightCount);
}

void CaptureWorldLights(gfx::WorldLightFrame &frame)
{
	const auto &src = LightBindings();
	frame.sampled = true;
	frame.count = 0;
	const DWORD tid = GetCurrentThreadId();
	if (tid != g_lightThread.load(std::memory_order_relaxed)) {
		g_overflow.Reset();
		g_lightThread.store(tid, std::memory_order_relaxed);
	}
	uint32_t count = 0;
	if (!src.lights || !FastReadGtaBytes(reinterpret_cast<const void *>(src.count), &count, sizeof(count)) || !count) return;
	static GamePointLight lights[gfx::kWorldLightCount]; // [SimThread]
	count = (std::min)(count, gfx::kWorldLightCount);
	if (!FastReadGtaBytes(reinterpret_cast<const void *>(src.lights), lights, count * sizeof(*lights))) return;
	const uint64_t id = g_dev->CurrentFrameId();
	g_overflow.Build(frame, id, lights, count, g_lightScratch);
	static bool reported = false;
	if (!reported && g_overflow.Matches(id, count) && g_overflow.lamps.count) {
		reported = true;
		LogInfo("WorldLights: first overflow, native=%u additional=%u rendered=%u",
		        count, g_overflow.lamps.count, frame.count);
	}
}

void SampleRwLightsNoSeh(RwLightSnap &out, bool spatial)
{
	out = RwLightSnap{};
	auto fnGetLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm);
	bool ambActive = false;
	const rw::RpLight *pAmb = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightAmbient);
	if (pAmb && reinterpret_cast<uintptr_t>(pAmb) >= 0x10000u) {
		if (pAmb->object.object.flags & rw::kRpLightAtomicsFlag) {
			out.amb[0] = pAmb->color.r;
			out.amb[1] = pAmb->color.g;
			out.amb[2] = pAmb->color.b;
			ambActive = true;
		} else {
			out.amb[0] = out.amb[1] = out.amb[2] = 0.0f;
		}
	}
	if (!ambActive && g_dev) {
		const DWORD d3dAmb = g_dev->AmbientColor();
		if ((d3dAmb & 0x00FFFFFFu) != 0u) {
			out.amb[0] = static_cast<float>((d3dAmb >> 16u) & 0xFFu) * (1.0f / 255.0f);
			out.amb[1] = static_cast<float>((d3dAmb >>  8u) & 0xFFu) * (1.0f / 255.0f);
			out.amb[2] = static_cast<float>((d3dAmb >>  0u) & 0xFFu) * (1.0f / 255.0f);
		}
	}
	const rw::RpLight *pDir = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightDirect);
	if (pDir && reinterpret_cast<uintptr_t>(pDir) >= 0x10000u) {
		if (pDir->object.object.flags & rw::kRpLightAtomicsFlag) {
			out.sun[0] = pDir->color.r;
			out.sun[1] = pDir->color.g;
			out.sun[2] = pDir->color.b;
		}
		if (pDir->object.object.parent) {
			auto *lFr = static_cast<rw::RwFrame *>(pDir->object.object.parent);
			const rw::RwMatrix *lLtm = rw::IsFrameLtmClean(lFr) ? &lFr->ltm : fnGetLtm(lFr);
			if (lLtm) {
				out.dir[0] = lLtm->at.x;
				out.dir[1] = lLtm->at.y;
				out.dir[2] = lLtm->at.z;
			}
		}
	}
	// World geometry uses actual light volumes. Per-entity directionals belong to vehicles and characters.
	const auto *extra = reinterpret_cast<const rw::RpLight *const *>(gta::kLightExtraDirs);
	AddRigidPointLights(out, spatial, extra, fnGetLtm);
	out.valid = true;
}

inline uint8_t QuantLight2(float v)
{
	if (v <= 0.0f) return 0u;
	if (v >= 2.0f) return 255u;
	return static_cast<uint8_t>(v * 127.5f + 0.5f);
}

// Per-draw ambient RGB + sunScale (0..2.0) encoding: allows 1,998 vehicles with different ground-shadow
// ambient/sun brightnesses to merge into ONE Retained batch instead of flushing 600-940 times & breaking ReplayCL!
bool TryPackPerDrawLight(RwLightSnap &batch, const RwLightSnap &cur, uint32_t &outPacked)
{
	for (int i = 0; i < 3; ++i) {
		if (fabsf(batch.dir[i] - cur.dir[i]) > 0.01f) return false;
		if (cur.amb[i] < -0.01f || cur.amb[i] > 2.0f) return false;
	}
	float maxB = (std::max)(batch.sun[0], (std::max)(batch.sun[1], batch.sun[2]));
	const float maxC = (std::max)(cur.sun[0], (std::max)(cur.sun[1], cur.sun[2]));
	float sunScale = 1.0f;
	if (maxC <= 1e-4f) {
		sunScale = 0.0f;
	} else if (maxB <= 1e-4f) {
		memcpy(batch.sun, cur.sun, 12);
		sunScale = 1.0f;
	} else {
		float num = 0.0f, den = 0.0f;
		for (int i = 0; i < 3; ++i) { num += cur.sun[i] * batch.sun[i]; den += batch.sun[i] * batch.sun[i]; }
		sunScale = (den > 1e-6f) ? (num / den) : 1.0f;
		if (sunScale < 0.0f || sunScale > 2.0f) return false;
		for (int i = 0; i < 3; ++i) {
			if (fabsf(cur.sun[i] - batch.sun[i] * sunScale) > 0.02f) return false;
		}
	}
	outPacked = static_cast<uint32_t>(QuantLight2(cur.amb[0])) |
	            (static_cast<uint32_t>(QuantLight2(cur.amb[1])) << 8u) |
	            (static_cast<uint32_t>(QuantLight2(cur.amb[2])) << 16u) |
	            (static_cast<uint32_t>(QuantLight2(sunScale)) << 24u);
	return true;
}

uint32_t HashPersistSlot(const rw::RpAtomic *atomic, uint16_t submeshIdx)
{
	uintptr_t v = reinterpret_cast<uintptr_t>(atomic) ^ (static_cast<uintptr_t>(submeshIdx) * 0x9E3779B9u);
	v ^= v >> 16;
	v *= 0x85EBCA6Bu;
	v ^= v >> 13;
	return static_cast<uint32_t>(v) & (mc::gfx::RetainedGpuRenderer::kPersistSlots - 1u);
}

bool HasMatFxPass(const rw::RpMaterial *mat, uint32_t passMaskBits)
{
	if (!mat) return false;
	if (reinterpret_cast<uintptr_t>(mat) < 0x10000u || mat->pipeline != nullptr) return true;
	if (passMaskBits != 0u) {
		uint32_t passMask = 0; memcpy(&passMask, &mat->surfaceProps.specular, sizeof(passMask));
		if ((passMask & passMaskBits) != 0u) return true;
	}
	return false;
}

mc::gfx::D11Texture9 *ExtractProxyTexture(const rw::RwTexture *rwTex, bool &outHasAlpha, bool &outSwapped,
                                          bool allowFrameCache)
{
	outHasAlpha = false;
	outSwapped  = false;
	if (!rwTex || !rwTex->raster || !g_dev)
		return nullptr;

	static int32_t s_extOff = 0;
	if (s_extOff <= 0) {
		SafeReadBytes(reinterpret_cast<const void *>(gta::kRwD3D9RasterExtOffset), &s_extOff, 4);
		if (s_extOff <= 0) return nullptr;
	}
	if (reinterpret_cast<uintptr_t>(rwTex->raster) < 0x10000u)
		return nullptr;

	const auto *ext = reinterpret_cast<const rw::RwD3D9RasterExt *>(
		reinterpret_cast<const uint8_t *>(rwTex->raster) + s_extOff);
	if (!ext->texture)
		return nullptr;

	outHasAlpha = (ext->alpha != 0);
	auto *d3dTex = static_cast<IDirect3DTexture9 *>(ext->texture);
	IDirect3DDevice9 *rwDev = *reinterpret_cast<IDirect3DDevice9 * const *>(gta::kRwD3D9Device);
	mc::gfx::D11Texture9 *pTex = g_dev->ResolveExternalTexture(d3dTex, rwDev, outSwapped, allowFrameCache);
	if (pTex && outSwapped && allowFrameCache) {
		const D3DFORMAT f = pTex->Format();
		if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_A8B8G8R8 || f == D3DFMT_A4R4G4B4 ||
		    f == D3DFMT_A1R5G5B5 || f == D3DFMT_DXT3 || f == D3DFMT_DXT5) {
			outHasAlpha = true;
		}
	}
	return pTex;
}

float ReadDayNightBalance()
{
	const float dn = *reinterpret_cast<const float *>(gta::kDnBalanceParam);
	return (std::max)(0.0f, (std::min)(1.0f, dn));
}

bool TryCaptureBuildingAtomic(rw::RpAtomic *atomic, uint32_t geomFlags, bool isDnPipe, bool isBuildingPipe,
                              bool isCarPipe = false, bool isMatFxPipe = false, const CachedGeometry *preCg = nullptr)
{
	if (!g_dev || !g_geomCache || !ShouldCaptureBuildingStatic(g_cfg.retainedStatic, SentinelLevel())) return false;
	if (!atomic || !atomic->geometry || !atomic->object.object.parent ||
	    !g_dev->IsRenderingToMainTarget() || g_dev->HasCustomShadersBound()) return false;
	if (g_pendingCount == 0u) FlushIm3DBatch();
	const rw::RpGeometry *geom = atomic->geometry;
	if (!geom->mesh || geom->mesh->numMeshes == 0 || (geom->flags & 0x03000000u) != 0u) return false;

	// Non-prelit geometry WITH vertex normals uses RetainedGpuRenderer's exact RenderWare sun+ambient path.
	if ((geomFlags & rw::kRpGeomPrelit) == 0 && (geomFlags & rw::kRpGeomNormals) == 0) {
		if (IsDebugSessionActive()) DebugDeepRecordLeafReject(0u);
		if (IsSimDumpActive())
			DebugDumpLine("  LEAF_REJ noPrelitNoNorm pipe=%d bld=%d flags=0x%X meshes=%u",
			              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, geomFlags, geom->mesh->numMeshes);
		return false;
	}

	const CachedGeometry *cg = preCg ? preCg : g_geomCache->GetOrExtract(g_dev, geom, isDnPipe);
	if (!cg || cg->submeshes.size() != geom->mesh->numMeshes) {
		if (IsDebugSessionActive()) DebugDeepRecordLeafReject(1u);
		if (IsSimDumpActive())
			DebugDumpLine("  LEAF_REJ geomCache pipe=%d bld=%d numV=%d meshes=%u",
			              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, geom->numVertices, geom->mesh->numMeshes);
		return false;
	}

	auto *atmFr = static_cast<rw::RwFrame *>(atomic->object.object.parent);
	auto *rootFr = atmFr->root ? atmFr->root : atmFr;
	const bool ltmWasDirty = (((atmFr->object.privateFlags & 0x05u) | (rootFr->object.privateFlags & 0x01u)) != 0u);
	const rw::RwMatrix *ltm = !ltmWasDirty ? &atmFr->ltm : reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm)(atmFr);
	if (!ltm) return false;

	const float s2x = ltm->right.x * ltm->right.x + ltm->right.y * ltm->right.y + ltm->right.z * ltm->right.z;
	const float s2y = ltm->up.x    * ltm->up.x    + ltm->up.y    * ltm->up.y    + ltm->up.z    * ltm->up.z;
	const float s2z = ltm->at.x    * ltm->at.x    + ltm->at.y    * ltm->at.y    + ltm->at.z    * ltm->at.z;
	const float maxS2 = (std::max)({ s2x, s2y, s2z, 1e-8f });
	const float maxScale = (fabsf(maxS2 - 1.0f) < 1e-3f) ? 1.0f : sqrtf(maxS2);

	const uint16_t numMeshes = geom->mesh->numMeshes;
	if (numMeshes >= mc::gfx::RetainedGpuRenderer::kMaxDrawsPerBatch) return false;
	if ((*reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyRsCount) | *reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyTssCount)) != 0u)
		reinterpret_cast<void(__cdecl *)()>(gta::kRwD3D9RenderStateFlush)();
	const auto &rs = g_dev->SnapshotRetainedRenderStates();
	const rw::RpMesh *rwMeshes = rw::FirstMesh(geom->mesh);
	const float *camP = reinterpret_cast<const float *>(gta::kTheCamera + 0x9A4u);
	const float cdx = ltm->pos.x - camP[0], cdy = ltm->pos.y - camP[1], cdz = ltm->pos.z - camP[2];
	const bool isCamSky = (!isBuildingPipe && (cdx * cdx + cdy * cdy + cdz * cdz) < 0.04f);
	const bool ignoreStaleTtf = isCarPipe || isBuildingPipe;
	if (isCamSky || rs.nonLinearFog || !rs.zEnable || rs.stencilEnable || (rs.colorWriteMask & 0xFu) != 0xFu ||
	    (!ignoreStaleTtf && rs.stage0Ttf != D3DTTFF_DISABLE) ||
	    fabsf(rs.depthBias) > 1e-7f || rs.alphaFuncUnsupported ||
	    (rs.zFunc != D3DCMP_LESSEQUAL && rs.zFunc != D3DCMP_LESS && rs.zFunc != 0u) ||
	    (rs.alphaBlend && (rs.srcBlend != D3DBLEND_SRCALPHA || rs.dstBlend != D3DBLEND_INVSRCALPHA ||
	                       (rs.blendOp != D3DBLENDOP_ADD && rs.blendOp != 0u)))) {
		if (IsDebugSessionActive()) DebugDeepRecordLeafReject(2u);
		FlushLeafCaptureRigidAndSkinned();
		return false;
	}
	if (g_pendingCount + numMeshes >= mc::gfx::RetainedGpuRenderer::kMaxDrawsPerBatch)
		FlushLeafCaptureBatch();

	const bool usesDn = isDnPipe && cg->hasDayNight && (geomFlags & rw::kRpGeomPrelit);
	const float dn = usesDn ? ReadDayNightBalance() : 0.0f;
	if (usesDn && g_pendingDn.NeedsFlush(dn)) {
		if (g_manualTrace.load(std::memory_order_relaxed)) DebugDeepRecordPrelight(PrelightEvent::BalanceSplit);
		FlushLeafCaptureRigidAndSkinned();
	}

	const bool atomicWillBeLit = (geomFlags & rw::kRpGeomLight) != 0;
	const bool hasNormals = cg->hasNormals && (geomFlags & rw::kRpGeomNormals) != 0;
	const bool spatial = atomicWillBeLit && LightBindings().count && UseWorldLights(isCarPipe, PedAttachLock::IsInVehicleRender(),
	                                                    PedAttachLock::IsInPedRender(), PedAttachLock::IsInPedWeaponRender());
	RwLightSnap curLights{};
	uint32_t packedLight = 0u;
	bool usePackedLight = false;
	if (atomicWillBeLit) {
		SampleRwLightsNoSeh(curLights, spatial);
		if (g_pendingHasLit && g_pendingLights.valid) {
			if (!TryPackPerDrawLight(g_pendingLights, curLights, packedLight)) {
				FlushLeafCaptureRigidAndSkinned();
				usePackedLight = TryPackPerDrawLight(curLights, curLights, packedLight);
			} else {
				usePackedLight = true;
			}
		} else {
			usePackedLight = TryPackPerDrawLight(curLights, curLights, packedLight);
		}
	}

	auto &draws = g_dev->RetainedDrawStream();
	if (spatial && !draws.worldLights.sampled) CaptureWorldLights(draws.worldLights);
	if (draws.cap < 4096u) draws.Reserve(4096u);
	if (g_pendingCount == 0u) g_pendingStart = draws.size();
	const uint32_t startCount = draws.size();
	DrawRollback rollback{draws, *g_dev, startCount};
	bool atomicHasLit = false;
	float dispPad = 0.0f;
	const float posArr[3] = { ltm->pos.x, ltm->pos.y, ltm->pos.z };
	const bool trackMotion = !isBuildingPipe || ltmWasDirty || atomic->clump != nullptr || g_inClumpRender > 0 ||
	                         PedAttachLock::IsInCObjectRender() || PedAttachLock::IsInPedRender() || PedAttachLock::IsInPedWeaponRender() ||
	                         MotionTracker::Instance().IsFrameTrackedOrNearLocal(atmFr, posArr);
	uint32_t motionId = 0u;
	if (TryResolveForeignVehChildMid(atomic, motionId)) dispPad = motionId ? 4.0f : 0.0f;
	else if (trackMotion) motionId = MotionTracker::Instance().TrackAtomic(atomic, g_dev->CurrentFrameId(), dispPad, false, ltm);
	CarAtomicEnvCtx carEnv{};
	if (isCarPipe)
		BeginCarAtomicEnv(atomic, ltm, carEnv);

	const uint32_t passMaskBits = isBuildingPipe ? 0x1u : 0u;
	const bool modMatCol = (geomFlags & rw::kRpGeomModulateMatCol) != 0;
	const bool hasTexCoords = (geomFlags & (rw::kRpGeomTextured | rw::kRpGeomTextured2)) != 0;
	const bool hasPrelit = (geomFlags & rw::kRpGeomPrelit) != 0;
	const bool useLighting = (geomFlags & rw::kRpGeomLight) != 0;
	const uint8_t cullCode = (rs.cullMode <= D3DCULL_NONE) ? 1u : ((rs.cullMode == D3DCULL_CW) ? 2u : 0u);

	for (uint16_t m = 0; m < numMeshes; ++m) {
		if (m + 1u < numMeshes && rwMeshes[m + 1u].material)
			_mm_prefetch(reinterpret_cast<const char *>(rwMeshes[m + 1u].material), _MM_HINT_T0);
		const rw::RpMaterial *mat = rwMeshes[m].material;
		const bool rejectMat = isCarPipe
			? !IsCarMaterialRetainedSupported(mat, geomFlags)
			: (isMatFxPipe ? !IsMatFxMaterialRetainedSupported(mat, geomFlags) : HasMatFxPass(mat, passMaskBits));
		if (rejectMat) {
			uint32_t pm = 0;
			if (mat && reinterpret_cast<uintptr_t>(mat) >= 0x10000u) memcpy(&pm, &mat->surfaceProps.specular, sizeof(pm));
			if (IsSimDumpActive()) {
				DebugDumpLine("  LEAF_REJ matfx pipe=%d bld=%d car=%d matPipe=%p specMask=0x%X meshes=%u",
				              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, isCarPipe ? 1 : 0,
				              (mat && reinterpret_cast<uintptr_t>(mat) >= 0x10000u) ? static_cast<void *>(mat->pipeline) : nullptr, pm, numMeshes);
			}
			if (IsDebugSessionActive()) DebugDeepRecordLeafReject(5u);
			return false;
		}
		const auto &cs = cg->submeshes[m];
		if (cs.indexCount == 0) continue;

		rw::RwRGBA mCol = (mat && modMatCol) ? mat->color : rw::RwRGBA{ 255, 255, 255, 255 };
		if (modMatCol && mCol.a == 0) continue;

		bool texHasAlpha = false, swapped = false;
		const rw::RwTexture *rwTex = (hasTexCoords && mat && reinterpret_cast<uintptr_t>(mat->texture) >= 0x10000u) ? mat->texture : nullptr;
		mc::gfx::D11Texture9 *pTex = rwTex ? ExtractProxyTexture(rwTex, texHasAlpha, swapped, !isCarPipe) : nullptr;
		if ((rwTex && (!pTex || !pTex->Srv())) || (swapped && g_dev->HasCustomPixelShaderBound())) {
			if (IsDebugSessionActive()) DebugDeepRecordLeafReject(6u);
			if (IsSimDumpActive())
				DebugDumpLine("  LEAF_REJ tex pipe=%d bld=%d swapped=%d pTex=%p meshes=%u",
				              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, swapped ? 1 : 0, static_cast<void *>(pTex), numMeshes);
			return false;
		}

		auto &item = draws.PushUninitialized();
		item.worldRow0[0] = ltm->right.x; item.worldRow0[1] = ltm->up.x; item.worldRow0[2] = ltm->at.x; item.worldRow0[3] = ltm->pos.x;
		item.worldRow1[0] = ltm->right.y; item.worldRow1[1] = ltm->up.y; item.worldRow1[2] = ltm->at.y; item.worldRow1[3] = ltm->pos.y;
		item.worldRow2[0] = ltm->right.z; item.worldRow2[1] = ltm->up.z; item.worldRow2[2] = ltm->at.z; item.worldRow2[3] = ltm->pos.z;

		const float lx = cs.localSphere[0], ly = cs.localSphere[1], lz = cs.localSphere[2];
		item.boundSphere[0] = lx * ltm->right.x + ly * ltm->up.x + lz * ltm->at.x + ltm->pos.x;
		item.boundSphere[1] = lx * ltm->right.y + ly * ltm->up.y + lz * ltm->at.y + ltm->pos.y;
		item.boundSphere[2] = lx * ltm->right.z + ly * ltm->up.z + lz * ltm->at.z + ltm->pos.z;
		item.boundSphere[3] = cs.localSphere[3] * maxScale + dispPad;
		item.motionId       = motionId;

		item.indexStart   = cs.indexStart;
		item.indexCount   = cs.indexCount;
		item.baseVertex   = cg->baseVertex;
		item.envSrv       = nullptr;
		item.envScaleUv   = 0u;
		item.envOffUv     = 0u;
		item.envSpecPack  = 0u;
		item.surfPropPack = 0u;
		item.packedLight  = usePackedLight ? packedLight : 0u;

		uint32_t flags = 0;
		const bool isLit = useLighting;
		if (isCarPipe && mat && !FillCarMaterialRetained(g_dev, carEnv, mat, geomFlags, isLit, mCol, flags, item)) {
			if (IsDebugSessionActive()) DebugDeepRecordLeafReject(7u);
			return false;
		}
		if (isMatFxPipe && mat && !FillMatFxMaterialRetained(g_dev, mat, isLit, flags, item)) {
			if (IsDebugSessionActive()) DebugDeepRecordLeafReject(7u);
			return false;
		}
		if (!isCarPipe && !isMatFxPipe && isLit && mat) {
			const float dProp = (geomFlags & rw::kRpGeomNormals) ? mat->surfaceProps.diffuse : 0.0f;
			item.surfPropPack = PackSurfPropsHalf2(dProp, mat->surfaceProps.ambient);
			flags |= 512u;
		}
		item.matColor = static_cast<uint32_t>(mCol.r) | (static_cast<uint32_t>(mCol.g) << 8u) |
		                (static_cast<uint32_t>(mCol.b) << 16u) | (static_cast<uint32_t>(mCol.a) << 24u);
		if (!useLighting && !hasPrelit) return false;

		DrawPassInputs passIn{};
		passIn.texHasAlpha    = texHasAlpha;
		passIn.hasVertexAlpha = cs.hasVertexAlpha;
		passIn.hasPrelit      = hasPrelit;
		passIn.zWrite         = rs.zWrite;
		passIn.alphaRefZero   = rs.alphaRef == 0u;
		passIn.carPipe        = isCarPipe;
		passIn.matAlpha       = mCol.a;
		const DrawPassKind passKind = SelectDrawPass(passIn);
		if (cs.hasVertexAlpha && IsDebugSessionActive()) {
			DebugSessionRecordVertexAlphaDraw(0u);
			DebugSessionRecordVertexAlphaDraw(BlendsVertexAlpha(passIn) ? 1u : 2u);
		}
		const bool isTranslucent = IsTranslucentDraw(passIn);
		// Restore alphaFuncActive for vanilla foliage cutouts (reverts 4521211 regression) while supporting
		// GPU-native PS2/SkyGFX/core.asi Dual-Pass Transparency when 0x005DA6A0/0x005DA6A5 is hooked (#169).
		const bool rwAlphaTest   = WantsRetainedAlphaTest(isTranslucent, rs.alphaFuncActive);
		static bool     s_dualPassMod = false;
		static uint64_t s_dualPassChk = UINT64_MAX;
		const uint64_t  curFidDual    = g_dev->CurrentFrameId();
		if (s_dualPassChk == UINT64_MAX || (curFidDual != s_dualPassChk && (curFidDual & 255ull) == 0ull)) {
			s_dualPassChk = curFidDual;
			uint8_t b0 = 0u, b5 = 0u;
			const bool h0 = SafeReadBytes(reinterpret_cast<const void *>(0x005DA6A0u), &b0, 1) && (b0 == 0xE9u || b0 == 0xE8u);
			const bool h5 = SafeReadBytes(reinterpret_cast<const void *>(0x005DA6A5u), &b5, 1) && (b5 == 0xE9u || b5 == 0xE8u);
			s_dualPassMod = h0 || h5;
		}
		const bool doDualPass = NeedsDualPassAlpha(passIn, s_dualPassMod, rs.alphaRef);

		if (pTex) flags |= 1u;
		if (hasPrelit) {
			flags |= 32u;
			if (usesDn) flags |= 2u;
		}
		if (isLit) { flags |= 4u; if (usePackedLight) flags |= 262144u; }
		if (spatial && draws.worldLights.count && (motionId || draws.worldLights.Intersects(item.boundSphere)))
			flags |= gfx::kWorldLightBit | (hasNormals ? gfx::kWorldNormalBit : 0u);
		if (rwAlphaTest || doDualPass) flags |= 8u;
		if (rs.fogEnable) flags |= 16u;
		item.flags       = flags;
		item.alphaRef    = doDualPass ? kDualPassAlphaThreshold : rs.alphaRefF;
		item.sortOrder   = g_sortSeq++;
		item.persistSlot = HashPersistSlot(atomic, m);
		item.cullMode    = cullCode;
		item.pad         = 0u;

		if (pTex) {
			g_dev->RetainTextureInCmd(pTex);
			item.srcTex = pTex->m_noArrayPool ? nullptr : pTex->D3DTex(); item.srcSrv = pTex->Srv();
			item.texKey = pTex->UniqueId(); item.texRev = pTex->ContentRevision();
			item.texValidMips = static_cast<uint8_t>(pTex->ValidMipCount());
		} else {
			item.srcTex = nullptr; item.srcSrv = nullptr; item.texKey = 0u; item.texRev = 0u; item.texValidMips = 0u;
		}

		if (passKind == DrawPassKind::Transparent) {
			item.pass  = mc::gfx::RetainedPass::Transparent; item.flags |= 64u;
		} else if (passKind == DrawPassKind::Cutout) {
			item.pass  = mc::gfx::RetainedPass::AlphaCutout; item.flags |= 64u;
			if (doDualPass) {
				// Pass 2: soft alpha < 128/255 rendered in Transparent pass (ZWrite=0, bit 19 AlphaTestLess).
				mc::gfx::RetainedDrawSubmit soft = item;
				soft.pass      = mc::gfx::RetainedPass::Transparent;
				soft.flags     = (item.flags & ~8u) | 64u | 524288u;
				soft.alphaRef  = kDualPassAlphaThreshold;
				soft.sortOrder = g_sortSeq++;
				draws.PushUninitialized() = soft;
			}
		} else {
			item.pass  = mc::gfx::RetainedPass::SolidOpaque; item.flags &= ~8u;
		}

		if ((flags & 4u) != 0u) atomicHasLit = true;
	}
	rollback.armed = false;
	if (usesDn && draws.size() > startCount) g_pendingDn.Capture(dn);
	g_pendingCount = static_cast<uint32_t>(draws.size()) - g_pendingStart;
	if (atomicHasLit && curLights.valid && !g_pendingHasLit) {
		g_pendingHasLit = true;
		g_pendingLights = curLights;
	}
	FinishRigidCapture(*atomic, isDnPipe);
	if (isCarPipe && IsSubTickInterpActive()) {
		const float vehPos[3] = { ltm->pos.x, ltm->pos.y, ltm->pos.z };
		World2DAnchorCollector::Instance().RecordVehicleAnchor(vehPos, 1.0f, motionId);
	}
	return true;
}

void FlushLeafCaptureIfTransparent()
{
	// Opaque main-RT 3D draws (AB=0, ZEnable=1, ZWrite=1) commute with both SolidOpaque/AlphaCutout
	// via hardware Z-buffer and strictly benefit from deferring Transparent (ZWrite=0) draws until after
	// opaque geometry writes depth/color. Only flush Im3D (e.g. ZEnable=0 sky dome) before opaque passthrough.
	FlushIm3DBatch();
}

void FlushLeafCaptureIfLit()
{
	// Rigid draws carry per-draw ambient/sun via TryPackPerDrawLight (zero flush on D3DRS_AMBIENT);
	// only flush pending skinned peds when D3DRS_AMBIENT changes.
	if (g_skinBatch && g_skinBatch->HasPending())
		FlushLeafCaptureRigidAndSkinned();
}

bool TryCaptureSeh(rw::RpAtomic *atomic, uint32_t flags, bool isDn, bool isBuildingPipe, bool isCarPipe = false, bool isMatFxPipe = false)
{
	if (!g_dev || !g_geomCache || !g_cfg.retainedStatic || !atomic || SentinelLevel() < DegradeLevel::kL3CoupledRetained ||
	    !g_dev->IsRenderingToMainTarget() || g_dev->HasCustomShadersBound()) return false;
	// Zero-SEH fast path for already-validated cached geometry (skips fs:[0] EH3 frame on 99.9% of rigid draws).
	if (g_sehFaults == 0 && reinterpret_cast<uintptr_t>(atomic) >= 0x10000u &&
	    reinterpret_cast<uintptr_t>(atomic->geometry) >= 0x10000u &&
	    reinterpret_cast<uintptr_t>(atomic->object.object.parent) >= 0x10000u) {
		if (const CachedGeometry *cg = g_geomCache->PeekCached(atomic->geometry, g_dev->CurrentFrameId(), isDn))
			return TryCaptureBuildingAtomic(atomic, flags, isDn, isBuildingPipe, isCarPipe, isMatFxPipe, cg);
	}
	__try {
		return TryCaptureBuildingAtomic(atomic, flags, isDn, isBuildingPipe, isCarPipe, isMatFxPipe);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		if (++g_sehFaults >= 3)
			SentinelStepDownTo(DegradeLevel::kL2Passthrough, "LeafCapture SEH fault threshold -> L2 passthrough");
		return false;
	}
}

bool ComputeAtomicWorldSphereSeh(rw::RpAtomic *atomic, float dispPad, float outSphere[4])
{
	if (!atomic) return false;
	__try {
		if (!atomic->geometry || !atomic->geometry->morphTarget || !atomic->object.object.parent)
			return false;
		const rw::RwSphere &ls = atomic->geometry->morphTarget[0].boundingSphere;
		if (!(ls.radius > 0.01f && ls.radius < 10000.0f))
			return false;
		if (!isfinite(ls.center.x) || !isfinite(ls.center.y) || !isfinite(ls.center.z))
			return false;
		float localR = ls.radius;
		if (atomic->boundingSphere.radius > localR && atomic->boundingSphere.radius < 10000.0f &&
		    isfinite(atomic->boundingSphere.radius)) {
			localR = atomic->boundingSphere.radius;
		}
		auto fnGetLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm);
		const rw::RwMatrix *ltm = fnGetLtm(static_cast<rw::RwFrame *>(atomic->object.object.parent));
		if (!ltm)
			return false;
		const float s2x = ltm->right.x * ltm->right.x + ltm->right.y * ltm->right.y + ltm->right.z * ltm->right.z;
		const float s2y = ltm->up.x    * ltm->up.x    + ltm->up.y    * ltm->up.y    + ltm->up.z    * ltm->up.z;
		const float s2z = ltm->at.x    * ltm->at.x    + ltm->at.y    * ltm->at.y    + ltm->at.z    * ltm->at.z;
		const float maxS2 = (std::max)({ s2x, s2y, s2z, 1e-8f });
		const float maxScale = (fabsf(maxS2 - 1.0f) < 1e-3f) ? 1.0f : sqrtf(maxS2);
		if (!isfinite(maxScale) || maxScale > 1000.0f)
			return false;
		outSphere[0] = ls.center.x * ltm->right.x + ls.center.y * ltm->up.x + ls.center.z * ltm->at.x + ltm->pos.x;
		outSphere[1] = ls.center.x * ltm->right.y + ls.center.y * ltm->up.y + ls.center.z * ltm->at.y + ltm->pos.y;
		outSphere[2] = ls.center.x * ltm->right.z + ls.center.y * ltm->up.z + ls.center.z * ltm->at.z + ltm->pos.z;
		outSphere[3] = localR * maxScale + dispPad + 1.0f;
		return isfinite(outSphere[0]) && isfinite(outSphere[1]) && isfinite(outSphere[2]) && isfinite(outSphere[3]);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool IsNoDepthSkyboxState()
{
	if (!g_dev) return false;
	if ((*reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyRsCount) |
	     *reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyTssCount)) != 0u) {
		reinterpret_cast<void(__cdecl *)()>(gta::kRwD3D9RenderStateFlush)();
	}
	const auto &rs = g_dev->SnapshotRetainedRenderStates();
	return !rs.zEnable && !rs.zWrite;
}

bool IsCamCenteredRwObjSeh(const void *rwObjPtr)
{
	if (!g_dev || !rwObjPtr) return false;
	float eye[3]{};
	if (!g_dev->GetLast3DEyePos(eye)) return false;
	__try {
		const auto *obj = static_cast<const rw::RwObject *>(rwObjPtr);
		if (reinterpret_cast<uintptr_t>(obj) < 0x10000u) return false;
		const auto *fr = static_cast<const rw::RwFrame *>(obj->parent);
		if (!fr || reinterpret_cast<uintptr_t>(fr) < 0x10000u) return false;
		const float dx = fr->ltm.pos.x - eye[0], dy = fr->ltm.pos.y - eye[1], dz = fr->ltm.pos.z - eye[2];
		return (dx * dx + dy * dy + dz * dz) < 0.04f;
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

struct ScopedPassthroughMotion {
	uint32_t mid = 0u, prev = 0u;
	float    pad = 0.0f;
	bool     pushed = false;
	void Push(uint32_t m) {
		mid = m;
		if (m && g_dev) { prev = g_dev->PushPassthroughMotionId(m); pushed = true; }
	}
	void TrackAtomicIf(const rw::RpAtomic *a, bool skipSky) {
		if (!a || !g_dev || !g_dev->IsRenderingToMainTarget() || !IsSubTickInterpActive()) return;
		uint32_t fMid = 0u; if (TryResolveForeignVehChildMid(a, fMid)) { if (fMid) Push(fMid); return; }
		if (skipSky && (IsNoDepthSkyboxState() || IsCamCenteredRwObjSeh(a))) return;
		Push(MotionTracker::Instance().TrackAtomic(a, g_dev->CurrentFrameId(), pad, false));
	}
	~ScopedPassthroughMotion() { if (pushed && g_dev) g_dev->PopPassthroughMotionId(prev); }
};

bool ShouldTrackBuildingPassthroughSeh(const rw::RpAtomic *a)
{
	if (!a) return false;
	if (g_inClumpRender > 0 || PedAttachLock::IsInCObjectRender() || PedAttachLock::IsInPedRender() || PedAttachLock::IsInPedWeaponRender()) return true;
	__try {
		if (a->clump != nullptr) return true;
		auto *fr = static_cast<rw::RwFrame *>(a->object.object.parent);
		if (!fr || reinterpret_cast<uintptr_t>(fr) < 0x10000u) return false;
		auto *rfr = (fr->root && reinterpret_cast<uintptr_t>(fr->root) >= 0x10000u) ? fr->root : fr;
		if (((fr->object.privateFlags & 0x05u) | (rfr->object.privateFlags & 0x01u)) != 0u) return true;
		const float pos[3] = { fr->ltm.pos.x, fr->ltm.pos.y, fr->ltm.pos.z };
		return MotionTracker::Instance().IsFrameTrackedOrNearLocal(fr, pos);
	} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

uint32_t g_buildingsReached = 0u, g_buildingsCaptured = 0u; // [SimThread]

void __cdecl hkBuildingDnRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	++g_buildingsReached;
	if (!g_inAllInOneFallback && type == 1u && TryCaptureSeh(atomic, flags, ResolveBuildingAtomicIsDnSeh(atomic), true)) { ++g_buildingsCaptured; g_leafCapturedInNode = true; return; }
	FlushLeafCaptureIfTransparent();
	ScopedPassthroughMotion pm;
	if (type == 1u && ShouldTrackBuildingPassthroughSeh(atomic)) pm.TrackAtomicIf(atomic, false);
	g_origBuildingDnCb(repEntry, object, type, flags);
}

void __cdecl hkBuildingRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	++g_buildingsReached;
	if (!g_inAllInOneFallback && type == 1u && TryCaptureSeh(atomic, flags, false, true)) { ++g_buildingsCaptured; g_leafCapturedInNode = true; return; }
	FlushLeafCaptureIfTransparent();
	ScopedPassthroughMotion pm;
	if (type == 1u && ShouldTrackBuildingPassthroughSeh(atomic)) pm.TrackAtomicIf(atomic, false);
	g_origBuildingCb(repEntry, object, type, flags);
}

void __cdecl hkDefaultRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	// Capture standard rigid atomics (SA-MP CreateObject ЦР stalls, ped weapons & accessories with full 4x3 scale).
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	const bool isDefaultRigid = !g_inAllInOneFallback && (type == 1u) && atomic &&
		(!atomic->pipeline || atomic->pipeline->pluginId == 0u);
	if (isDefaultRigid && TryCaptureSeh(atomic, flags, false, false)) { g_leafCapturedInNode = true; return; }
	FlushLeafCaptureIfTransparent();
	ScopedPassthroughMotion pm;
	if (type == 1u) pm.TrackAtomicIf(atomic, true);
	g_origDefaultCb(repEntry, object, type, flags);
}

void __cdecl hkCarEnvMapRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	// Vehicles (_ok/_dam/_vlo, paint/remap/lights/plates/dirt + crash deformation via lockedSinceLastInst).
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	const bool extCar = ShouldRouteCurCarToPassthrough(g_dev ? g_dev->CurrentFrameId() : 0ull, reinterpret_cast<uintptr_t>(&hkCarEnvMapRenderCB), atomic);
	if (!extCar && !g_inAllInOneFallback && g_cfg.retainedDynamic && type == 1u && TryCaptureSeh(atomic, flags, false, false, true)) { g_leafCapturedInNode = true; return; }
	// Flush pending Retained opaque body/interior draws BEFORE passthrough tinted glass / custom car pipes draw,
	// so alpha-blended Z-writing windows (e.g. Evolve VEHICLETINT) never render in front of or occlude the car interior.
	FlushLeafCaptureRigidAndSkinned();
	ScopedPassthroughMotion pm;
	if (type == 1u) pm.TrackAtomicIf(atomic, false);
	float sph[4];
	if (type == 1u && g_dev && IsSubTickInterpActive() && g_dev->IsRenderingToMainTarget() &&
	    ComputeAtomicWorldSphereSeh(atomic, pm.pad, sph)) {
		World2DAnchorCollector::Instance().RecordVehicleAnchor(sph, 1.0f, pm.mid);
	}
	g_origCarEnvMapCb(repEntry, object, type, flags);
}

void __cdecl hkMatFxRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	// RpMatFX D3D9 pipeline: capture rpMATFXEFFECTNULL atomics into RetainedBatch; active MatFX effects passthrough cleanly.
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	if (!g_inAllInOneFallback && g_cfg.retainedDynamic && type == 1u && TryCaptureSeh(atomic, flags, false, false, false, true)) { g_leafCapturedInNode = true; return; }
	FlushLeafCaptureIfTransparent();
	ScopedPassthroughMotion pm;
	if (type == 1u) pm.TrackAtomicIf(atomic, true);
	g_origMatFxCb(repEntry, object, type, flags);
}

void __fastcall hkCVehicleRender(void *veh, void *edx)
{
	ScopedVehicleRenderGuard vehGuard; ScopedExternalCarPipeProbe carProbe(g_dev, veh, reinterpret_cast<uintptr_t>(&hkCarEnvMapRenderCB));
	ScopedPassthroughMotion pm; uint32_t vMid = 0u;
	if (veh && g_dev && g_dev->IsRenderingToMainTarget() && IsSubTickInterpActive()) {
		const uint64_t fid = g_dev->CurrentFrameId();
		vMid = MotionTracker::Instance().TrackEntity(veh, fid);
		pm.Push(vMid);
		float vehRootPos[3]{};
		if (RecordRenderedVehicleMotion(veh, vMid, fid, vehRootPos))
			World2DAnchorCollector::Instance().RecordVehicleAnchor(vehRootPos, 1.0f, vMid);
	}
	ScopedActiveVehMotion activeVeh(veh, vMid);
	g_origVehicleRender(veh, edx);
}

void *__cdecl hkRpClumpRender(void *clump)
{
	ScopedPassthroughMotion pm;
	if (clump && g_dev && g_dev->IsRenderingToMainTarget() && IsSubTickInterpActive()) {
		uint32_t fMid = 0u; if (TryResolveForeignVehChildMid(clump, fMid)) { if (fMid) pm.Push(fMid); }
		else if (!IsNoDepthSkyboxState() && !IsCamCenteredRwObjSeh(clump)) pm.Push(MotionTracker::Instance().TrackClump(clump, g_dev->CurrentFrameId()));
	}
	++g_inClumpRender; void *ret = g_origClumpRender(clump); --g_inClumpRender; return ret;
}

SkinPathCounts g_skinPath{};

// Does the work of a known wrapper around the begin callback of characters and returns the wrapper, 0 when there is none.
uintptr_t RunSkinBeginWrapper(const uintptr_t *privData)
{
	static uintptr_t s_seen = 0u, s_call = 0u;
	const uintptr_t begin = privData ? privData[kSkinBeginCallback] : 0u;
	if (begin == 0u || (begin >= 0x00401000u && begin < 0x00857000u)) return 0u;
	if (begin != s_seen) {
		uint8_t code[12] = {};
		s_call = SafeReadBytes(reinterpret_cast<const void *>(begin), code, sizeof(code)) ? SkinBeginWrapperCall(begin, code) : 0u;
		s_seen = begin;
		static int s_logged = 0;
		if (++s_logged <= 4) LogInfo("SKIN_PATH: characters begin with 0x%08X, %s", static_cast<unsigned>(begin),
		                             s_call ? "which sets the fog and goes on to the game's own: fast path" : "unknown code: drawn by the game");
	}
	if (s_call == 0u || !g_cfg.retainedSkins) return 0u;
	reinterpret_cast<void(__cdecl *)()>(s_call)();
	return begin;
}

bool TryCaptureSkinnedSeh(void *self, rw::RpAtomic *atomic)
{
	if (!g_dev || !g_skinBatch || !ShouldCaptureSkinnedPed(g_cfg.retainedDynamic, SentinelLevel()) || !atomic ||
	    !g_dev->IsRenderingToMainTarget())
		return false;
	__try {
		// A ped sent to the native path moves by its root frame, which jumps ~0.9 m when a vehicle or climb
		// animation starts or ends while the bones stay put: one tick of ghost body next to the real one.
		const auto *privData = self ? *reinterpret_cast<const uintptr_t *const *>(static_cast<const uint8_t *>(self) + 0x14) : nullptr;
		const uintptr_t knownBegin = RunSkinBeginWrapper(privData); // before the shader check: it may bind some
		if (!AreSkinPipelineCallbacksStock(privData, knownBegin)) {
			static bool s_loggedSkinCb = false;
				if (!s_loggedSkinCb && privData) {
					s_loggedSkinCb = true;
					// Seven bare numbers left the reader to work out which one a mod had replaced, and the
					// answer is usually a single entry out of seven. Name only those that are not the
					// game's own callbacks, with the index so the site can be found in the disassembly.
					char foreign[320]{};
					size_t used = 0;
					for (int i = 0; i < 7; ++i) {
						if (IsStockSkinCallback(privData[i]) || (i == kSkinBeginCallback && privData[i] == knownBegin)) continue;
						char one[160]{};
						AppendModForAddr(one, sizeof(one), privData[i]);
						const int written = _snprintf_s(foreign + used, sizeof(foreign) - used, _TRUNCATE,
						                                "%sprivData[%d]=%s", used ? ", " : "", i, one);
						if (written <= 0) break;
						used += static_cast<size_t>(written);
					}
					LogInfo("SkinCapture: native fallback (foreign RpSkin callback %s)",
					        foreign[0] ? foreign : "replaced out of the image");
				}
				++g_skinPath.callbacks;
			return false;
		}
		if (g_dev->HasCustomShadersBound() &&
		    !AreBoundShadersRwLeftovers(g_dev->BoundVertexShader(), g_dev->BoundPixelShader(),
		                                *reinterpret_cast<const uintptr_t *>(gta::kRwD3D9LastVertexShader),
		                                *reinterpret_cast<const uintptr_t *>(gta::kRwD3D9LastPixelShader))) {
			static bool s_loggedSkinShd = false;
			if (!s_loggedSkinShd) {
				s_loggedSkinShd = true;
				LogInfo("SkinCapture: native fallback (custom shader bound vs=%p/%p ps=%p/%p)",
				        g_dev->BoundVertexShader(),
				        reinterpret_cast<const void *>(*reinterpret_cast<const uintptr_t *>(gta::kRwD3D9LastVertexShader)),
				        g_dev->BoundPixelShader(),
				        reinterpret_cast<const void *>(*reinterpret_cast<const uintptr_t *>(gta::kRwD3D9LastPixelShader)));
			}
			++g_skinPath.shaders;
			return false;
		}
		if (!atomic->geometry) return false;
		static int32_t s_atmOff = 0, s_geomOff = 0;
		if (s_atmOff <= 0 || s_geomOff <= 0) {
			SafeReadBytes(reinterpret_cast<const void *>(gta::kSkinGlobalsAtomicOff), &s_atmOff, 4);
			SafeReadBytes(reinterpret_cast<const void *>(gta::kSkinGlobalsGeomOff), &s_geomOff, 4);
			if (s_atmOff <= 0 || s_geomOff <= 0) return false;
		}
		const auto *hier = *reinterpret_cast<const rw::RpHAnimHierarchy *const *>(reinterpret_cast<const uint8_t *>(atomic) + s_atmOff);
		const auto *skin = *reinterpret_cast<const rw::RpSkin *const *>(reinterpret_cast<const uint8_t *>(atomic->geometry) + s_geomOff);
		if (!skin || !hier) return false;
		if (!g_skinBatch->HasPending()) FlushIm3DBatch();
		return g_skinBatch->CaptureSkinnedAtomic(g_dev, atomic, skin, hier);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		if (++g_sehFaults >= 3) SentinelStepDownTo(DegradeLevel::kL2Passthrough, "SkinnedCapture SEH fault threshold -> L2 passthrough");
		return false;
	}
}

// A stale prelight stream we decline to rebuild is what leaves GTA's COLOR0 scan without a write
// base, so both ways of declining get one line each instead of silence.
void ReportPrelightSkip(PrelightSkip reason, uintptr_t cb0, uintptr_t cb1,
                        uint32_t entrySize, uint32_t expectSize, uint32_t entrySerial, uint32_t meshSerial)
{
	static bool seenCallbacks = false, seenEntry = false; // [SimThread]
	bool &seen = (reason == PrelightSkip::ForeignCallbacks) ? seenCallbacks : seenEntry;
	if (seen) return;
	seen = true;
	if (reason == PrelightSkip::ForeignCallbacks) {
		// The skip is decided by the pair, so print the pair next to the stock one: two anonymous numbers
		// did not say which of the two callbacks a mod had taken over.
		char have0[160]{}, have1[160]{}, stock0[160]{}, stock1[160]{};
		AppendModForAddr(have0, sizeof(have0), cb0);
		AppendModForAddr(have1, sizeof(have1), cb1);
		AppendModForAddr(stock0, sizeof(stock0), gta::kD3D9DefaultInstance);
		AppendModForAddr(stock1, sizeof(stock1), gta::kD3D9DefaultReinstance);
		LogWarn("Prelight: instance pipeline is not stock (%s/%s, stock %s/%s), stale prelight stays with its owner",
		        have0, have1, stock0, stock1);
	}
	else
		LogWarn("Prelight: repEntry is not the stock D3D9 entry (size %u vs %u, serial %u vs %u), stale prelight stays",
		        static_cast<unsigned>(entrySize), static_cast<unsigned>(expectSize),
		        static_cast<unsigned>(entrySerial), static_cast<unsigned>(meshSerial));
}

void ValidatePrelightInstanceSeh(const void *node, const rw::RpGeometry &geom)
{
	PrelightSkip reason = PrelightSkip::NothingStale;
	uintptr_t cb0 = 0u, cb1 = 0u;
	uint32_t entrySize = 0u, expectSize = 0u, entrySerial = 0u, meshSerial = 0u;
	__try {
		const auto *callbacks = *reinterpret_cast<const uintptr_t *const *>(static_cast<const uint8_t *>(node) + 0x14);
		if (callbacks) { cb0 = callbacks[0]; cb1 = callbacks[1]; }
		reason = ClassifyStalePrelight(geom, callbacks);
		if (reason == PrelightSkip::Rebuilt) {
			InvalidateStalePrelight(geom, callbacks);
		} else if (reason == PrelightSkip::ForeignEntry) {
			const auto *entry = static_cast<const rw::D3D9GeometryEntry *>(geom.repEntry);
			entrySize    = entry->size;
			entrySerial  = entry->serialNumber;
			expectSize   = 0x40u + 0x24u * geom.mesh->numMeshes;
			meshSerial   = geom.mesh->serialNum;
		}
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		if (++g_sehFaults == 3) SentinelStepDownTo(DegradeLevel::kL2Passthrough, "Invalid native prelight entries -> L2 passthrough");
		return;
	}
	if (reason == PrelightSkip::ForeignCallbacks || reason == PrelightSkip::ForeignEntry) {
		ReportPrelightSkip(reason, cb0, cb1, entrySize, expectSize, entrySerial, meshSerial);
		return;
	}
	if (reason != PrelightSkip::Rebuilt) return;
	static bool reported = false; // [SimThread]
	if (!reported) {
		reported = true;
		LogInfo("Prelight: requested RW rebuild of stale vertex layout without a COLOR0 stream");
	}
}

int32_t __cdecl hkD3D9AtomicAllInOneNode(void *self, const rw::RxPipelineNodeParam *params)
{
	if (self && params && params->dataParam) {
		const auto *geom = static_cast<const rw::RpAtomic *>(params->dataParam)->geometry;
		if (g_geomCache) g_geomCache->BeforeNativeInstance(geom);
		if (geom && geom->lockedSinceLastInst == rw::kPrelightLock && geom->repEntry)
			ValidatePrelightInstanceSeh(self, *geom);
	}

	// Early-intercept rigid Retained atomics when RetainedStatic=1; when RetainedStatic=0,
	// still wrap external (non-vanilla) rcb pipelines with ScopedPassthroughMotion at SimHz > 1:1.
	if (self && params && params->dataParam && g_dev &&
	    SentinelLevel() >= DegradeLevel::kL3CoupledRetained && g_dev->IsRenderingToMainTarget()) {
		const auto *privData = *reinterpret_cast<const uint8_t *const *>(reinterpret_cast<const uint8_t *>(self) + 0x14);
		if (privData) {
			auto *atomic = static_cast<rw::RpAtomic *>(params->dataParam);
			auto isGtaCb = [](uintptr_t p) -> bool { return p == 0u || (p >= 0x00401000u && p < 0x00857000u); };
			const uintptr_t icb  = *reinterpret_cast<const uintptr_t *>(privData + 0x00);
			const uintptr_t ricb = *reinterpret_cast<const uintptr_t *>(privData + 0x04);
			const uintptr_t lcb  = *reinterpret_cast<const uintptr_t *>(privData + 0x08);
			const uintptr_t rcb  = *reinterpret_cast<const uintptr_t *>(privData + 0x0C);
			const bool isCarPid = atomic && atomic->pipeline && atomic->pipeline->pluginId == rw::kCustomCarEnvMapPipeId;
			if (!g_cfg.retainedStatic) {
				const bool hasHookedLeaf = (rcb == gta::kBuildingDnRenderCB && g_origBuildingDnCb) ||
				                           (rcb == gta::kBuildingRenderCB && g_origBuildingCb) ||
				                           (rcb == gta::kCarEnvMapRenderCB && g_origCarEnvMapCb) ||
				                           (rcb == gta::kMatFxRenderCB && g_origMatFxCb) ||
				                           (rcb == gta::kDefaultRenderCB && g_origDefaultCb);
				if (hasHookedLeaf || !IsSubTickInterpActive())
					return g_origAllInOneNode(self, params);
				ScopedPassthroughMotion pm;
				if (isCarPid || ShouldTrackBuildingPassthroughSeh(atomic)) pm.TrackAtomicIf(atomic, !isCarPid);
				return g_origAllInOneNode(self, params);
			}
			bool matched = false, isDn = false, isBld = false, isCar = false, isMfx = false;
			const auto route = isCarPid ? PrelightRoute::Ordinary :
				g_instancePrelight.Route(*atomic, !isGtaCb(icb), !isGtaCb(ricb));
			const bool clientColors = route != PrelightRoute::Ordinary;
			if (clientColors && g_manualTrace.load(std::memory_order_relaxed)) {
				auto event = PrelightEvent::Unverified;
				if (route == PrelightRoute::Observe) event = PrelightEvent::Initial;
				else if (!isGtaCb(ricb)) event = PrelightEvent::Custom;
				else if (g_instancePrelight.WasOverridden(*atomic->geometry)) event = PrelightEvent::OverrideDraw;
				DebugDeepRecordPrelight(event);
			}
			const bool icbSafe = isGtaCb(icb) || (atomic && (atomic->repEntry != nullptr || (atomic->geometry && atomic->geometry->repEntry != nullptr)));
			if (!clientColors && !g_dev->HasCustomShadersBound() && icbSafe && isGtaCb(ricb) && isGtaCb(lcb)) {
				if (rcb == gta::kBuildingDnRenderCB && g_origBuildingDnCb) { matched = true; isDn = ResolveBuildingAtomicIsDnSeh(atomic); isBld = true; }
				else if (rcb == gta::kBuildingRenderCB && g_origBuildingCb) { matched = true; isBld = true; }
				else if (rcb == gta::kCarEnvMapRenderCB && g_cfg.retainedDynamic && g_origCarEnvMapCb &&
				         !ShouldRouteCurCarToPassthrough(g_dev->CurrentFrameId(), reinterpret_cast<uintptr_t>(&hkCarEnvMapRenderCB), atomic)) { matched = true; isCar = true; }
				else if (rcb == gta::kMatFxRenderCB && g_cfg.retainedDynamic && g_origMatFxCb) { matched = true; isMfx = true; }
				else if (rcb == gta::kDefaultRenderCB && g_origDefaultCb) { matched = true; }
			}
			const bool prevFb = g_inAllInOneFallback; ScopedPassthroughMotion pm;
			if (matched) {
				const rw::RpGeometry *geom = atomic ? atomic->geometry : nullptr;
				if (geom && geom->numVertices > 0 && (geom->flags & 0x03000000u) == 0u &&
				    (geom->flags & (rw::kRpGeomPrelit | rw::kRpGeomNormals)) != 0u &&
				    geom->mesh && geom->mesh->numMeshes > 0 && (isBld || isCar || isMfx || !atomic->pipeline || atomic->pipeline->pluginId == 0u)) {
					if (TryCaptureSeh(atomic, geom->flags, isDn, isBld, isCar, isMfx)) return 1;
					pm.TrackAtomicIf(atomic, !isCarPid);
					g_inAllInOneFallback = true;
					const int32_t r = g_origAllInOneNode(self, params);
					g_inAllInOneFallback = prevFb; return r;
				}
				if (IsDebugSessionActive()) DebugDeepRecordLeafReject(4u);
				pm.TrackAtomicIf(atomic, !isCarPid);
			} else {
				LogExtAllInOneCallbacksOnce(icb, ricb, lcb, rcb);
				// A delegated render callback can still be drawing a client-owned vertex stream.
				const bool nativeLighting = isGtaCb(lcb) && !HasGlobalGraphicOverhaulMod(g_dev->CurrentFrameId());
				const bool allowDeleg = !clientColors && nativeLighting;
				if (!allowDeleg) FlushLeafCaptureIfTransparent();
				if (!nativeLighting || isCarPid || ShouldTrackBuildingPassthroughSeh(atomic)) pm.TrackAtomicIf(atomic, !isCarPid);
				const bool prevCap = g_leafCapturedInNode; g_leafCapturedInNode = false;
				g_inAllInOneFallback = !allowDeleg;
				int32_t r;
				if (route == PrelightRoute::Observe && atomic->geometry) {
					g_instancePrelight.Evict(atomic->geometry);
					InstancePrelightProbe probe(*atomic->geometry);
					r = g_origAllInOneNode(self, params);
					const bool verified = r && probe.Finish(g_instancePrelight, *atomic);
					if (g_manualTrace.load(std::memory_order_relaxed) && (verified || probe.Changed()))
						DebugDeepRecordPrelight(verified ? PrelightEvent::Verified : PrelightEvent::Swapped);
				} else {
					r = g_origAllInOneNode(self, params);
				}
				const bool didCap = g_leafCapturedInNode; g_leafCapturedInNode = prevCap;
				g_inAllInOneFallback = prevFb;
				if (!didCap && IsDebugSessionActive()) DebugDeepRecordLeafReject(3u);
				return r;
			}
			g_inAllInOneFallback = true;
			const int32_t r = g_origAllInOneNode(self, params);
			g_inAllInOneFallback = prevFb; return r;
		}
	}
	return g_origAllInOneNode(self, params);
}

int32_t __cdecl hkSkinD3D9AtomicAllInOneNode(void *self, const rw::RxPipelineNodeParam *params)
{
	auto *atomic = (params && params->dataParam) ? static_cast<rw::RpAtomic *>(params->dataParam) : nullptr;
	if (atomic) {
		const bool captured = TryCaptureSkinnedSeh(self, atomic);
		++(captured ? g_skinPath.fast : g_skinPath.native);
		if (g_manualTrace.load(std::memory_order_relaxed) && g_dev) {
			auto &stats = g_dev->SkinCaptureStats();
			if (captured) ++stats.accepted;
			else {
				++stats.native;
				if (!g_dev->IsRenderingToMainTarget()) ++stats.offscreenNative;
			}
		}
		if (captured) return 1;
	}
	FlushLeafCaptureBatch(); ScopedPassthroughMotion pm;
	if (atomic) {
		pm.TrackAtomicIf(atomic, false);
		float sph[4];
		if (pm.mid != 0u && g_dev && IsSubTickInterpActive() && g_dev->IsRenderingToMainTarget() &&
		    ComputeAtomicWorldSphereSeh(atomic, pm.pad, sph)) {
			RecordRenderedPedMotion(sph, pm.mid);
			const float headPos[3] = { sph[0], sph[1], sph[2] };
			World2DAnchorCollector::Instance().RecordPedAnchor(headPos, 0.95f, pm.mid);
		}
	}
	return g_origSkinNode(self, params);
}

int32_t __cdecl hkRpGeometryDestroy(rw::RpGeometry *geom)
{
	if (geom && geom->refCount <= 1) {
		FlushLeafCaptureRigidAndSkinned();
		g_instancePrelight.Evict(geom);
		if (g_geomCache) g_geomCache->Evict(geom);
		if (g_skinBatch) g_skinBatch->EvictGeometry(geom);
	}
	return g_origGeomDestroy(geom);
}

void ReadLiveRwEnvLights(mc::gfx::RetainedFrameEnv &env)
{
	__try {
		const rw::RpLight *pAmb = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightAmbient);
		if (pAmb && reinterpret_cast<uintptr_t>(pAmb) >= 0x10000u && (pAmb->object.object.flags & rw::kRpLightAtomicsFlag)) {
			env.ambientColor[0] = pAmb->color.r; env.ambientColor[1] = pAmb->color.g; env.ambientColor[2] = pAmb->color.b;
		}
		const rw::RpLight *pDir = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightDirect);
		if (pDir && reinterpret_cast<uintptr_t>(pDir) >= 0x10000u) {
			if (pDir->object.object.flags & rw::kRpLightAtomicsFlag) {
				env.sunColor[0] = pDir->color.r; env.sunColor[1] = pDir->color.g; env.sunColor[2] = pDir->color.b;
			}
			if (pDir->object.object.parent) {
				if (const rw::RwMatrix *lLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm)(static_cast<rw::RwFrame *>(pDir->object.object.parent))) {
					env.sunDir[0] = lLtm->at.x; env.sunDir[1] = lLtm->at.y; env.sunDir[2] = lLtm->at.z;
				}
			}
		}
		env.dnBalance = ReadDayNightBalance();
		mc::sim::RefreshBuildingDnExternalMod();
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

} // namespace

SkinPathCounts TakeSkinPathCounts()
{
	const SkinPathCounts c = g_skinPath;
	g_skinPath = {};
	return c;
}

void TakeBuildingCaptureCounts(uint32_t &reached, uint32_t &captured)
{
	reached  = g_buildingsReached;
	captured = g_buildingsCaptured;
	g_buildingsReached = g_buildingsCaptured = 0u;
}

bool IsBuildingDnRetainedActive() { return g_dev && g_installed && g_cfg.retainedStatic && g_origBuildingDnCb != nullptr; }

void FlushLeafCaptureRigidAndSkinned()
{
	if (!g_dev) return;
	bool flushedAny = false;
	MotionTracker::Instance().FlushToDevice(g_dev);

	const bool hasSkin = (g_skinBatch && g_skinBatch->HasPending());
	mc::gfx::RetainedFrameEnv env{};
	bool hasDeferredAlpha = false;
	if (g_pendingCount > 0u) {
		auto &draws = g_dev->RetainedDrawStream();
		const uint32_t startIdx = g_pendingStart;
		const uint32_t cnt      = (startIdx < draws.size())
			? (std::min)(g_pendingCount, static_cast<uint32_t>(draws.size()) - startIdx) : 0u;
		g_pendingStart = 0u; g_pendingCount = 0u;
		if (cnt > 0u) {
			g_dev->FillRetainedFrameEnv(env);
			ReadLiveRwEnvLights(env);
			if (g_manualTrace.load(std::memory_order_relaxed) && g_pendingDn.NeedsFlush(env.dnBalance))
				DebugDeepRecordPrelight(PrelightEvent::LateBalance);
			env.dnBalance = g_pendingDn.ForFlush(env.dnBalance);
			if (g_pendingHasLit && g_pendingLights.valid) {
				memcpy(env.ambientColor, g_pendingLights.amb, 12);
				memcpy(env.sunColor,     g_pendingLights.sun, 12);
				memcpy(env.sunDir,       g_pendingLights.dir, 12);
			}
			if (hasSkin) {
				g_pendingAlphaDraws.clear();
				uint32_t solidCnt = 0u;
				auto *arr = draws.data() + startIdx;
				for (uint32_t i = 0; i < cnt; ++i) {
					if (arr[i].pass == mc::gfx::RetainedPass::SolidOpaque) { if (solidCnt != i) arr[solidCnt] = arr[i]; ++solidCnt; }
					else g_pendingAlphaDraws.PushUninitialized() = arr[i];
				}
				draws.resize(startIdx + solidCnt);
				if (solidCnt > 0u) g_dev->SubmitRetainedBatchRange(env, startIdx, solidCnt);
				hasDeferredAlpha = !g_pendingAlphaDraws.empty();
			} else {
				g_dev->SubmitRetainedBatchRange(env, startIdx, cnt);
			}
			flushedAny = true;
		}
		g_pendingDn = {};
		g_pendingHasLit = false; g_pendingLights.valid = false;
	}
	if (hasSkin) { g_skinBatch->Flush(g_dev); flushedAny = true; }
	if (hasDeferredAlpha) {
		g_dev->SubmitRetainedBatch(env, g_pendingAlphaDraws.data(), static_cast<uint32_t>(g_pendingAlphaDraws.size()));
		g_pendingAlphaDraws.clear(); flushedAny = true;
	}
	if (flushedAny) {
		// Invalidate RenderWare's cached vertex declaration / FVF so when 100% of 3D geometry is captured
		// by Retained (e.g. interiors), RW cannot elide SetVertexDeclaration(Im2DVertexDecl) for the HUD
		// after an external D3D9 caller (SA-MP/Sprite) left FVF=0x44 (no TEX1) on the device.
		*reinterpret_cast<uint32_t *>(gta::kRwD3D9LastFvf)        = 0xFFFFFFFFu;
		*reinterpret_cast<uint32_t *>(gta::kRwD3D9LastVertexDecl) = 0xFFFFFFFFu;
	}
	g_dev->RestoreProxyTex0IfDirty();
}

void FlushLeafCaptureBatch() { FlushLeafCaptureRigidAndSkinned(); FlushIm3DBatch(); }

void OnRetainedDeviceReset()
{
	g_lightThread.store(0, std::memory_order_relaxed);
	g_overflow.Reset();
	g_pendingStart = 0u; g_pendingCount = 0u; g_sortSeq = 0; g_pendingAlphaDraws.clear();
	g_pendingHasLit = false; g_pendingLights.valid = false;
	g_pendingDn = {};
	g_instancePrelight.Clear();
	if (g_geomCache) g_geomCache->Clear();
	if (g_skinBatch) g_skinBatch->ClearCache();
	MotionTracker::Instance().ResetAll(); PedAttachLock::Instance().ResetAll();
	World2DAnchorCollector::Instance().ResetFrame(); ResetIm3DCapture();
}

static void BindLeafCaptureDevice(gfx::ProxyD3D11Device9 *dev)
{
	g_dev = dev;
	g_lightThread.store(GetCurrentThreadId(), std::memory_order_relaxed);
	const auto &vb = dev->RetainedVramBudgetInfo();
	if (g_geomCache) g_geomCache->SetCapacity(vb.megaVbVerts, vb.megaIbIndices);
	if (g_skinBatch) g_skinBatch->SetCapacity(vb.skinVbVerts, vb.skinIbIndices, vb.maxBoneFloat4s);
	dev->SetRetainedCallbacks(&FlushLeafCaptureBatch, &OnRetainedDeviceReset,
	                          &FlushLeafCaptureIfTransparent, &FlushLeafCaptureIfLit);
}

void DetachLeafCaptureDevice()
{
	if (!g_dev) return;
	g_dev->SetRetainedCallbacks(nullptr, nullptr);
	g_dev = nullptr;
	OnRetainedDeviceReset();
}

bool InstallLeafCapture(mc::gfx::ProxyD3D11Device9 *dev)
{
	if (!dev || !ShouldInstallLeafCaptureHooks(dev->IsRetainedReady(), SentinelLevel(), IsGta10US())) {
		return false;
	}

	// RenderWare trampolines outlive a D3D device. Repatching would chain into ourselves.
	if (g_installed) {
		BindLeafCaptureDevice(dev);
		return true;
	}
	g_dev = dev;
	if (!g_geomCache) g_geomCache = new GeometryCache();
	g_skinBatch = &PedSkinBatcher::Instance();
	g_pendingAlphaDraws.Reserve(512);

	// Verified 1.0 US prologues from gta_sa.exe.
	static constexpr uint8_t kExpectBuildingCb[6] = { 0x51, 0x0F, 0xB6, 0x44, 0x24, 0x10 };
	static constexpr uint8_t kExpectCarCb[9]      = { 0x83, 0xEC, 0x3C, 0xD9, 0x05, 0xD0, 0x12, 0x8D, 0x00 };
	static constexpr uint8_t kExpectMatFxCb[8]    = { 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x4C, 0x24, 0x08 };
	static constexpr uint8_t kExpectDefaultCb[5]  = { 0xA1, 0x4C, 0x24, 0x8E, 0x00 };
	static constexpr uint8_t kExpectAllInOne[7]   = { 0x8B, 0x44, 0x24, 0x08, 0x83, 0xEC, 0x0C };
	static constexpr uint8_t kExpectSkinNode[7]   = { 0x83, 0xEC, 0x20, 0x8B, 0x54, 0x24, 0x28 };
	static constexpr uint8_t kExpectGeomDest[5]   = { 0x56, 0x8B, 0x74, 0x24, 0x08 };
	static constexpr uint8_t kExpectClumpRnd[7]   = { 0x8B, 0x44, 0x24, 0x04, 0x53, 0x55, 0x56 };
	static constexpr uint8_t kExpectVehRnd[9]     = { 0x56, 0x8B, 0xF1, 0xD9, 0x86, 0xB0, 0x04, 0x00, 0x00 };

	const bool okDest     = PatchTrampoline(gta::kRpGeometryDestroy, 5, kExpectGeomDest, reinterpret_cast<void *>(&hkRpGeometryDestroy), reinterpret_cast<void **>(&g_origGeomDestroy));
	const bool okDn       = PatchTrampoline(gta::kBuildingDnRenderCB, 6, kExpectBuildingCb, reinterpret_cast<void *>(&hkBuildingDnRenderCB), reinterpret_cast<void **>(&g_origBuildingDnCb));
	const bool okBld      = PatchTrampoline(gta::kBuildingRenderCB, 6, kExpectBuildingCb, reinterpret_cast<void *>(&hkBuildingRenderCB), reinterpret_cast<void **>(&g_origBuildingCb));
	const bool okCar      = PatchTrampoline(gta::kCarEnvMapRenderCB, 9, kExpectCarCb, reinterpret_cast<void *>(&hkCarEnvMapRenderCB), reinterpret_cast<void **>(&g_origCarEnvMapCb));
	const bool okMatFx    = PatchTrampoline(gta::kMatFxRenderCB, 8, kExpectMatFxCb, reinterpret_cast<void *>(&hkMatFxRenderCB), reinterpret_cast<void **>(&g_origMatFxCb));
	const bool okDef      = PatchTrampoline(gta::kDefaultRenderCB, 5, kExpectDefaultCb, reinterpret_cast<void *>(&hkDefaultRenderCB), reinterpret_cast<void **>(&g_origDefaultCb));
	const bool okAllInOne = PatchTrampoline(gta::kD3D9AtomicAllInOne, 7, kExpectAllInOne, reinterpret_cast<void *>(&hkD3D9AtomicAllInOneNode), reinterpret_cast<void **>(&g_origAllInOneNode));
	const bool okSkin     = PatchTrampoline(gta::kSkinD3D9AtomicAllInOne, 7, kExpectSkinNode, reinterpret_cast<void *>(&hkSkinD3D9AtomicAllInOneNode), reinterpret_cast<void **>(&g_origSkinNode));
	const bool okClump    = PatchTrampoline(gta::kRpClumpRender, 7, kExpectClumpRnd, reinterpret_cast<void *>(&hkRpClumpRender), reinterpret_cast<void **>(&g_origClumpRender));
	const bool okVeh      = PatchTrampoline(gta::kCVehicleRender, 9, kExpectVehRnd, reinterpret_cast<void *>(&hkCVehicleRender), reinterpret_cast<void **>(&g_origVehicleRender));
	const bool okIm3D     = InstallIm3DCapture(dev);
	PedAttachLock::Instance().Install(dev);

	g_installed = okDn || okBld || okCar || okMatFx || okDef || okAllInOne || okSkin || okIm3D;
	if (g_installed) {
		BindLeafCaptureDevice(dev);
		InstallLightObserver();
	}

	LogInfo("LeafCapture: installed (DN=%d Bld=%d Car=%d MatFX=%d Def=%d AllInOne=%d Skin=%d Clump=%d Veh=%d Im3D=%d GeomDestroy=%d)",
	        okDn ? 1 : 0, okBld ? 1 : 0, okCar ? 1 : 0, okMatFx ? 1 : 0, okDef ? 1 : 0,
	        okAllInOne ? 1 : 0, okSkin ? 1 : 0, okClump ? 1 : 0, okVeh ? 1 : 0, okIm3D ? 1 : 0, okDest ? 1 : 0);
	return g_installed;
}

void ShutdownLeafCapture()
{
	g_lightThread.store(0, std::memory_order_relaxed);
	g_overflow.Reset();
	if (g_dev) g_dev->SetRetainedCallbacks(nullptr, nullptr);
	PedAttachLock::Instance().Shutdown();
	ShutdownIm3DCapture();
	g_pendingStart = 0u; g_pendingCount = 0u;
	g_pendingAlphaDraws.Release();
	g_pendingDn = {};
	g_instancePrelight.Clear();
	if (g_skinBatch) g_skinBatch->ClearCache();
	g_skinBatch = nullptr; delete g_geomCache; g_geomCache = nullptr;
	g_dev = nullptr; g_installed = false;
}

} // namespace mc::retained
