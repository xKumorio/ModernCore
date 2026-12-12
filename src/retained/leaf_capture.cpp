// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "leaf_capture.h"
#include "car_envmap.h"
#include "geometry_cache.h"
#include "im3d_capture.h"
#include "motion_tracker.h"
#include "ped_skin_batch.h"
#include "world2d_anchors.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/render_debug.h"
#include "../core/rw_types.h"
#include "../core/sentinel.h"
#include "../gfx/d3d11_device9.h"

#include <algorithm>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace mc::retained {

namespace {

using RenderCbFn     = void(__cdecl *)(void *repEntry, void *object, uint8_t type, uint32_t flags);
using AllInOneNodeFn = int32_t(__cdecl *)(void *self, const rw::RxPipelineNodeParam *params);
using SkinNodeFn     = int32_t(__cdecl *)(void *self, const rw::RxPipelineNodeParam *params);
using GeomDestroyFn  = int32_t(__cdecl *)(rw::RpGeometry *geom);
using FrameGetLtmFn  = rw::RwMatrix *(__cdecl *)(rw::RwFrame *frame);

RenderCbFn     g_origBuildingDnCb  = nullptr;
RenderCbFn     g_origBuildingCb    = nullptr;
RenderCbFn     g_origCarEnvMapCb   = nullptr;
RenderCbFn     g_origMatFxCb       = nullptr;
RenderCbFn     g_origDefaultCb     = nullptr;
AllInOneNodeFn g_origAllInOneNode  = nullptr;
SkinNodeFn     g_origSkinNode      = nullptr;
GeomDestroyFn  g_origGeomDestroy   = nullptr;
bool           g_inAllInOneFallback = false;

mc::gfx::ProxyD3D11Device9 *g_dev = nullptr;
GeometryCache              *g_geomCache = nullptr;
PedSkinBatcher             *g_skinBatch = nullptr;
struct RwLightSnap {
	float amb[3] = { 0.45f, 0.45f, 0.45f };
	float sun[3] = { 0.0f,  0.0f,  0.0f  };
	float dir[3] = { 0.0f,  0.0f, -1.0f  };
	bool  valid  = false;
};

struct PendingDrawBuf {
	mc::gfx::RetainedDrawSubmit *ptr  = nullptr;
	size_t                       cnt  = 0;
	size_t                       cap  = 0;

	void Reserve(size_t n)
	{
		if (n <= cap) return;
		size_t newCap = cap ? cap : 4096u;
		while (newCap < n) newCap *= 2u;
		auto *mem = static_cast<mc::gfx::RetainedDrawSubmit *>(
			realloc(ptr, newCap * sizeof(mc::gfx::RetainedDrawSubmit)));
		if (mem) { ptr = mem; cap = newCap; }
	}
	mc::gfx::RetainedDrawSubmit &PushUninitialized()
	{
		if (cnt >= cap) Reserve(cnt + 1u);
		return ptr[cnt++];
	}
	bool   empty() const { return cnt == 0; }
	size_t size()  const { return cnt; }
	void   clear()       { cnt = 0; }
	void   resize(size_t n) { if (n < cnt) cnt = n; }
	mc::gfx::RetainedDrawSubmit *data() { return ptr; }
	void   Release() { free(ptr); ptr = nullptr; cnt = 0; cap = 0; }
};

PendingDrawBuf g_pendingDraws;
bool           g_pendingHasLit         = false;
RwLightSnap g_pendingLights{};
uint32_t    g_sortSeq = 0;
uint64_t    g_dbgLastSimFrame = 0;
uint32_t    g_dbgBatchIdx = 0;
bool        g_installed = false;
int         g_sehFaults = 0;

void CopyRwTexNameSafe(const rw::RpMaterial *mat, char out[24])
{
	out[0] = '\0';
	if (!mat || !mat->texture) return;
	for (int i = 0; i < 23; ++i) {
		const char ch = mat->texture->name[i];
		if (ch == '\0') break;
		out[i] = (ch >= 32 && ch < 127) ? ch : '?';
		out[i + 1] = '\0';
	}
}

void RecordDebugReject(rw::RpAtomic *atomic, const rw::RpGeometry *geom, uint8_t reason,
                       bool isDnPipe, bool isBuildingPipe, bool isCarPipe,
                       uint32_t extraCode, const rw::RpMaterial *mat,
                       const mc::gfx::ProxyD3D11Device9::RetainedRenderStates *rs,
                       const rw::RwMatrix *ltm)
{
	if (!mc::IsRenderDebugRecording() || !g_dev) return;
	mc::RndDbgRejectedItem r{};
	r.simFrameId = g_dev->CurrentFrameId();
	r.atomicLow  = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(atomic));
	r.numMeshes  = (geom && geom->mesh) ? geom->mesh->numMeshes : 0u;
	r.extraCode  = extraCode;
	r.reason     = reason;
	r.pipe       = isCarPipe ? 3u : (isDnPipe ? 2u : (isBuildingPipe ? 1u : 0u));
	if (rs) {
		r.zWrite     = rs->zWrite ? 1u : 0u;
		r.alphaBlend = rs->alphaBlend ? 1u : 0u;
		r.cullMode   = static_cast<uint8_t>(rs->cullMode & 0xFFu);
		r.alphaRef   = static_cast<uint8_t>(rs->alphaRef & 0xFFu);
	}
	if (ltm) {
		r.worldPos[0] = ltm->pos.x; r.worldPos[1] = ltm->pos.y; r.worldPos[2] = ltm->pos.z;
	}
	CopyRwTexNameSafe(mat, r.texName);
	mc::RenderDebugRecordRejected(r);
}

