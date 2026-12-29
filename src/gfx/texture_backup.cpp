// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "texture_backup.h"

#include "../core/config.h"
#include "../core/log.h"
#include "../core/srw_seh_guard.h"

#include <atomic>
#include <bit>
#include <deque>
#include <string.h>
#include <vector>
#include <windows.h>

namespace mc::gfx {

namespace {

constexpr uint32_t kChunkBytes = kTextureBackupChunkBytes;
constexpr uint32_t kMaxChunks  = kTextureBackupMaxChunks;
constexpr uint32_t kViews      = 3u;   // 12 MB of address space at most

struct View {
	uint32_t chunk    = UINT32_MAX;
	uint8_t *data     = nullptr;
	uint32_t used     = 0u;
	uint32_t pinCount = 0u;
};

struct PoolState {
	uint32_t              curChunk   = UINT32_MAX;
	uint32_t              chunkUsed  = kChunkBytes;
	uint32_t              chunkCount = 0u;
	bool                  warned     = false;
	std::vector<uint64_t> freeLists[kTextureBackupNumClasses];
};

SRWLOCK           g_lock = SRWLOCK_INIT;
HANDLE            g_chunks[kMaxChunks]{};
uint8_t           g_chunkKind[kMaxChunks]{};
uint32_t          g_chunkCount   = 0u;
uint32_t          g_maxChunks    = 0u;
uint32_t          g_bufReserve   = 0u;
uint32_t          g_useCounter   = 0u;
uint64_t          g_mapViewCount = 0u;
View              g_views[kViews];
PoolState         g_pools[2]; // 0 = Texture, 1 = Buffer (guaranteed reserve so textures never starve meshes)
std::atomic<bool> g_everStored{ false }; // Lets the common "nothing is saved" case skip the lock.

// Saving runs on the thread that frees the buffer or the async backup worker, so its cost goes to the log.
struct StoreCost {
	uint32_t count = 0u, reportAt = 256u;
	uint64_t bytes = 0u;
	int64_t  ticks = 0, worst = 0;
} g_cost;

void EnsureLimitsLocked()
{
	if (g_maxChunks != 0u) return;
	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	if (GlobalMemoryStatusEx(&ms))
		g_maxChunks = ComputeTextureBackupMaxChunks(ms.ullTotalPhys, ms.ullAvailPageFile);
	else
		g_maxChunks = kTextureBackupMinChunks;
	g_bufReserve = ComputeTextureBackupBufferReserve(g_maxChunks);
}

bool IsChunkMappedLocked(uint32_t chunk) noexcept
{
	for (const View &v : g_views)
		if (v.data && v.chunk == chunk) return true;
	return false;
}

// Uploads come in bursts from one chunk, so a few cached views avoid mapping per texture.
// Never evicts a view currently pinned for an unlocked memcpy; falls back to a transient mapping if all views are pinned.
uint8_t *MapChunkLocked(uint32_t chunk, uint8_t *&transientOut)
{
	transientOut = nullptr;
	View *oldest = nullptr;
	for (View &v : g_views) {
		if (v.chunk == chunk && v.data) {
			v.used = ++g_useCounter;
			return v.data;
		}
		if (v.pinCount == 0u && (!oldest || v.used < oldest->used)) oldest = &v;
	}
	auto *data = static_cast<uint8_t *>(MapViewOfFile(g_chunks[chunk], FILE_MAP_ALL_ACCESS, 0u, 0u, kChunkBytes));
	if (!data) return nullptr;
	++g_mapViewCount;
	if (oldest) {
		if (oldest->data) UnmapViewOfFile(oldest->data);
		*oldest = { chunk, data, ++g_useCounter, 0u };
	} else {
		transientOut = data;
	}
	return data;
}

bool AllocFromExistingLocked(TextureBackup &out, uint32_t capacity, uint32_t cls, TextureBackupKind kind)
{
	EnsureLimitsLocked();
	const uint8_t ki = static_cast<uint8_t>(kind);
	PoolState &pool = g_pools[ki];
	auto &freeBlocks = pool.freeLists[cls];
	if (!freeBlocks.empty()) {
		// Prefer a free slot in a chunk already mapped in g_views so streaming bursts do not thrash
		// UnmapViewOfFile/MapViewOfFile TLB shootdowns and cold pagefile faults across hundreds of chunks (#469).
		size_t pick = freeBlocks.size() - 1u;
		const size_t scanLimit = (freeBlocks.size() > 4096u) ? (freeBlocks.size() - 4096u) : 0u;
		for (size_t i = freeBlocks.size(); i > scanLimit; --i) {
			const uint32_t candChunk = static_cast<uint32_t>(freeBlocks[i - 1u] >> 32);
			if (IsChunkMappedLocked(candChunk)) {
				pick = i - 1u;
				break;
			}
		}
		const uint64_t block = freeBlocks[pick];
		freeBlocks[pick] = freeBlocks.back();
		freeBlocks.pop_back();
		out.chunk    = static_cast<uint32_t>(block >> 32);
		out.offset   = static_cast<uint32_t>(block);
		out.capacity = capacity;
		return true;
	}
	// Tight 16-byte alignment avoids wasting hundreds of MB in power-of-two alignment holes inside 4 MB chunks.
	pool.chunkUsed = (pool.chunkUsed + 15u) & ~15u;
	if (pool.curChunk != UINT32_MAX && pool.chunkUsed + capacity <= kChunkBytes) {
		out.chunk    = pool.curChunk;
		out.offset   = pool.chunkUsed;
		out.capacity = capacity;
		pool.chunkUsed += capacity;
		return true;
	}
	return false;
}

bool AllocLocked(TextureBackup &out, uint32_t capacity, uint32_t cls, TextureBackupKind kind)
{
	if (AllocFromExistingLocked(out, capacity, cls, kind)) return true;
	const uint8_t ki = static_cast<uint8_t>(kind);
	PoolState &pool = g_pools[ki];
	const bool texQuotaOk = (kind == TextureBackupKind::Buffer) ||
	                        (pool.chunkCount < (g_maxChunks - g_bufReserve));
	const HANDLE section = (texQuotaOk && g_chunkCount < g_maxChunks)
		? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0u, kChunkBytes, nullptr) : nullptr;
	if (!section) {
		pool.chunkUsed = kChunkBytes;
		return false;
	}
	const uint32_t idx = g_chunkCount++;
	g_chunks[idx]    = section;
	g_chunkKind[idx] = ki;
	pool.curChunk    = idx;
	pool.chunkUsed   = capacity;
	++pool.chunkCount;
	out.chunk    = idx;
	out.offset   = 0u;
	out.capacity = capacity;
	return true;
}

void FreeLocked(TextureBackup &backup)
{
	const uint32_t c = backup.chunk;
	const uint32_t off = backup.offset;
	const uint32_t cap = backup.capacity;
	std::atomic_ref<uint32_t>(backup.chunk).store(UINT32_MAX, std::memory_order_seq_cst);
	backup.offset   = 0u;
	backup.capacity = 0u;
	backup.size     = 0u;
	if (c != UINT32_MAX && c < g_chunkCount) {
		uint32_t dummyCap = 0u;
		const uint32_t cls = QuantizeBackupClass(cap, dummyCap);
		g_pools[g_chunkKind[c]].freeLists[cls].push_back(
			(static_cast<uint64_t>(c) << 32) | off);
	}
}

// Allocates a private block without holding g_lock across CreateFileMappingW.
bool AllocBlockUnlocked(TextureBackup &out, uint32_t capacity, uint32_t cls, TextureBackupKind kind,
                        bool &warnOut, uint32_t &poolChunksOut)
{
	const uint8_t ki = static_cast<uint8_t>(kind);
	bool ok = false;
	bool needNewChunk = false;
	WithSrwExclusiveSeh(&g_lock, [&] {
		g_everStored.store(true, std::memory_order_release);
		ok = AllocFromExistingLocked(out, capacity, cls, kind);
		if (!ok) {
			PoolState &pool = g_pools[ki];
			const bool texQuotaOk = (kind == TextureBackupKind::Buffer) ||
			                        (pool.chunkCount < (g_maxChunks - g_bufReserve));
			needNewChunk = texQuotaOk && g_chunkCount < g_maxChunks;
			if (!needNewChunk) {
				pool.chunkUsed = kChunkBytes;
				warnOut = !pool.warned;
				if (warnOut) pool.warned = true;
				poolChunksOut = pool.chunkCount;
			}
		}
	});
	if (ok || !needNewChunk) return ok;

	HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0u, kChunkBytes, nullptr);
	HANDLE closeAfter = nullptr;
	WithSrwExclusiveSeh(&g_lock, [&] {
		PoolState &pool = g_pools[ki];
		ok = AllocFromExistingLocked(out, capacity, cls, kind);
		if (ok) {
			closeAfter = section;
			return;
		}
		const bool texQuotaOk = (kind == TextureBackupKind::Buffer) ||
		                        (pool.chunkCount < (g_maxChunks - g_bufReserve));
		if (section && texQuotaOk && g_chunkCount < g_maxChunks) {
			const uint32_t idx = g_chunkCount++;
			g_chunks[idx]    = section;
			g_chunkKind[idx] = ki;
			pool.curChunk    = idx;
			pool.chunkUsed   = capacity;
			++pool.chunkCount;
			out.chunk    = idx;
			out.offset   = 0u;
			out.capacity = capacity;
			ok = true;
		} else {
			closeAfter = section;
			pool.chunkUsed = kChunkBytes;
			warnOut = !pool.warned;
			if (warnOut) pool.warned = true;
			poolChunksOut = pool.chunkCount;
		}
	});
	if (closeAfter) CloseHandle(closeAfter);
	return ok;
}

