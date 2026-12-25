// Copyright (c) 2026 Softik Inquisitor. SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <cstdio>
#include "sim/cpu_opt_gta.cpp"
#include "retained/capture_policy.h"
#include "retained/instance_prelight.h"

namespace mc {
Config g_cfg{};
void DebugSessionSetDnExtMod(bool) {}
void LogInfo(const char *, ...) {}
void LogWarn(const char *, ...) {}
bool IsReadableRange(const void *, size_t) { return false; }
bool PatchBytes(uintptr_t, const void *, const void *, size_t) { return false; }
bool PatchTrampoline(uintptr_t, size_t, const uint8_t *, void *, void **, const char *) { return false; }
bool IsGta10US() { return false; }
DegradeLevel SentinelLevel() { return DegradeLevel::kL3CoupledRetained; }
JobSystem &JobSystem::Instance() { static JobSystem jobs; return jobs; }
void JobSystem::Shutdown() {}
void JobSystem::ParallelFor(uint32_t n, uint32_t, RangeFn fn, void *ctx) { fn(0, n, ctx); }
}

static int failures, locks, unlocks;
static void Check(bool value, const char *message)
{
	if (!value) { ++failures; printf("FAIL %s\n", message); }
}

static void *Lock(void *ptr, int32_t bits)
{
	++locks;
	auto *g = static_cast<mc::rw::RpGeometry *>(ptr);
	g->lockedSinceLastInst |= static_cast<uint16_t>(bits);
	return ptr;
}

static void *Unlock(void *ptr)
{
	++unlocks;
	return ptr;
}

int main()
{
	using namespace mc;
	g_cfg.retainedStatic = true;
	uintptr_t callbacks[] = {0, 0, 0, gta::kBuildingDnRenderCB};
	struct Node { uint8_t pad[20]; void *callbacks; } node{{}, callbacks};
	rw::RxPipeline pipe{};
	pipe.pluginId = rw::kCustomBuildingDnPipeId;
	pipe.numNodes = 1;
	pipe.nodes = &node;
	struct { rw::RpMeshHeader header; rw::RpMesh mesh; } meshes{{0, 1, 1, 3, 0}, {}};
	rw::RwRGBA live[5]{}, day[5]{}, night[5]{};
	for (int i = 0; i < 5; ++i) {
		live[i] = day[i] = {110, 124, 150, 255};
		night[i] = {16, 20, 30, 255};
	}
	rw::RpGeometry geom{};
	geom.numVertices = 5;
	geom.flags = rw::kRpGeomPrelit | rw::kRpGeomTextured | rw::kRpGeomLight;
	geom.mesh = &meshes.header;
	geom.preLitLum = live;
	rw::CDNGeomExtension ext{night, day, 0.0f};
	rw::RpAtomic atom{};
	atom.geometry = &geom;
	atom.pipeline = &pipe;
	auto update = [&](float balance) { sim::UpdateAtomicVertCols(&atom, &ext, balance, Lock, Unlock); };
	// State rejection can send the same building to native instancing after a retained draw.
	update(1.0f);
	Check(ext.currentDNValue == 1.0f && !memcmp(live, night, sizeof(live)), "native fallback still sees daylight at night");
	Check(!locks && !unlocks, "uninstanced vanilla mesh should not require an RW lock");
	rw::D3D9GeometryEntry native{};
	native.size = 0x40 + 0x24;
	native.owner = &geom;
	native.ownerRef = &geom.repEntry;
	native.destroyNotify = gta::kRwResEntryDestroy;
	native.serialNumber = geom.mesh->serialNum;
	native.numMeshes = geom.mesh->numMeshes;
	native.streams[0] = {&node, 0, 20, 0x12, 1, 0};
	native.vertexDeclaration = &node;
	native.totalVertices = geom.numVertices;
	geom.numMorphTargets = 1;
	geom.repEntry = &native;
	callbacks[0] = gta::kD3D9DefaultInstance;
	callbacks[1] = gta::kD3D9DefaultReinstance;
	geom.lockedSinceLastInst = 0;
	update(0.5f);
	Check(live[0].r == 63 && live[4].r == 63 && live[0].b == 90, "twilight SIMD and tail disagree with GPU");
	Check((geom.lockedSinceLastInst & 8) != 0, "native colors not marked dirty");
	retained::FinishRigidCapture(atom, true);
	Check(geom.lockedSinceLastInst == 8, "retained capture hid dirty prelight from native draw");
	Check(retained::InvalidateStalePrelight(geom, callbacks) && native.serialNumber != geom.mesh->serialNum,
	      "day/night update reached native reinstance without a writable color stream");
	geom.lockedSinceLastInst = 0;
	update(0.0f);
	Check(!memcmp(live, day, sizeof(live)), "daylight not restored");
	geom.repEntry = nullptr;
	atom.repEntry = &node;
	geom.lockedSinceLastInst = 8;
	retained::FinishRigidCapture(atom, true);
	Check(geom.lockedSinceLastInst == 8, "atomic-owned native instance lost dirty colors");
	retained::FinishRigidCapture(atom, false);
	Check(!geom.lockedSinceLastInst, "unrelated rigid draws changed");
	atom.repEntry = nullptr;
	const int prev = locks;
	callbacks[0] = 0x01000000u;
	update(1.0f);
	Check(locks == prev + 1 && locks == unlocks && live[4].r == 16, "custom pipeline must keep native lock protocol");
	retained::FinishRigidCapture(atom, true);
	Check(!geom.lockedSinceLastInst, "no native instance needs a pending update");
	// #169: Day/night vertex color blending must preserve dayCols.a (matching Retained GPU shaders).
	for (int i = 0; i < 5; ++i) {
		day[i]   = {110, 124, 150, static_cast<uint8_t>(40 + i * 35)};
		night[i] = {16, 20, 30, 255};
		live[i]  = day[i];
	}
	update(0.5f);
	for (int i = 0; i < 5; ++i)
		Check(live[i].a == day[i].a, "twilight blend overwrote dayCols alpha");
	update(1.0f);
	for (int i = 0; i < 5; ++i)
		Check(live[i].a == day[i].a && live[i].r == night[i].r, "full night overwrote dayCols alpha");
	return failures ? 1 : 0;
}