void SampleRwLightsNoSeh(RwLightSnap &out)
{
	out = RwLightSnap{};
	const rw::RpLight *pAmb = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightAmbient);
	if (pAmb && reinterpret_cast<uintptr_t>(pAmb) >= 0x10000u) {
		if (pAmb->object.object.flags & rw::kRpLightAtomicsFlag) {
			out.amb[0] = pAmb->color.r;
			out.amb[1] = pAmb->color.g;
			out.amb[2] = pAmb->color.b;
		} else {
			out.amb[0] = out.amb[1] = out.amb[2] = 0.0f;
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
			static uint64_t s_sunFid = UINT64_MAX; static const void *s_sunParent = nullptr; static float s_sunDir[3] = { 0.0f, 0.0f, -1.0f };
			const uint64_t fid = g_dev ? g_dev->CurrentFrameId() : 0u;
			if (fid != s_sunFid || pDir->object.object.parent != s_sunParent) {
				if (const rw::RwMatrix *lLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm)(static_cast<rw::RwFrame *>(pDir->object.object.parent))) { s_sunDir[0] = lLtm->at.x; s_sunDir[1] = lLtm->at.y; s_sunDir[2] = lLtm->at.z; }
				s_sunFid = fid; s_sunParent = pDir->object.object.parent;
			}
			out.dir[0] = s_sunDir[0]; out.dir[1] = s_sunDir[1]; out.dir[2] = s_sunDir[2];
		}
	}
	out.valid = true;
}

bool LightsDiffer(const RwLightSnap &a, const RwLightSnap &b)
{
	for (int i = 0; i < 3; ++i) {
		if (fabsf(a.amb[i] - b.amb[i]) > 0.01f ||
		    fabsf(a.sun[i] - b.sun[i]) > 0.01f ||
		    fabsf(a.dir[i] - b.dir[i]) > 0.01f) {
			return true;
		}
	}
	return false;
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
	// CustomBuilding/DN/CarEnvMap pipelines encode MatFX envmap/specmap pass bits in the
	// raw uint32 representation of RpMaterial::surfaceProps.specular (CustomPipelinesCommon.h).
	// Building pipe only tests bit 0x1 (CBMATFX_ENVMAP_PASS_BIT); car pipe tests 0x7.
	// Fall back cleanly to original callback so reflections & specular maps stay 100% vanilla.
	if (!mat) return false;
	if (mat->pipeline != nullptr) return true;
	if (passMaskBits != 0u) {
		uint32_t passMask = 0;
		memcpy(&passMask, &mat->surfaceProps.specular, sizeof(passMask));
		if ((passMask & passMaskBits) != 0u)
			return true;
	}
	return false;
}

mc::gfx::D11Texture9 *ExtractProxyTexture(const rw::RwTexture *rwTex, bool &outHasAlpha, bool &outSwapped)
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
	mc::gfx::D11Texture9 *pTex = g_dev->ResolveExternalTexture(d3dTex, rwDev, outSwapped);
	if (pTex && outSwapped) {
		const D3DFORMAT f = pTex->Format();
		if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_A8B8G8R8 || f == D3DFMT_A4R4G4B4 ||
		    f == D3DFMT_A1R5G5B5 || f == D3DFMT_DXT3 || f == D3DFMT_DXT5) {
			outHasAlpha = true;
		}
	}
	return pTex;
}