// Pins a view for chunk without holding g_lock across MapViewOfFile or UnmapViewOfFile.
// Returns slot >= 0 for a pinned g_views entry, or slot == -1 for a transient mapping owned by the caller.
bool PinViewForChunk(uint32_t chunk, uint8_t *&outData, int &outSlot)
{
	outData = nullptr;
	outSlot = -1;
	HANDLE hSection = nullptr;
	WithSrwExclusiveSeh(&g_lock, [&] {
		for (int i = 0; i < static_cast<int>(kViews); ++i) {
			if (g_views[i].chunk == chunk && g_views[i].data) {
				g_views[i].used = ++g_useCounter;
				++g_views[i].pinCount;
				outData = g_views[i].data;
				outSlot = i;
				return;
			}
		}
		if (chunk < g_chunkCount) hSection = g_chunks[chunk];
	});
	if (outData) return true;
	if (!hSection) return false;

	auto *mapped = static_cast<uint8_t *>(MapViewOfFile(hSection, FILE_MAP_ALL_ACCESS, 0u, 0u, kChunkBytes));
	if (!mapped) return false;

	uint8_t *unmapAfter = nullptr;
	WithSrwExclusiveSeh(&g_lock, [&] {
		for (int i = 0; i < static_cast<int>(kViews); ++i) {
			if (g_views[i].chunk == chunk && g_views[i].data) {
				g_views[i].used = ++g_useCounter;
				++g_views[i].pinCount;
				outData = g_views[i].data;
				outSlot = i;
				unmapAfter = mapped;
				return;
			}
		}
		++g_mapViewCount;
		int victim = -1;
		for (int i = 0; i < static_cast<int>(kViews); ++i) {
			if (g_views[i].pinCount == 0u && (victim < 0 || g_views[i].used < g_views[victim].used))
				victim = i;
		}
		if (victim >= 0) {
			unmapAfter = g_views[victim].data;
			g_views[victim] = { chunk, mapped, ++g_useCounter, 1u };
			outData = mapped;
			outSlot = victim;
		} else {
			outData = mapped;
			outSlot = -1;
		}
	});
	if (unmapAfter) UnmapViewOfFile(unmapAfter);
	return true;
}

