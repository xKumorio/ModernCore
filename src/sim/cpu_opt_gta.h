// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace mc::sim {

// Caches empty CShadows::StoreStaticShadow (0x70BA00) results (up to -60% CPU in heavy mapping).
bool InstallStaticShadowCache();

// Disables GTA:SA 2004 PS2 CPU software occlusion by redirecting the sole CRenderer::ConstructRenderList
// callsite (0x555859 -> 0x7201C0) while leaving 0x7201C0's prologue untouched for 1-byte external toggles
// (MTA:SA CWorldSA::SetOcclusionsEnabled, MixSets, CLEO), plus early-out on CEntity::IsEntityOccluded (0x71FAE0).
bool InstallOcclusionOff();

// Validates a 5-byte relative CALL (E8 rel32) at callsiteAddr targeting expectedTarget and builds
// a replacement CALL to hookTarget without touching expectedTarget's prologue bytes.
inline bool BuildCallsitePatch(const uint8_t curBytes[5], uintptr_t callsiteAddr,
                               uintptr_t expectedTarget, uintptr_t hookTarget,
                               uint8_t outPatch[5]) noexcept
{
	if (!curBytes || !outPatch || curBytes[0] != 0xE8u) return false;
	const int32_t curRel = static_cast<int32_t>(
		static_cast<uint32_t>(curBytes[1]) |
		(static_cast<uint32_t>(curBytes[2]) << 8) |
		(static_cast<uint32_t>(curBytes[3]) << 16) |
		(static_cast<uint32_t>(curBytes[4]) << 24));
	const uintptr_t actualTarget = (callsiteAddr + 5u) + static_cast<uintptr_t>(static_cast<intptr_t>(curRel));
	if (actualTarget != expectedTarget) return false;
	const intptr_t diff = static_cast<intptr_t>(hookTarget) - static_cast<intptr_t>(callsiteAddr + 5u);
	const uint32_t newRel = static_cast<uint32_t>(static_cast<int32_t>(diff));
	outPatch[0] = 0xE8u;
	outPatch[1] = static_cast<uint8_t>(newRel & 0xFFu);
	outPatch[2] = static_cast<uint8_t>((newRel >> 8) & 0xFFu);
	outPatch[3] = static_cast<uint8_t>((newRel >> 16) & 0xFFu);
	outPatch[4] = static_cast<uint8_t>((newRel >> 24) & 0xFFu);
	return true;
}

// Synchronizes day/night colors for retained and native building draws (0x5D6850).
using BuildingDnRetainedActiveFn = bool (*)();
bool InstallBuildingDnVertColOpt(bool retainedGpuActive = true, BuildingDnRetainedActiveFn retainedActiveFn = nullptr);
// True when an external lighting/color mod patched 0x5D6850 (UpdateAtomicVertCols).
bool IsBuildingDnExternalMod();
void RefreshBuildingDnExternalMod();

// Replaces GTA:SA's O(N) CModelInfo::GetModelInfo linear scans (0x4C5A20, 0x4C59B0) with an O(1) FLA-safe hash index.
bool InstallModelInfoHashOpt();

// Names that were not found and how often the table was made anew, since the last call. [SimThread]
struct ModelNameCounts { uint32_t misses = 0u, rebuilds = 0u; };
ModelNameCounts TakeModelNameCounts();

// Caches Windows DSOUND.dll's uncached HKLM\SOFTWARE\Microsoft\APL RegOpenKeyExA check (~0.70ms/tick saved in crowds).
bool InstallDsoundAplCache();

// Caches unchanged CVehicleModelInfo::SetEnvMapCoeff (0x4C9800) calls to skip per-frame clump/material callback walks.
bool InstallVehEnvMapCoeffCache();

// Caches CAETrackLoader::GetBeatInfo (0x4E0A70) to eliminate Rockstar's per-frame CreateFileA/ReadFile/CloseHandle spam
// when FrameLimiter=0 (~2.6%+ SimThread + Defender AV hitches), and skips empty FxPrimBP_c::Render (0x4A2C40) emitters.
bool InstallBeatInfoAndFxOpt();

// Preserve stock contact lighting outside rail surfaces with a missing night channel.
bool InstallPedNoColLightFix();