bool TryCaptureBuildingAtomic(rw::RpAtomic *atomic, uint32_t geomFlags, bool isDnPipe, bool isBuildingPipe, bool isCarPipe = false)
{
	if (!g_dev || !g_geomCache || !g_cfg.retainedStatic ||
	    SentinelLevel() < DegradeLevel::kL3CoupledRetained) {
		return false;
	}
	if (!atomic || !atomic->geometry || !atomic->object.object.parent)
		return false;

	// Only capture main-backbuffer 3D world draws; offscreen RTs (SA-MP TextDrawSetPreviewModel,
	// real-time shadows, mirrors) route to native D3D11 passthrough. Vanilla RW pipelines unconditionally
	// call RwD3D9SetPixelShader(NULL), so any bound custom PS at entry is stale (e.g. left by aggmain.asi).
	if (!g_dev->IsRenderingToMainTarget())
		return false;

	// Preserve exact render order: flush any prior Im3D draws (e.g. sky dome) before starting rigid world batch.
	if (g_pendingDraws.empty())
		FlushIm3DBatch();

	const rw::RpGeometry *geom = atomic->geometry;
	if (!geom->mesh || geom->mesh->numMeshes == 0)
		return false;

	// Check material list for unsupported MatFX passes or custom material pipelines before capturing.
	// CCustomCarEnvMapPipeline EnvMap1 (0x1) + Specular (0x4) are rendered natively in Retained GPU!
	const uint32_t passMaskBits = isBuildingPipe ? 0x1u : 0u;
	const rw::RpMesh *rwMeshes = rw::FirstMesh(geom->mesh);
	for (uint16_t m = 0; m < geom->mesh->numMeshes; ++m) {
		const bool rejectMat = isCarPipe
			? !IsCarMaterialRetainedSupported(rwMeshes[m].material, geomFlags)
			: HasMatFxPass(rwMeshes[m].material, passMaskBits);
		if (rejectMat) {
			const rw::RpMaterial *mm = rwMeshes[m].material;
			uint32_t pm = 0;
			if (mm) memcpy(&pm, &mm->surfaceProps.specular, sizeof(pm));
			if (IsSimDumpActive()) {
				DebugDumpLine("  LEAF_REJ matfx pipe=%d bld=%d car=%d matPipe=%p specMask=0x%X meshes=%u",
				              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, isCarPipe ? 1 : 0,
				              mm ? static_cast<void *>(mm->pipeline) : nullptr, pm, geom->mesh->numMeshes);
			}
			if (mc::IsRenderDebugRecording())
				RecordDebugReject(atomic, geom, 1u, isDnPipe, isBuildingPipe, isCarPipe, pm, mm, nullptr, nullptr);
			return false;
		}
	}

	// Non-prelit geometry WITH vertex normals (e.g. dynamic-lit trees/props/SA-MP objects with stride=32)
	// uses RetainedGpuRenderer's exact RenderWare sun+ambient lighting path (flags & 4u, flags & 32u == 0).
	// Only fall back when BOTH prelit and normals are absent (pure ambient-saturated SA-MP color overrides).
	if ((geomFlags & rw::kRpGeomPrelit) == 0 && (geomFlags & rw::kRpGeomNormals) == 0) {
		if (IsSimDumpActive())
			DebugDumpLine("  LEAF_REJ noPrelitNoNorm pipe=%d bld=%d flags=0x%X meshes=%u",
			              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, geomFlags, geom->mesh->numMeshes);
		return false;
	}

	const CachedGeometry *cg = g_geomCache->GetOrExtract(g_dev, geom);
	if (!cg || cg->submeshes.size() != geom->mesh->numMeshes) {
		if (IsSimDumpActive())
			DebugDumpLine("  LEAF_REJ geomCache pipe=%d bld=%d numV=%d meshes=%u",
			              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, geom->numVertices, geom->mesh->numMeshes);
		return false;
	}

	auto fnGetLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm);
	const rw::RwMatrix *ltm = fnGetLtm(static_cast<rw::RwFrame *>(atomic->object.object.parent));
	if (!ltm)
		return false;

	// Max axis scale for conservative world bounding sphere radius (skip 3x sqrtf on orthonormal transforms).
	const float s2x = ltm->right.x * ltm->right.x + ltm->right.y * ltm->right.y + ltm->right.z * ltm->right.z;
	const float s2y = ltm->up.x    * ltm->up.x    + ltm->up.y    * ltm->up.y    + ltm->up.z    * ltm->up.z;
	const float s2z = ltm->at.x    * ltm->at.x    + ltm->at.y    * ltm->at.y    + ltm->at.z    * ltm->at.z;
	const float maxS2 = (std::max)({ s2x, s2y, s2z, 1e-8f });
	const float maxScale = (fabsf(maxS2 - 1.0f) < 1e-3f) ? 1.0f : sqrtf(maxS2);

	if (geom->mesh->numMeshes >= mc::gfx::RetainedGpuRenderer::kMaxDrawsPerBatch)
		return false;
	// Flush RenderWare's lazy state cache ONLY when dirty counters are non-zero (~90% of atomics skip the call!).
	if ((*reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyRsCount) |
	     *reinterpret_cast<const uint32_t *>(gta::kRwD3D9DirtyTssCount)) != 0u) {
		reinterpret_cast<void(__cdecl *)()>(gta::kRwD3D9RenderStateFlush)();
	}
	const auto &rs = g_dev->SnapshotRetainedRenderStates();
	// Reject special-state atomics (ZTest=OFF, stencil, custom blend) and camera-anchored skyboxes
	// (e.g. Amazing Online aggmain.asi skybox.dff placed at TheCamera.pos with ZENABLE=1) so they stay in FFP_3D.
	const float *camP = reinterpret_cast<const float *>(gta::kTheCamera + 0x9A4u);
	const float cdx = ltm->pos.x - camP[0], cdy = ltm->pos.y - camP[1], cdz = ltm->pos.z - camP[2];
	const bool isCamSky = (!isBuildingPipe && !isCarPipe && (cdx * cdx + cdy * cdy + cdz * cdz) < 0.04f);
	if (isCamSky || !rs.zEnable || rs.stencilEnable || (rs.colorWriteMask & 0xFu) != 0xFu ||
	    rs.stage1ColorOp > D3DTOP_DISABLE || rs.stage0Ttf != D3DTTFF_DISABLE || fabsf(rs.depthBias) > 1e-7f ||
	    rs.alphaFuncUnsupported ||
	    (rs.alphaBlend && (rs.srcBlend != D3DBLEND_SRCALPHA || rs.dstBlend != D3DBLEND_INVSRCALPHA))) {
		if (mc::IsRenderDebugRecording()) {
			const uint32_t code = (rs.stage1ColorOp & 0xFFu) | ((rs.srcBlend & 0xFu) << 8u) | ((rs.dstBlend & 0xFu) << 12u) |
			                      (rs.alphaFuncUnsupported ? 0x10000u : 0u) | (rs.zEnable ? 0u : 0x20000u);
			RecordDebugReject(atomic, geom, 4u, isDnPipe, isBuildingPipe, isCarPipe, code, rwMeshes[0].material, &rs, ltm);
		}
		FlushLeafCaptureRigidAndSkinned();
		return false;
	}
	if (g_pendingDraws.size() + geom->mesh->numMeshes >= mc::gfx::RetainedGpuRenderer::kMaxDrawsPerBatch)
		FlushLeafCaptureBatch();

	// Snapshot live RenderWare pAmbient/pDirect AT CAPTURE TIME (while CVehicle::SetupLighting is active),
	// never at deferred flush time after CVehicle::RemoveLighting has already darkened/cleared pAmbient!
	const bool atomicWillBeLit = ((geomFlags & rw::kRpGeomLight) != 0) &&
	                             (!isBuildingPipe || (geomFlags & rw::kRpGeomPrelit) == 0) &&
	                             cg->hasNormals;
	RwLightSnap curLights{};
	if (atomicWillBeLit) {
		SampleRwLightsNoSeh(curLights);
		if (g_pendingHasLit && g_pendingLights.valid && LightsDiffer(g_pendingLights, curLights))
			FlushLeafCaptureRigidAndSkinned();
	}

	const size_t startCount = g_pendingDraws.size();
	bool atomicHasLit   = false;
	float dispPad = 0.0f;
	// Track each atomic's own RwFrame (useRootFrame=false) so CBike::PreRender's leaning BIKE_CHASSIS/FORKS/SWINGARM
	// (and car doors/suspension) interpolate at 2000+ FPS; fast-spinning wheels (> 60 deg/tick) automatically fall back
	// to their leaning parent frame inside MotionTracker::TrackFrame!
	const uint32_t motionId = !isBuildingPipe
		? MotionTracker::Instance().TrackAtomic(atomic, g_dev->CurrentFrameId(), dispPad, false, ltm)
		: 0u;
	CarAtomicEnvCtx carEnv{};
	if (isCarPipe)
		BeginCarAtomicEnv(atomic, ltm, carEnv);

	for (uint16_t m = 0; m < geom->mesh->numMeshes; ++m) {
		const auto &cs = cg->submeshes[m];
		if (cs.indexCount == 0)
			continue;

		const rw::RpMaterial *mat = rwMeshes[m].material;
		const bool modMatCol = (geomFlags & rw::kRpGeomModulateMatCol) != 0;
		rw::RwRGBA mCol = (mat && modMatCol) ? mat->color : rw::RwRGBA{ 255, 255, 255, 255 };
		if (modMatCol && mCol.a == 0)
			continue; // SA-MP SetObjectMaterial hidden submesh

		bool texHasAlpha = false;
		bool swapped = false;
		mc::gfx::D11Texture9 *pTex = (mat && mat->texture) ? ExtractProxyTexture(mat->texture, texHasAlpha, swapped) : nullptr;
		// Upstream D3D9 SetTexture proxy overrides (SA-MP SetObjectMaterialText, custom vehicle plates)
		// rely on exact RenderWare draw ordering, per-object ALPHAREF, and proxy state -> passthrough cleanly.
		if (swapped || (mat && mat->texture && !pTex)) {
			if (IsSimDumpActive())
				DebugDumpLine("  LEAF_REJ tex pipe=%d bld=%d swapped=%d pTex=%p meshes=%u",
				              isDnPipe ? 1 : 0, isBuildingPipe ? 1 : 0, swapped ? 1 : 0,
				              static_cast<void *>(pTex), geom->mesh->numMeshes);
			if (mc::IsRenderDebugRecording())
				RecordDebugReject(atomic, geom, 5u, isDnPipe, isBuildingPipe, isCarPipe, swapped ? 1u : 2u, mat, &rs, ltm);
			g_pendingDraws.resize(startCount);
			g_dev->RestoreProxyTex0IfDirty();
			return false;
		}

		auto &item = g_pendingDraws.PushUninitialized();
		// Row-vector local->world columns packed as 3 rows (dot(posL, rowK.xyz) + rowK.w).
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

		const bool hasPrelit = (geomFlags & rw::kRpGeomPrelit) != 0;
		const bool geomLit   = (geomFlags & rw::kRpGeomLight) != 0;
		// RenderWare's RenderCB (rxD3D9DefaultRenderCallback / CustomCarEnvMap / CustomBuilding)
		// enables lighting from geometry flags (rpGEOMETRYLIGHT), not from stale D3DRS_LIGHTING left
		// behind by the previous draw (e.g. a prelit building or bypassed skinned ped before a weapon).
		const bool useLighting = geomLit && (!isBuildingPipe || !hasPrelit);
		uint32_t flags = 0;
		if (isCarPipe && mat && !FillCarMaterialRetained(g_dev, carEnv, mat, useLighting && cg->hasNormals, mCol, flags, item)) {
			g_pendingDraws.resize(startCount);
			g_dev->RestoreProxyTex0IfDirty();
			return false;
		}
		item.matColor    = static_cast<uint32_t>(mCol.r) |
		                   (static_cast<uint32_t>(mCol.g) << 8u) |
		                   (static_cast<uint32_t>(mCol.b) << 16u) |
		                   (static_cast<uint32_t>(mCol.a) << 24u);
		// Match GTA CustomPipeRenderCB: !lighting && !prelit renders untextured solid black (0xFF000000).
		if (!useLighting && !hasPrelit) {
			item.matColor = 0xFF000000u;
			pTex          = nullptr;
			texHasAlpha   = false;
			mCol.a        = 255u;
		}

		// Match RenderWare d3d9rendst.c (lines 1063, 1214): RW toggles D3DRS_ALPHATESTENABLE lazily inside
		// RwD3D9SetTexture / _rwD3D9RenderStateVertexAlphaEnable to _RwD3D9StateCache.alphaTestEnable
		// (alphaTestFunction != ALWAYS) whenever texture/vertex/material alpha is active, and clears it on
		// opaque draws. Since leaf capture bypasses RW's RenderCB, never trust stale D3DRS_ALPHATESTENABLE.
		const bool isLit = useLighting && cg->hasNormals;
		// D3D9 FFP lit geometry (DIFFUSEMATERIALSOURCE=MATERIAL) ignores vertex preLitLum.a;
		// only unlit geometry (or texture / material alpha) can introduce alpha translucency.
		const bool isTranslucent = texHasAlpha || (!isLit && cs.hasVertexAlpha) || (mCol.a < 255u);
		const bool rwAlphaTest   = isTranslucent && rs.alphaFuncActive;

		if (pTex) flags |= 1u;
		if (hasPrelit) {
			flags |= 32u;
			if (isDnPipe && cg->hasDayNight) flags |= 2u;
		}
		if (isLit)
			flags |= 4u;
		if (rwAlphaTest) flags |= 8u;
		if (rs.fogEnable) flags |= 16u;
		item.flags       = flags;
		item.alphaRef    = rs.alphaRefF;
		item.sortOrder   = g_sortSeq++;
		item.persistSlot = HashPersistSlot(atomic, m);
		item.cullMode    = (rs.cullMode == D3DCULL_NONE) ? 1u : ((rs.cullMode == D3DCULL_CW) ? 2u : 0u);
		item.pad         = 0u;

		if (pTex) {
			g_dev->RetainTextureInCmd(pTex);
			item.srcTex       = pTex->D3DTex();
			item.srcSrv       = pTex->Srv();
			item.texKey       = pTex->UniqueId();
			item.texRev       = pTex->ContentRevision();
			item.texValidMips = static_cast<uint8_t>(pTex->ValidMipCount());
		} else {
			item.srcTex       = nullptr;
			item.srcSrv       = nullptr;
			item.texKey       = 0u;
			item.texRev       = 0u;
			item.texValidMips = 0u;
		}

		// Match GTA:SA CRenderer & CVisibilityPlugins ZWrite/Cutout rules:
		// - !rs.zWrite (DontWriteZBuffer glass/signs) or non-vehicle bDistanceFade (mCol.a < 255 with alphaRef == 0) -> Transparent (ZWrite OFF)
		// - rs.zWrite && isTranslucent -> AlphaCutout (ZWrite ON, preserves DFF submesh order; flags&8u controls alpha-test discard)
		// - opaque -> SolidOpaque (ZWrite ON, no alpha discard)
		if (!rs.zWrite || (!isCarPipe && mCol.a < 255u && rs.alphaRef == 0u)) {
			item.pass  = mc::gfx::RetainedPass::Transparent;
			item.flags |= 64u;
		} else if (isTranslucent) {
			item.pass  = mc::gfx::RetainedPass::AlphaCutout;
			item.flags |= 64u;
		} else {
			item.pass  = mc::gfx::RetainedPass::SolidOpaque;
			item.flags &= ~8u; // SolidOpaque never alpha-discards
		}

		if ((item.flags & 4u) != 0u) atomicHasLit = true;
		if (mc::IsRenderDebugRecording()) {
			const uint64_t fid = g_dev->CurrentFrameId();
			if (fid != g_dbgLastSimFrame) { g_dbgLastSimFrame = fid; g_dbgBatchIdx = 0u; }
			mc::RndDbgCapturedItem dc{};
			dc.simFrameId  = fid;
			dc.batchIdx    = g_dbgBatchIdx;
			dc.sortOrder   = item.sortOrder;
			dc.flags       = item.flags;
			dc.matColor    = item.matColor;
			dc.baseVertex  = item.baseVertex;
			dc.indexStart  = item.indexStart;
			dc.indexCount  = item.indexCount;
			dc.motionId    = item.motionId;
			dc.persistSlot = item.persistSlot;
			dc.atomicLow   = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(atomic));
			dc.texKey      = item.texKey;
			dc.texRev      = item.texRev;
			dc.alphaRef    = item.alphaRef;
			memcpy(dc.sphere, item.boundSphere, 16);
			dc.worldPos[0] = ltm->pos.x; dc.worldPos[1] = ltm->pos.y; dc.worldPos[2] = ltm->pos.z;
			dc.pass        = static_cast<uint8_t>(item.pass);
			dc.pipe        = isCarPipe ? 3u : (isDnPipe ? 2u : (isBuildingPipe ? 1u : 0u));
			dc.cullMode    = item.cullMode;
			dc.texMips     = item.texValidMips;
			dc.rsBits      = (rs.zWrite ? 1u : 0u) | (rs.alphaBlend ? 2u : 0u) | (texHasAlpha ? 4u : 0u) |
			                 (cs.hasVertexAlpha ? 8u : 0u) | (cg->hasDayNight ? 16u : 0u) | (cg->hasNormals ? 32u : 0u);
			CopyRwTexNameSafe(mat, dc.texName);
			mc::RenderDebugRecordCaptured(dc);
		}
	}
	if (atomicHasLit && curLights.valid) {
		g_pendingHasLit = true;
		g_pendingLights = curLights;
	}
	// Clear RW's dirty flag ONLY after the atomic is committed to Retained (never before passthrough fallback!).
	const_cast<rw::RpGeometry *>(geom)->lockedSinceLastInst = 0;
	if (isCarPipe) {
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
	if (g_pendingHasLit || (g_skinBatch && g_skinBatch->HasPending()))
		FlushLeafCaptureRigidAndSkinned();
}