bool SafeCopyToView(void *dst, const void *src, size_t bytes) noexcept
{
	__try {
		memcpy(dst, src, bytes);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool SafeZeroView(void *dst, size_t bytes) noexcept
{
	__try {
		memset(dst, 0, bytes);
		return true;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return false;
	}
}

bool StoreTextureBackupImpl(TextureBackup &backup, const std::atomic<uint32_t> *gen, uint32_t expectedGen,
                            const void *data, size_t bytes, TextureBackupKind kind)
{
	if (!data || bytes == 0u || bytes > kChunkBytes) {
		if (!gen) FreeTextureBackup(backup);
		return false;
	}
	if (gen && gen->load(std::memory_order_acquire) != expectedGen) return false;
	LARGE_INTEGER start{}, end{};
	QueryPerformanceCounter(&start);
	const uint32_t size = static_cast<uint32_t>(bytes);
	uint32_t capacity = 0u;
	const uint32_t cls = QuantizeBackupClass(size, capacity);
	bool warn = false, report = false, ok = false;
	uint32_t poolChunks = 0u;
	StoreCost cost{};

	TextureBackup tmp{};
	if (AllocBlockUnlocked(tmp, capacity, cls, kind, warn, poolChunks)) {
		uint8_t *viewData = nullptr;
		int viewSlot = -1;
		bool copied = false;
		if ((!gen || gen->load(std::memory_order_acquire) == expectedGen) &&
		    PinViewForChunk(tmp.chunk, viewData, viewSlot)) {
			// Run pagefile memcpy completely outside g_lock so SimThread DropBackup/FreeTextureBackup
			// never stalls or convoys behind the async backup worker (#469/#517792).
			copied = SafeCopyToView(viewData + tmp.offset, data, size);
		}
		WithSrwExclusiveSeh(&g_lock, [&] {
			if (viewSlot >= 0 && g_views[viewSlot].pinCount > 0u) --g_views[viewSlot].pinCount;
			const bool stale = gen && gen->load(std::memory_order_seq_cst) != expectedGen;
			if (copied && !stale) {
				FreeLocked(backup);
				backup.offset   = tmp.offset;
				backup.capacity = tmp.capacity;
				backup.size     = size;
				std::atomic_ref<uint32_t>(backup.chunk).store(tmp.chunk, std::memory_order_seq_cst);
				// Dekker re-check paired with DropBackup's seq_cst gen++ -> ValidAtomic():
				// if DropBackup ran concurrently and skipped g_lock, free our new block immediately.
				if (gen && gen->load(std::memory_order_seq_cst) != expectedGen) {
					FreeLocked(backup);
					ok = false;
				} else {
					ok = true;
				}
			} else {
				FreeLocked(tmp);
				ok = false;
			}
			QueryPerformanceCounter(&end);
			const int64_t ticks = end.QuadPart - start.QuadPart;
			++g_cost.count;
			g_cost.bytes += ok ? size : 0u;
			g_cost.ticks += ticks;
			if (ticks > g_cost.worst) g_cost.worst = ticks;
			cost = g_cost;
			report = cost.count == cost.reportAt;
			if (report) g_cost.reportAt *= 4u;
		});
		if (viewSlot < 0 && viewData) UnmapViewOfFile(viewData);
	}
	if (report) {
		LARGE_INTEGER freq{};
		QueryPerformanceFrequency(&freq);
		const double ms = 1000.0 / static_cast<double>(freq.QuadPart);
		LogInfo("TextureBackup: saved %u levels, %.1f MB in %.2f ms, slowest %.3f ms", cost.count,
		        static_cast<double>(cost.bytes) / 1048576.0, static_cast<double>(cost.ticks) * ms,
		        static_cast<double>(cost.worst) * ms);
	}
	if (warn) {
		LogWarn("TextureBackup: no room for %s after %u MB, further %s are not saved",
		        kind == TextureBackupKind::Buffer ? "buffers" : "textures",
		        poolChunks * (kChunkBytes >> 20),
		        kind == TextureBackupKind::Buffer ? "buffers" : "textures");
	}
	return ok;
}

} // namespace

bool TextureBackupEnabled()
{
	return g_cfg.textureBackup || g_textureBackupOn.load(std::memory_order_relaxed);
}

bool StoreTextureBackup(TextureBackup &backup, const void *data, size_t bytes, TextureBackupKind kind)
{
	return StoreTextureBackupImpl(backup, nullptr, 0u, data, bytes, kind);
}

bool PatchTextureBackup(TextureBackup &backup, uint32_t totalSize, uint32_t offset, const void *data, size_t bytes,
                        TextureBackupKind kind)
{
	if (!data || totalSize == 0u || totalSize > kChunkBytes || bytes == 0u ||
	    offset > totalSize || bytes > totalSize - offset) {
		return false;
	}
	uint32_t capacity = 0u;
	const uint32_t cls = QuantizeBackupClass(totalSize, capacity);
	const uint8_t ki = static_cast<uint8_t>(kind);
	bool ok = false, warn = false;
	uint32_t poolChunks = 0u;
	uint8_t *transientView = nullptr;
	WithSrwExclusiveSeh(&g_lock, [&] {
		g_everStored.store(true, std::memory_order_release);
		const bool reuse = backup.Valid() && backup.chunk < g_chunkCount && g_chunkKind[backup.chunk] == ki &&
		                   backup.size == totalSize && backup.capacity == capacity;
		if (!reuse) FreeLocked(backup);
		TextureBackup target = reuse ? backup : TextureBackup{};
		ok = reuse || AllocLocked(target, capacity, cls, kind);
		if (ok) {
			uint8_t *view = MapChunkLocked(target.chunk, transientView);
			if (view) {
				uint8_t *dst = view + target.offset;
				bool copied = true;
				if (!reuse) {
					if (offset > 0u) copied = SafeZeroView(dst, offset);
					if (copied && offset + bytes < totalSize)
						copied = SafeZeroView(dst + offset + bytes, totalSize - offset - bytes);
				}
				if (copied) copied = SafeCopyToView(dst + offset, data, bytes);
				if (copied) {
					backup.offset   = target.offset;
					backup.capacity = target.capacity;
					backup.size     = totalSize;
					std::atomic_ref<uint32_t>(backup.chunk).store(target.chunk, std::memory_order_seq_cst);
				} else {
					if (reuse) FreeLocked(backup);
					else FreeLocked(target);
					ok = false;
				}
			} else {
				if (!reuse) FreeLocked(target);
				ok = false;
			}
		}
		PoolState &pool = g_pools[ki];
		warn = !ok && !pool.warned;
		if (warn) pool.warned = true;
		poolChunks = pool.chunkCount;
	});
	if (transientView) UnmapViewOfFile(transientView);
	if (warn) {
		LogWarn("TextureBackup: no room for %s after %u MB, further %s are not saved",
		        kind == TextureBackupKind::Buffer ? "buffers" : "textures",
		        poolChunks * (kChunkBytes >> 20),
		        kind == TextureBackupKind::Buffer ? "buffers" : "textures");
	}
	return ok;
}

uint32_t TextureBackupSize(const TextureBackup &backup)
{
	if (!g_everStored.load(std::memory_order_acquire)) return 0u;
	if (!backup.ValidAtomic()) return 0u;
	AcquireSRWLockShared(&g_lock);
	const uint32_t bytes = backup.Valid() ? backup.size : 0u;
	ReleaseSRWLockShared(&g_lock);
	return bytes;
}

bool LoadTextureBackup(const TextureBackup &backup, void *out, size_t bytes)
{
	if (!out) return false;
	if (!g_everStored.load(std::memory_order_acquire)) return false;
	// Another thread may free this backup and hand its block to a new owner, so nothing is read before the lock.
	uint8_t *transientView = nullptr;
	bool ok = false;
	WithSrwExclusiveSeh(&g_lock, [&] {
		const uint8_t *view = backup.Valid() && backup.size == bytes ? MapChunkLocked(backup.chunk, transientView) : nullptr;
		if (view)
			ok = SafeCopyToView(out, view + backup.offset, bytes);
	});
	if (transientView) UnmapViewOfFile(transientView);
	return ok;
}

void FreeTextureBackup(TextureBackup &backup)
{
	if (!g_everStored.load(std::memory_order_acquire)) return;
	if (!backup.ValidAtomic()) return;
	WithSrwExclusiveSeh(&g_lock, [&] {
		FreeLocked(backup);
	});
}

size_t TextureBackupReservedBytes()
{
	AcquireSRWLockShared(&g_lock);
	const size_t bytes = static_cast<size_t>(g_chunkCount) * kChunkBytes;
	ReleaseSRWLockShared(&g_lock);
	return bytes;
}

uint64_t TextureBackupMapViewCount()
{
	AcquireSRWLockShared(&g_lock);
	const uint64_t count = g_mapViewCount;
	ReleaseSRWLockShared(&g_lock);
	return count;
}

namespace {

SRWLOCK                            g_asyncLock = SRWLOCK_INIT;
std::deque<AsyncTextureBackupJob>  g_asyncQueue;
size_t                             g_asyncBytes = 0u;
std::atomic<uint32_t>              g_asyncPending{ 0u };
PTP_WORK                           g_asyncWork = nullptr;
bool                               g_asyncScheduled = false;
bool                               g_asyncShuttingDown = false;

bool StoreTextureBackupChecked(TextureBackup &backup, const std::atomic<uint32_t> *gen, uint32_t expectedGen,
                               const void *data, size_t bytes, TextureBackupKind kind)
{
	return StoreTextureBackupImpl(backup, gen, expectedGen, data, bytes, kind);
}

VOID CALLBACK AsyncBackupWorker(PTP_CALLBACK_INSTANCE, PVOID, PTP_WORK)
{
	for (;;) {
		AsyncTextureBackupJob job{};
		AcquireSRWLockExclusive(&g_asyncLock);
		if (g_asyncQueue.empty()) {
			g_asyncScheduled = false;
			ReleaseSRWLockExclusive(&g_asyncLock);
			return;
		}
		job = g_asyncQueue.front();
		g_asyncQueue.pop_front();
		ReleaseSRWLockExclusive(&g_asyncLock);

		if (job.dst && job.data && job.bytes > 0u)
			StoreTextureBackupChecked(*job.dst, job.gen, job.expectedGen, job.data, job.bytes, job.kind);

		if (job.releaseData && job.dataToken)   job.releaseData(job.dataToken);
		if (job.releaseOwner && job.owner)      job.releaseOwner(job.owner);

		AcquireSRWLockExclusive(&g_asyncLock);
		g_asyncBytes = (g_asyncBytes >= job.bytes) ? (g_asyncBytes - job.bytes) : 0u;
		g_asyncPending.fetch_sub(1u, std::memory_order_release);
		ReleaseSRWLockExclusive(&g_asyncLock);
	}
}

void DrainOrShutdownAsync(bool closeWork)
{
	if (!closeWork && g_asyncPending.load(std::memory_order_acquire) == 0u)
		return;
	AcquireSRWLockExclusive(&g_asyncLock);
	if (closeWork) g_asyncShuttingDown = true;
	PTP_WORK w = g_asyncWork;
	if (closeWork) g_asyncWork = nullptr;
	ReleaseSRWLockExclusive(&g_asyncLock);

	if (w) {
		WaitForThreadpoolWorkCallbacks(w, FALSE);
		if (closeWork) CloseThreadpoolWork(w);
	}
	if (closeWork) {
		AcquireSRWLockExclusive(&g_asyncLock);
		g_asyncShuttingDown = false;
		g_asyncScheduled = false;
		ReleaseSRWLockExclusive(&g_asyncLock);
	}
}

} // namespace

bool QueueTextureBackupAsync(const AsyncTextureBackupJob &job, size_t maxQueueBytes)
{
	if (!job.dst || !job.data || job.bytes == 0u || job.bytes > kChunkBytes || maxQueueBytes == 0u)
		return false;
	AcquireSRWLockExclusive(&g_asyncLock);
	if (g_asyncShuttingDown || g_asyncBytes + job.bytes > maxQueueBytes) {
		ReleaseSRWLockExclusive(&g_asyncLock);
		return false;
	}
	if (!g_asyncWork) {
		g_asyncWork = CreateThreadpoolWork(&AsyncBackupWorker, nullptr, nullptr);
		if (!g_asyncWork) {
			ReleaseSRWLockExclusive(&g_asyncLock);
			return false;
		}
	}
	g_asyncQueue.push_back(job);
	g_asyncBytes += job.bytes;
	g_asyncPending.fetch_add(1u, std::memory_order_release);
	if (!g_asyncScheduled) {
		g_asyncScheduled = true;
		SubmitThreadpoolWork(g_asyncWork);
	}
	ReleaseSRWLockExclusive(&g_asyncLock);
	return true;
}

void DrainTextureBackupAsync()
{
	DrainOrShutdownAsync(false);
}

void ShutdownTextureBackupAsync()
{
	DrainOrShutdownAsync(true);
}

} // namespace mc::gfx