// 32-entry 4 KB page cache for redundant VirtualProtect(PAGE_EXECUTE_READWRITE) calls from azmp.dll/samp.dll (#206).
struct RwxPageCache {
	static constexpr uint32_t kCap = 32u;
	uintptr_t pages[kCap]{};
	uint32_t  nextVictim = 0u;

	void Clear() {
		for (uint32_t i = 0u; i < kCap; ++i) pages[i] = 0u;
		nextVictim = 0u;
	}

	static bool IsSinglePage(uintptr_t addr, size_t size, uintptr_t &outPage) {
		if (!addr || size == 0u || size > 4096u) return false;
		const uintptr_t p0 = addr & ~static_cast<uintptr_t>(0xFFFu);
		const uintptr_t p1 = (addr + size - 1u) & ~static_cast<uintptr_t>(0xFFFu);
		if (p0 != p1) return false;
		outPage = p0;
		return true;
	}

	bool Contains(uintptr_t page) const {
		if (!page) return false;
		for (uint32_t i = 0u; i < kCap; ++i)
			if (pages[i] == page) return true;
		return false;
	}

	void Insert(uintptr_t page) {
		if (!page || Contains(page)) return;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (pages[i] == 0u) { pages[i] = page; return; }
		}
		pages[nextVictim] = page;
		nextVictim = (nextVictim + 1u) % kCap;
	}

	void EvictRange(uintptr_t addr, size_t size) {
		if (!addr || size == 0u) return;
		const uintptr_t first = addr & ~static_cast<uintptr_t>(0xFFFu);
		const uintptr_t end   = addr + size - 1u;
		const uintptr_t last  = (end >= addr) ? (end & ~static_cast<uintptr_t>(0xFFFu)) : first;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (pages[i] >= first && pages[i] <= last) pages[i] = 0u;
		}
	}
};

// 16-entry 4 KB page cache for per-draw PAGE_READONLY <-> PAGE_READWRITE data vtable toggles
// (e.g. arizona.asi arizona_attach_render patching 8 bytes of IDirect3DDevice9 vtable every frame).
struct RoDataPageCache {
	static constexpr uint32_t kCap = 16u;
	static constexpr size_t   kMaxBytes = 64u;
	struct Entry {
		uintptr_t page = 0u;
		uint32_t  origProt = 0u;
	};
	Entry    entries[kCap]{};
	uint32_t nextVictim = 0u;

	void Clear() {
		for (uint32_t i = 0u; i < kCap; ++i) entries[i] = {};
		nextVictim = 0u;
	}

	static bool IsEligible(uintptr_t addr, size_t size, uintptr_t &outPage) {
		if (!addr || size == 0u || size > kMaxBytes) return false;
		return RwxPageCache::IsSinglePage(addr, size, outPage);
	}

	bool Lookup(uintptr_t page, uint32_t &outOrigProt) const {
		if (!page) return false;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (entries[i].page == page) {
				outOrigProt = entries[i].origProt;
				return true;
			}
		}
		return false;
	}

	void Insert(uintptr_t page, uint32_t origProt) {
		if (!page || !origProt) return;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (entries[i].page == page) { entries[i].origProt = origProt; return; }
		}
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (entries[i].page == 0u) { entries[i] = { page, origProt }; return; }
		}
		entries[nextVictim] = { page, origProt };
		nextVictim = (nextVictim + 1u) % kCap;
	}

	void EvictRange(uintptr_t addr, size_t size) {
		if (!addr || size == 0u) return;
		const uintptr_t first = addr & ~static_cast<uintptr_t>(0xFFFu);
		const uintptr_t end   = addr + size - 1u;
		const uintptr_t last  = (end >= addr) ? (end & ~static_cast<uintptr_t>(0xFFFu)) : first;
		for (uint32_t i = 0u; i < kCap; ++i) {
			if (entries[i].page >= first && entries[i].page <= last) entries[i] = {};
		}
	}
};

// IAT-only (0 .text bytes touched) cache for KERNEL32!VirtualProtect in azmp.dll/samp.dll/arizona.asi
// to eliminate per-ped/per-attachment NtProtectVirtualMemory TLB-shootdown storms (#206, #390502).
bool InstallVirtualProtectRwxCache();
void InvalidateVirtualProtectRwxCache(uintptr_t addr, size_t size);

} // namespace mc::sim