bool TryCaptureSeh(rw::RpAtomic *atomic, uint32_t flags, bool isDn, bool isBuildingPipe, bool isCarPipe = false)
{
	if (!g_dev || !g_geomCache || !g_cfg.retainedStatic || !atomic ||
	    SentinelLevel() < DegradeLevel::kL3CoupledRetained ||
	    !g_dev->IsRenderingToMainTarget()) {
		return false;
	}
	__try {
		return TryCaptureBuildingAtomic(atomic, flags, isDn, isBuildingPipe, isCarPipe);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		if (++g_sehFaults >= 3)
			SentinelStepDown("LeafCapture SEH fault threshold -> L2 passthrough");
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

void __cdecl hkBuildingDnRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	if (!g_inAllInOneFallback && type == 1u && TryCaptureSeh(atomic, flags, true, true))
		return;
	FlushLeafCaptureIfTransparent();
	g_origBuildingDnCb(repEntry, object, type, flags);
}

void __cdecl hkBuildingRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	if (!g_inAllInOneFallback && type == 1u && TryCaptureSeh(atomic, flags, false, true))
		return;
	FlushLeafCaptureIfTransparent();
	g_origBuildingCb(repEntry, object, type, flags);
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

void __cdecl hkDefaultRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	// Capture standard rigid atomics (SA-MP CreateObject ЦР stalls, ped weapons & accessories with full 4x3 scale).
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	const bool isDefaultRigid = !g_inAllInOneFallback && (type == 1u) && atomic &&
		(!atomic->pipeline || atomic->pipeline->pluginId == 0u);
	if (isDefaultRigid && TryCaptureSeh(atomic, flags, false, false))
		return;
	FlushLeafCaptureIfTransparent();
	uint32_t mid = 0u;
	float pad = 0.0f;
	if (type == 1u && g_dev && g_dev->IsRenderingToMainTarget() && IsSubTickInterpActive() && !IsNoDepthSkyboxState()) {
		mid = MotionTracker::Instance().TrackAtomic(atomic, g_dev->CurrentFrameId(), pad, false);
		if (mid) {
			MotionTracker::Instance().FlushToDevice(g_dev);
			g_dev->SetPassthroughMotionId(mid);
		}
	}
	g_origDefaultCb(repEntry, object, type, flags);
	if (mid && g_dev) g_dev->SetPassthroughMotionId(0u);
}

