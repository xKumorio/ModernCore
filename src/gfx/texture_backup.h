// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <bit>
#include <stddef.h>
#include <stdint.h>

namespace mc::gfx {

enum class TextureBackupKind : uint8_t {
	Texture = 0u,
	Buffer  = 1u,
};

constexpr uint32_t kTextureBackupChunkBytes = 4u * 1024u * 1024u;
constexpr uint32_t kTextureBackupMinChunks  = 192u; // 768 MB floor
constexpr uint32_t kTextureBackupMaxChunks  = 512u; // 2048 MB ceiling on >=12 GB RAM (still <=12 MB 32-bit VA)
constexpr uint32_t kTextureBackupBufReserve = 64u;  // 256 MB reserved for VB/IB so textures cannot starve geometry
constexpr uint32_t kTextureBackupMinBlock   = 64u;
constexpr uint32_t kTextureBackupNumClasses = 65u;  // 64 B .. 4 MiB in 4-step sub-octave classes (<=25% waste)

constexpr uint32_t ComputeTextureBackupMaxChunks(uint64_t totalPhysBytes, uint64_t availPageFileBytes)
{
	uint64_t cap = (totalPhysBytes / 6u) / kTextureBackupChunkBytes;
	if (availPageFileBytes > 0u) {
		const uint64_t byPf = (availPageFileBytes / 2u) / kTextureBackupChunkBytes;
		if (byPf < cap) cap = byPf;
	}
	if (cap < kTextureBackupMinChunks) cap = kTextureBackupMinChunks;
	if (cap > kTextureBackupMaxChunks) cap = kTextureBackupMaxChunks;
	return static_cast<uint32_t>(cap);
}

constexpr uint32_t ComputeTextureBackupBufferReserve(uint32_t maxChunks)
{
	const uint32_t quarter = maxChunks / 4u;
	return quarter < kTextureBackupBufReserve ? quarter : kTextureBackupBufReserve;
}

constexpr uint32_t QuantizeBackupClass(uint32_t size, uint32_t &outCap)
{
	if (size <= kTextureBackupMinBlock) {
		outCap = kTextureBackupMinBlock;
		return 0u;
	}
	const uint32_t hi   = std::bit_floor(size);
	const uint32_t step = hi >> 2u; // hi >= 64 -> step >= 16
	const uint32_t cap  = (size + step - 1u) & ~(step - 1u);
	const uint32_t oct  = static_cast<uint32_t>(std::countr_zero(hi)) - 6u;
	const uint32_t sub  = (cap - hi) / step;
	outCap = cap;
	return oct * 4u + sub;
}

// Pixels of a texture level or static VB/IB whose CPU buffer was freed. They live in pagefile-backed sections,
// so a TDR can be recovered from without spending 32-bit address space on every texture or mesh.
struct TextureBackup {
	uint32_t chunk    = UINT32_MAX;
	uint32_t offset   = 0u;
	uint32_t capacity = 0u;
	uint32_t size     = 0u;

	bool Valid() const { return chunk != UINT32_MAX; }
	// Lock-free atomic check paired with seq_cst generation updates in DropBackup / StoreTextureBackupImpl.
	bool ValidAtomic() const noexcept
	{
		return std::atomic_ref<uint32_t>(const_cast<uint32_t &>(chunk)).load(std::memory_order_seq_cst) != UINT32_MAX;
	}
};

// Enabled by TextureBackup=1, by an adapter known to reset, or by the first device loss of the session.
bool TextureBackupEnabled();
inline std::atomic<bool> g_textureBackupOn{ false };
inline void EnableTextureBackup() { g_textureBackupOn.store(true, std::memory_order_relaxed); }
// 128 MB Intel iGPUs reset (0x887A0020) in every #239 log, so waiting for the first loss costs all the textures.
constexpr bool AdapterNeedsTextureBackup(uint32_t vendorId, uint32_t vramMb) { return vendorId == 0x8086u && vramMb <= 128u; }
// Amazing Online / Arizona RP (CEF + thousands of HD textures in 32-bit VA) and FSE sessions hit 0x887A0020/0x887A0005
// resets on discrete GPUs (#319/#508653/#524/#669132); backing up textures/meshes to pagefile from boot costs <=12 MB VA
// and avoids blank early-loaded textures after TDR recovery.
constexpr bool ShouldAutoEnableTextureBackup(uint32_t vendorId, uint32_t vramMb,
                                             bool exclusiveFullscreen, bool hasAmazing,
                                             bool hasArizona = false)
{
	return AdapterNeedsTextureBackup(vendorId, vramMb) || exclusiveFullscreen || hasAmazing || hasArizona;
}

// The calls below may race for one backup: its fields are only touched under the storage lock.
// Replaces the previous contents. Returns false and leaves the backup empty when there is no room.
bool StoreTextureBackup(TextureBackup &backup, const void *data, size_t bytes,
                        TextureBackupKind kind = TextureBackupKind::Texture);
// Updates [offset, offset+bytes) inside a totalSize-byte backup (allocating and zeroing untouched bytes on first write).
bool PatchTextureBackup(TextureBackup &backup, uint32_t totalSize, uint32_t offset, const void *data, size_t bytes,
                        TextureBackupKind kind = TextureBackupKind::Texture);
uint32_t TextureBackupSize(const TextureBackup &backup);
bool LoadTextureBackup(const TextureBackup &backup, void *out, size_t bytes);
void FreeTextureBackup(TextureBackup &backup);

size_t TextureBackupReservedBytes();
uint64_t TextureBackupMapViewCount();

struct AsyncTextureBackupJob {
	TextureBackup         *dst           = nullptr;
	std::atomic<uint32_t> *gen           = nullptr;
	uint32_t               expectedGen   = 0u;
	const void            *data          = nullptr;
	size_t                 bytes         = 0u;
	void                  *dataToken     = nullptr;
	void                 (*releaseData)(void *)  = nullptr;
	void                  *owner         = nullptr;
	void                 (*releaseOwner)(void *) = nullptr;
	TextureBackupKind      kind          = TextureBackupKind::Texture;
};

// Dynamic 32-bit VA budget for queued async pagefile texture backups (#469/#520081).
// Healthy VA (>=384 MB) allows 64 MiB to absorb 500-800 texture Arizona bursts off SimThread;
// tight VA shrinks to 16 MiB, and critical VA (< critMb) forces immediate synchronous VA release.
constexpr size_t ComputeAsyncBackupQueueBudget(uint32_t freeVaMb, uint32_t critMb)
{
	if (freeVaMb > 0u && freeVaMb < critMb) return 0u;
	if (freeVaMb > 0u && freeVaMb < 384u)   return 16u * 1024u * 1024u;
	return 64u * 1024u * 1024u;
}

// Queues a pagefile texture backup off SimThread when in-flight bytes fit in maxQueueBytes.
// Returns true if queued (worker owns dataToken/owner release); false leaves caller responsible.
bool QueueTextureBackupAsync(const AsyncTextureBackupJob &job, size_t maxQueueBytes = 64u * 1024u * 1024u);
void DrainTextureBackupAsync();
void ShutdownTextureBackupAsync();

} // namespace mc::gfx
