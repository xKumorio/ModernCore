// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "ref_pool_fix.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/sentinel.h"

#include <stdint.h>
#include <string.h>
#include <windows.h>

namespace mc::sim {
namespace {

constexpr uintptr_t kRefEmptyList    = 0x00BA1768u; // CReferences::pEmptyList
constexpr uintptr_t kRefHeadLoad     = 0x00571BB3u; // mov eax, [pEmptyList] inside CEntity::RegisterReference
constexpr uintptr_t kPruneReferences = 0x00571A90u; // CEntity::PruneReferences
constexpr uintptr_t kPedPool         = 0x00B74490u; // CPools::ms_pPedPool
constexpr uintptr_t kVehiclePool     = 0x00B74494u; // CPools::ms_pVehiclePool
constexpr uintptr_t kObjectPool      = 0x00B7449Cu; // CPools::ms_pObjectPool
constexpr int       kPedStride       = 0x7C4;
constexpr int       kVehicleStride   = 0xA18;
constexpr int       kObjectStride    = 0x19C;
constexpr int       kRefBlockSize    = 4096;
constexpr int       kRefMaxBlocks    = 64;

struct GtaPool {
	uint8_t     *objects;
	signed char *flags;
	int          size;
};

int      g_refBlocks   = 0;
DWORD    g_refPrunedAt = 0;
int      g_pruneCursor = 0;
bool     g_installed   = false;

void PrunePoolRange(uintptr_t poolPtr, int stride, int from, int to)
{
	using PruneFn = void(__thiscall *)(void *);
	GtaPool *p = *reinterpret_cast<GtaPool *const *>(poolPtr);
	if (!p || !p->objects || !p->flags) return;
	if (to > p->size) to = p->size;
	auto fn = reinterpret_cast<PruneFn>(kPruneReferences);
	for (int i = from; i < to; ++i) {
		if (p->flags[i] >= 0)
			fn(p->objects + static_cast<size_t>(i) * static_cast<size_t>(stride));
	}
}

// Incrementally prunes 1/64 of all entity pools every ~16 ms (full sweep ~1x/sec)
// instead of walking every ped, vehicle and object on every single RegisterReference overflow.
void PruneSlice()
{
	static constexpr struct { uintptr_t pool; int stride; } kPools[3] = {
		{ kPedPool,     kPedStride },
		{ kVehiclePool, kVehicleStride },
		{ kObjectPool,  kObjectStride },
	};
	int total = 0;
	for (const auto &q : kPools) {
		if (GtaPool *p = *reinterpret_cast<GtaPool *const *>(q.pool))
			total += p->size;
	}
	if (total <= 0) return;

	const int n = (total + 63) / 64;
	if (g_pruneCursor >= total) g_pruneCursor = 0;
	int base = 0;
	for (const auto &q : kPools) {
		GtaPool *p = *reinterpret_cast<GtaPool *const *>(q.pool);
		const int size = p ? p->size : 0;
		if (g_pruneCursor < base + size && g_pruneCursor + n > base) {
			const int from = (g_pruneCursor > base) ? (g_pruneCursor - base) : 0;
			PrunePoolRange(q.pool, q.stride, from, g_pruneCursor + n - base);
		}
		base += size;
	}
	g_pruneCursor += n;
}

DWORD __cdecl hkRefPoolHead()
{
	DWORD &head = *reinterpret_cast<DWORD *>(kRefEmptyList);
	const DWORD now = GetTickCount();
	if (now - g_refPrunedAt >= 16u) {
		g_refPrunedAt = now;
		PruneSlice();
	}
	if (!head && g_refBlocks < kRefMaxBlocks) {
		auto *block = static_cast<DWORD *>(
			VirtualAlloc(nullptr, static_cast<size_t>(kRefBlockSize) * 8u,
			             MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
		if (block) {
			for (int i = 0; i + 1 < kRefBlockSize; ++i)
				block[2 * i] = static_cast<DWORD>(reinterpret_cast<uintptr_t>(&block[2 * i + 2]));
			head = static_cast<DWORD>(reinterpret_cast<uintptr_t>(block));
			++g_refBlocks;
		}
	}
	return head;
}

} // namespace

bool InstallRefPoolFix()
{
	if (g_installed || !g_cfg.refPoolFix || !IsGta10US())
		return false;
	if (SentinelEnv().hasFLA) {
		LogInfo("RefPoolFix: fastman92limitAdjuster detected (manages pools/strides) - skipped");
		return false;
	}

	// Verify exact original 5 bytes: A1 68 17 BA 00 (mov eax, [0x00BA1768]).
	// If standalone RefPoolFix.asi / ModernFpsBoost.asi already patched this site, skip cleanly.
	static constexpr uint8_t kExpect[5] = { 0xA1, 0x68, 0x17, 0xBA, 0x00 };
	uint8_t call[5] = { 0xE8 };
	const int32_t rel = static_cast<int32_t>(
		reinterpret_cast<intptr_t>(&hkRefPoolHead) - static_cast<intptr_t>(kRefHeadLoad + 5u));
	memcpy(call + 1, &rel, 4);

	if (!PatchBytes(kRefHeadLoad, kExpect, call, 5)) {
		LogInfo("RefPoolFix: 0x571BB3 already patched by another mod - skipped");
		return false;
	}

	g_installed = true;
	LogInfo("RefPoolFix: installed (block=%d, maxBlocks=%d)", kRefBlockSize, kRefMaxBlocks);
	return true;
}

} // namespace mc::sim