void __cdecl hkCarEnvMapRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	// Vehicles (_ok/_dam/_vlo, paint/remap/lights/plates/dirt + crash deformation via lockedSinceLastInst).
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	if (!g_inAllInOneFallback && g_cfg.retainedDynamic && type == 1u && TryCaptureSeh(atomic, flags, false, false, true))
		return;
	FlushLeafCaptureIfTransparent();
	uint32_t mid = 0u;
	float pad = 0.0f;
	if (type == 1u && g_dev && g_dev->IsRenderingToMainTarget() && IsSubTickInterpActive()) {
		mid = MotionTracker::Instance().TrackAtomic(atomic, g_dev->CurrentFrameId(), pad, false);
		if (mid) {
			MotionTracker::Instance().FlushToDevice(g_dev);
			g_dev->SetPassthroughMotionId(mid);
		}
	}
	float sph[4];
	if (type == 1u && g_dev && g_dev->IsRenderingToMainTarget() && ComputeAtomicWorldSphereSeh(atomic, pad, sph))
		World2DAnchorCollector::Instance().RecordVehicleAnchor(sph, 1.0f, mid);
	g_origCarEnvMapCb(repEntry, object, type, flags);
	if (mid && g_dev) g_dev->SetPassthroughMotionId(0u);
}

