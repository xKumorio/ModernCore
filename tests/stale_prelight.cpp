// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Standalone x86 test. From the repo root in an MSVC Native Tools prompt, run
// cl /std:c++20 /EHsc /O2 /W4 /WX /DNOMINMAX /Isrc tests\stale_prelight.cpp && stale_prelight.exe
#include "retained/instance_prelight.h"

#include <cstdio>
#include <cstring>

using namespace mc;
using namespace mc::retained;

namespace {

int failures = 0;

void check(bool ok, const char *label)
{
	if (!ok) { ++failures; std::printf("  FAIL: %s\n", label); }
}

// A geometry and D3D9 entry that satisfy every stock check.
struct Fixture {
	rw::RpMeshHeader mesh{};
	rw::RwRGBA colors[4]{};
	rw::RpGeometry geom{};
	rw::D3D9GeometryEntry entry{};
	uintptr_t callbacks[2]{};

	Fixture()
	{
		mesh.numMeshes = 2;
		mesh.serialNum = 7;
		geom.flags = rw::kRpGeomPrelit;
		geom.lockedSinceLastInst = rw::kPrelightLock;
		geom.numMorphTargets = 1;
		geom.numVertices = 4;
		geom.preLitLum = colors;
		geom.mesh = &mesh;
		geom.repEntry = &entry;
		entry.owner = &geom;
		entry.ownerRef = &geom.repEntry;
		entry.destroyNotify = gta::kRwResEntryDestroy;
		entry.size = 0x40u + 0x24u * mesh.numMeshes;
		entry.serialNumber = mesh.serialNum;
		entry.numMeshes = mesh.numMeshes;
		entry.vertexDeclaration = &mesh;
		callbacks[0] = gta::kD3D9DefaultInstance;
		callbacks[1] = gta::kD3D9DefaultReinstance;
	}
};

} // namespace

int main()
{
	std::puts("[stale_prelight]");

	{
		Fixture f;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::Rebuilt, "stock stale entry rebuilds");
		check(InvalidateStalePrelight(f.geom, f.callbacks), "invalidate reports a rebuild");
		check(f.entry.serialNumber == UINT32_MAX, "invalidate forces the mesh serial mismatch");
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::AlreadyPending, "pending invalidation is not a foreign entry");
		check(!InvalidateStalePrelight(f.geom, f.callbacks), "pending invalidation is not repeated");
	}
	{
		Fixture f;
		f.geom.lockedSinceLastInst = rw::kPrelightLock | 0x0002u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::Rebuilt, "combined prelight+vertex lock rebuilds");
		check(InvalidateStalePrelight(f.geom, f.callbacks), "combined lock invalidates stale layout");
		check(f.entry.serialNumber == UINT32_MAX, "combined lock forces serial mismatch");
	}
	{
		Fixture f;
		f.geom.lockedSinceLastInst = 0x0FFFu;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::Rebuilt, "rpGEOMETRYLOCKALL rebuilds stale layout");
		check(InvalidateStalePrelight(f.geom, f.callbacks), "rpGEOMETRYLOCKALL invalidates stale layout");
	}
	{
		Fixture f;
		f.geom.lockedSinceLastInst = 0x0002u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::NothingStale, "vertex-only lock without prelight bit is not stale");
	}
	{
		Fixture f;
		f.geom.flags = rw::kRpGeomPrelit | 0x02000000u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::Rebuilt, "bit 0x02000000 without 0x01000000 still reaches RW reinstance");
	}
	{
		Fixture f;
		f.geom.lockedSinceLastInst = 0;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::NothingStale, "unlocked geometry is not stale");
		check(f.entry.serialNumber == f.mesh.serialNum, "nothing is touched without a lock");
	}
	{
		Fixture f;
		f.geom.flags = 0;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::NothingStale, "geometry without prelit is not ours");
	}
	{
		Fixture f;
		f.geom.flags = rw::kRpGeomPrelit | 0x01000000u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::NothingStale, "native instance is left to RW");
	}
	{
		Fixture f;
		f.geom.numMorphTargets = 2;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::NothingStale, "multi-morph keeps its own instance");
	}
	{
		Fixture f;
		f.callbacks[0] = 0x12345678u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::ForeignCallbacks, "modded instancer is reported as foreign");
		check(!InvalidateStalePrelight(f.geom, f.callbacks), "foreign instancer is never invalidated");
		check(f.entry.serialNumber == f.mesh.serialNum, "foreign instancer keeps its serial");
	}
	{
		Fixture f;
		f.callbacks[1] = 0x12345678u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::ForeignCallbacks, "modded reinstance is reported as foreign");
	}
	{
		Fixture f;
		f.entry.size += 4u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::ForeignEntry, "entry of another size is foreign");
		check(f.entry.serialNumber == f.mesh.serialNum, "foreign entry keeps its serial");
	}
	{
		Fixture f;
		f.entry.destroyNotify = 0u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::ForeignEntry, "entry with another destructor is foreign");
	}
	{
		Fixture f;
		f.entry.serialNumber = 99u;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::ForeignEntry, "entry for another mesh serial is foreign");
	}
	{
		Fixture f;
		f.entry.streams[1].geometryFlags = rw::kPrelightLock;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::AlreadyLocked, "live prelight stream needs no rebuild");
		check(!InvalidateStalePrelight(f.geom, f.callbacks), "live prelight stream is left alone");
	}
	{
		Fixture f;
		f.geom.repEntry = nullptr;
		check(ClassifyStalePrelight(f.geom, f.callbacks) == PrelightSkip::NothingStale, "geometry without an instance is not stale");
	}
	{
		Fixture f;
		check(ClassifyStalePrelight(f.geom, nullptr) == PrelightSkip::NothingStale, "missing callbacks table is not stale");
	}

	if (failures) { std::printf("[stale_prelight] %d failure(s)\n", failures); return 1; }
	std::puts("[stale_prelight] OK");
	return 0;
}