void __cdecl hkMatFxRenderCB(void *repEntry, void *object, uint8_t type, uint32_t flags)
{
	// RpMatFX D3D9 pipeline (chrome/envmap modded weapons, SA-MP attached accessories, MatFX objects).
	auto *atomic = static_cast<rw::RpAtomic *>(object);
	FlushLeafCaptureIfTransparent();
	uint32_t mid = 0u;
	float pad = 0.0f;
	if (type == 1u && g_dev && g_dev->IsRenderingToMainTarget() && IsSubTickInterpActive() && !IsNoDepthSkyboxState()) {
		mid = MotionTracker::Instance().TrackAtomic(atomic, g_dev->CurrentFrameId(), pad, false);
		if (mid) {
			MotionTracker::Instance().FlushToDevice(g_dev);
			g_dev->SetPassthroughMotionId(mid);
		}
	}
	g_origMatFxCb(repEntry, object, type, flags);
	if (mid && g_dev) g_dev->SetPassthroughMotionId(0u);
}

bool TryCaptureSkinnedSeh(rw::RpAtomic *atomic)
{
	if (!g_dev || !g_skinBatch || !g_cfg.retainedDynamic || !atomic ||
	    SentinelLevel() < DegradeLevel::kL3CoupledRetained ||
	    !g_dev->IsRenderingToMainTarget()) {
		return false;
	}
	__try {
		if (!atomic->geometry)
			return false;
		static int32_t s_atmOff = 0, s_geomOff = 0;
		if (s_atmOff <= 0 || s_geomOff <= 0) {
			SafeReadBytes(reinterpret_cast<const void *>(gta::kSkinGlobalsAtomicOff), &s_atmOff, 4);
			SafeReadBytes(reinterpret_cast<const void *>(gta::kSkinGlobalsGeomOff), &s_geomOff, 4);
			if (s_atmOff <= 0 || s_geomOff <= 0)
				return false;
		}
		const auto *hier = *reinterpret_cast<const rw::RpHAnimHierarchy *const *>(
			reinterpret_cast<const uint8_t *>(atomic) + s_atmOff);
		const auto *skin = *reinterpret_cast<const rw::RpSkin *const *>(
			reinterpret_cast<const uint8_t *>(atomic->geometry) + s_geomOff);
		if (!skin || !hier) return false;
		if (!g_skinBatch->HasPending())
			FlushIm3DBatch();
		return g_skinBatch->CaptureSkinnedAtomic(g_dev, atomic, skin, hier);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		if (++g_sehFaults >= 3)
			SentinelStepDown("SkinnedCapture SEH fault threshold -> L2 passthrough");
		return false;
	}
}

int32_t __cdecl hkD3D9AtomicAllInOneNode(void *self, const rw::RxPipelineNodeParam *params)
{
	// Early-intercept rigid Retained atomics BEFORE RW LRU relink, lightingCallBack, RwD3D9SetTransformWorld,
	// and NORMALIZENORMALS scale checks (all 100% discarded when Retained captures the atomic).
	if (self && params && params->dataParam && g_dev && g_cfg.retainedStatic &&
	    SentinelLevel() >= DegradeLevel::kL3CoupledRetained &&
	    g_dev->IsRenderingToMainTarget()) {
		const auto *privData = *reinterpret_cast<const uint8_t *const *>(
			reinterpret_cast<const uint8_t *>(self) + 0x14);
		if (privData) {
			const uintptr_t rcb = *reinterpret_cast<const uintptr_t *>(privData + 0x0C);
			bool matched = false, isDn = false, isBld = false, isCar = false;
			if (rcb == gta::kBuildingDnRenderCB) { matched = true; isDn = true; isBld = true; }
			else if (rcb == gta::kBuildingRenderCB) { matched = true; isBld = true; }
			else if (rcb == gta::kCarEnvMapRenderCB && g_cfg.retainedDynamic) { matched = true; isCar = true; }
			else if (rcb == gta::kDefaultRenderCB) { matched = true; }
			if (matched) {
				auto *atomic = static_cast<rw::RpAtomic *>(params->dataParam);
				const rw::RpGeometry *geom = atomic ? atomic->geometry : nullptr;
				if (geom && geom->numVertices > 0 && (geom->flags & 0x02000000u) == 0u &&
				    (geom->flags & (rw::kRpGeomPrelit | rw::kRpGeomNormals)) != 0u &&
				    geom->mesh && geom->mesh->numMeshes > 0 &&
				    (isBld || isCar || !atomic->pipeline || atomic->pipeline->pluginId == 0u)) {
					if (TryCaptureSeh(atomic, geom->flags, isDn, isBld, isCar))
						return 1;
					const bool prevFb = g_inAllInOneFallback;
					g_inAllInOneFallback = true;
					const int32_t r = g_origAllInOneNode(self, params);
					g_inAllInOneFallback = prevFb;
					return r;
				}
			}
		}
	}
	return g_origAllInOneNode(self, params);
}

int32_t __cdecl hkSkinD3D9AtomicAllInOneNode(void *self, const rw::RxPipelineNodeParam *params)
{
	auto *atomic = (params && params->dataParam) ? static_cast<rw::RpAtomic *>(params->dataParam) : nullptr;
	if (atomic && TryCaptureSkinnedSeh(atomic))
		return 1;
	FlushLeafCaptureBatch();
	uint32_t mid = 0u;
	float pad = 0.0f;
	if (atomic && g_dev && IsSubTickInterpActive()) {
		mid = MotionTracker::Instance().TrackAtomic(atomic, g_dev->CurrentFrameId(), pad, false);
		if (mid) {
			MotionTracker::Instance().FlushToDevice(g_dev);
			g_dev->SetPassthroughMotionId(mid);
		}
	}
	const int32_t r = g_origSkinNode(self, params);
	if (mid && g_dev) g_dev->SetPassthroughMotionId(0u);
	return r;
}

int32_t __cdecl hkRpGeometryDestroy(rw::RpGeometry *geom)
{
	if (geom && geom->refCount <= 1) {
		FlushLeafCaptureRigidAndSkinned();
		if (g_geomCache) g_geomCache->Evict(geom);
		if (g_skinBatch) g_skinBatch->EvictGeometry(geom);
	}
	return g_origGeomDestroy(geom);
}

void ReadLiveRwEnvLights(mc::gfx::RetainedFrameEnv &env)
{
	__try {
		const rw::RpLight *pAmb = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightAmbient);
		if (pAmb && reinterpret_cast<uintptr_t>(pAmb) >= 0x10000u &&
		    (pAmb->object.object.flags & rw::kRpLightAtomicsFlag)) {
			env.ambientColor[0] = pAmb->color.r;
			env.ambientColor[1] = pAmb->color.g;
			env.ambientColor[2] = pAmb->color.b;
		}
		const rw::RpLight *pDir = *reinterpret_cast<const rw::RpLight *const *>(gta::kLightDirect);
		if (pDir && reinterpret_cast<uintptr_t>(pDir) >= 0x10000u) {
			if (pDir->object.object.flags & rw::kRpLightAtomicsFlag) {
				env.sunColor[0] = pDir->color.r;
				env.sunColor[1] = pDir->color.g;
				env.sunColor[2] = pDir->color.b;
			}
			if (pDir->object.object.parent) {
				auto fnGetLtm = reinterpret_cast<FrameGetLtmFn>(gta::kRwFrameGetLtm);
				const rw::RwMatrix *lLtm = fnGetLtm(static_cast<rw::RwFrame *>(pDir->object.object.parent));
				if (lLtm) {
					env.sunDir[0] = lLtm->at.x;
					env.sunDir[1] = lLtm->at.y;
					env.sunDir[2] = lLtm->at.z;
				}
			}
		}
		const float dn = *reinterpret_cast<const float *>(gta::kDnBalanceParam);
		env.dnBalance = (std::max)(0.0f, (std::min)(1.0f, dn));
	} __except (EXCEPTION_EXECUTE_HANDLER) {
	}
}

} // namespace

void FlushLeafCaptureRigidAndSkinned()
{
	if (!g_dev) return;
	bool flushedAny = false;
	MotionTracker::Instance().FlushToDevice(g_dev);

	if (!g_pendingDraws.empty()) {
		mc::gfx::RetainedFrameEnv env{};
		g_dev->FillRetainedFrameEnv(env);
		// Populate dnBalance + fallback lights, then apply the exact capture-time pAmbient/pDirect for lit batches.
		ReadLiveRwEnvLights(env);
		if (g_pendingHasLit && g_pendingLights.valid) {
			memcpy(env.ambientColor, g_pendingLights.amb, 12);
			memcpy(env.sunColor,     g_pendingLights.sun, 12);
			memcpy(env.sunDir,       g_pendingLights.dir, 12);
		}
		if (mc::IsRenderDebugRecording()) {
			const uint64_t fid = g_dev->CurrentFrameId();
			if (fid != g_dbgLastSimFrame) { g_dbgLastSimFrame = fid; g_dbgBatchIdx = 0u; }
			mc::RenderDebugNotifyBatchFlush(fid, g_dbgBatchIdx, static_cast<uint32_t>(g_pendingDraws.size()),
			                                env.dnBalance, env.fogStart, env.fogEnd);
			++g_dbgBatchIdx;
		}
		g_dev->SubmitRetainedBatch(env, g_pendingDraws.data(), static_cast<uint32_t>(g_pendingDraws.size()));
		g_pendingDraws.clear();
		g_pendingHasLit         = false;
		g_pendingLights.valid   = false;
		flushedAny = true;
	}
	if (g_skinBatch && g_skinBatch->HasPending()) {
		g_skinBatch->Flush(g_dev);
		flushedAny = true;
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

void FlushLeafCaptureBatch()
{
	FlushLeafCaptureRigidAndSkinned();
	FlushIm3DBatch();
}

void OnRetainedDeviceReset()
{
	g_pendingDraws.clear();
	g_pendingHasLit         = false;
	g_pendingLights.valid   = false;
	g_sortSeq = 0;
	if (g_geomCache) g_geomCache->Clear();
	if (g_skinBatch) g_skinBatch->ClearCache();
	MotionTracker::Instance().ResetAll();
	World2DAnchorCollector::Instance().ResetFrame();
	ResetIm3DCapture();
}

bool InstallLeafCapture(mc::gfx::ProxyD3D11Device9 *dev)
{
	if (g_installed || !dev || !dev->IsRetainedReady() || !g_cfg.retainedStatic ||
	    SentinelLevel() < DegradeLevel::kL3CoupledRetained || !IsGta10US()) {
		return false;
	}

	g_dev = dev;
	if (!g_geomCache) g_geomCache = new GeometryCache();
	g_skinBatch = &PedSkinBatcher::Instance();
	g_pendingDraws.Reserve(4096);

	// Verified 1.0 US prologues from gta_sa.exe.
	static constexpr uint8_t kExpectBuildingCb[6] = { 0x51, 0x0F, 0xB6, 0x44, 0x24, 0x10 };
	static constexpr uint8_t kExpectCarCb[9]      = { 0x83, 0xEC, 0x3C, 0xD9, 0x05, 0xD0, 0x12, 0x8D, 0x00 };
	static constexpr uint8_t kExpectMatFxCb[8]    = { 0x8B, 0x44, 0x24, 0x0C, 0x8B, 0x4C, 0x24, 0x08 };
	static constexpr uint8_t kExpectDefaultCb[5]  = { 0xA1, 0x4C, 0x24, 0x8E, 0x00 };
	static constexpr uint8_t kExpectAllInOne[7]   = { 0x8B, 0x44, 0x24, 0x08, 0x83, 0xEC, 0x0C };
	static constexpr uint8_t kExpectSkinNode[7]   = { 0x83, 0xEC, 0x20, 0x8B, 0x54, 0x24, 0x28 };
	static constexpr uint8_t kExpectGeomDest[5]   = { 0x56, 0x8B, 0x74, 0x24, 0x08 };

	const bool okDest = PatchTrampoline(gta::kRpGeometryDestroy, 5, kExpectGeomDest,
	                                    reinterpret_cast<void *>(&hkRpGeometryDestroy),
	                                    reinterpret_cast<void **>(&g_origGeomDestroy));

	const bool okDn = PatchTrampoline(gta::kBuildingDnRenderCB, 6, kExpectBuildingCb,
	                                  reinterpret_cast<void *>(&hkBuildingDnRenderCB),
	                                  reinterpret_cast<void **>(&g_origBuildingDnCb));

	const bool okBld = PatchTrampoline(gta::kBuildingRenderCB, 6, kExpectBuildingCb,
	                                   reinterpret_cast<void *>(&hkBuildingRenderCB),
	                                   reinterpret_cast<void **>(&g_origBuildingCb));

	const bool okCar = g_cfg.retainedDynamic &&
	                   PatchTrampoline(gta::kCarEnvMapRenderCB, 9, kExpectCarCb,
	                                   reinterpret_cast<void *>(&hkCarEnvMapRenderCB),
	                                   reinterpret_cast<void **>(&g_origCarEnvMapCb));

	const bool okMatFx = PatchTrampoline(gta::kMatFxRenderCB, 8, kExpectMatFxCb,
	                                     reinterpret_cast<void *>(&hkMatFxRenderCB),
	                                     reinterpret_cast<void **>(&g_origMatFxCb));

	const bool okDef = PatchTrampoline(gta::kDefaultRenderCB, 5, kExpectDefaultCb,
	                                   reinterpret_cast<void *>(&hkDefaultRenderCB),
	                                   reinterpret_cast<void **>(&g_origDefaultCb));

	const bool okAllInOne = PatchTrampoline(gta::kD3D9AtomicAllInOne, 7, kExpectAllInOne,
	                                        reinterpret_cast<void *>(&hkD3D9AtomicAllInOneNode),
	                                        reinterpret_cast<void **>(&g_origAllInOneNode));

	const bool okSkin = g_cfg.retainedDynamic &&
	                    PatchTrampoline(gta::kSkinD3D9AtomicAllInOne, 7, kExpectSkinNode,
	                                    reinterpret_cast<void *>(&hkSkinD3D9AtomicAllInOneNode),
	                                    reinterpret_cast<void **>(&g_origSkinNode));

	const bool okIm3D = InstallIm3DCapture(dev);

	g_installed = okDn || okBld || okCar || okMatFx || okDef || okAllInOne || okSkin || okIm3D;
	if (g_installed)
		g_dev->SetRetainedCallbacks(&FlushLeafCaptureBatch, &OnRetainedDeviceReset,
		                            &FlushLeafCaptureIfTransparent, &FlushLeafCaptureIfLit);

	LogInfo("LeafCapture: installed (DN=%d Bld=%d Car=%d MatFX=%d Def=%d AllInOne=%d Skin=%d Im3D=%d GeomDestroy=%d)",
	        okDn ? 1 : 0, okBld ? 1 : 0, okCar ? 1 : 0, okMatFx ? 1 : 0, okDef ? 1 : 0,
	        okAllInOne ? 1 : 0, okSkin ? 1 : 0, okIm3D ? 1 : 0, okDest ? 1 : 0);
	return g_installed;
}

void ShutdownLeafCapture()
{
	if (g_dev) g_dev->SetRetainedCallbacks(nullptr, nullptr);
	ShutdownIm3DCapture();
	g_pendingDraws.Release();
	if (g_skinBatch) g_skinBatch->ClearCache();
	g_skinBatch = nullptr;
	delete g_geomCache;
	g_geomCache = nullptr;
	g_dev       = nullptr;
	g_installed = false;
}

} // namespace mc::retained
