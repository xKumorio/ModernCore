// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace mc {

// The game-side launcher loader keeps an internal frame cap of 144 for the overlay it hosts, and the
// renderer is held at that value even on a faster display: with the overlay page open a focused session
// reported Render=38-47 FPS at Gpu=3.59ms, and the same build reported 456-706 FPS with the page closed.
// The clamp is compiled into the packed UPX0 section of loader.dll, in the module we are already loaded
// into; this rewrites it to 1000 (0x3E8).
//
// Only the loader's own bytes are touched. The same constant also exists in the launcher's cef_host.exe
// child, but that is a different process: reaching it needs OpenProcess(PROCESS_VM_WRITE),
// VirtualProtectEx and WriteProcessMemory in our import table, which is exactly the shape an AV or a
// server-side import check looks for, and no opt-in key makes that trade worth taking. See
// docs/CEF_HOST_CAP.md.
//
// Off by default (CefHostCap in ModernCore.ini). The byte pattern belongs to one launcher build: on any
// other build the scan finds nothing and nothing is written.
struct CodePatch
{
	const uint8_t *from = nullptr;
	const uint8_t *to   = nullptr;
	size_t         len  = 0u;
};

enum class ScanVerdict
{
	kFound,     // exactly one site in the range
	kNotFound,  // no site, or the range/pattern is unusable
	kAmbiguous, // two sites: the pattern is not the one this file was written against
};

struct ScanHit
{
	uint64_t at             = 0u;
	bool     alreadyPatched = false; // the site already holds the replacement bytes
};

// A chunk has to hold the whole pattern plus the overlap that carries it across a boundary.
inline constexpr size_t kCefCapScanChunk = 64u * 1024u;
inline constexpr size_t kCefCapMaxPatch  = 64u;
// One scan walk reads a section in windows; a section larger than this is not the loader text block
// this file was written against, and walking it would keep the worker busy for no reason.
inline constexpr uint64_t kCefCapMaxScanBytes = 64u * 1024u * 1024u;

// The game-side loader keeps the clamp in its packed UPX0 section: cmp eax, 90h / mov ebx, eax / mov eax, 90h.
inline constexpr uint8_t kCefCapLoaderFrom[] = {
	0x3D, 0x90, 0x00, 0x00, 0x00, 0x89, 0xC3, 0xB8, 0x90, 0x00, 0x00, 0x00
};
inline constexpr uint8_t kCefCapLoaderTo[] = {
	0x3D, 0xE8, 0x03, 0x00, 0x00, 0x89, 0xC3, 0xB8, 0xE8, 0x03, 0x00, 0x00
};

inline constexpr CodePatch kCefCapPatches[] = {
	{ kCefCapLoaderFrom, kCefCapLoaderTo, sizeof(kCefCapLoaderFrom) },
};
inline constexpr size_t kCefCapSiteCount = sizeof(kCefCapPatches) / sizeof(kCefCapPatches[0]);

// A replacement of a different length would move every following byte, and an unchanged replacement
// would report success for a patch that does nothing.
constexpr bool CefCapPatchUsable(const CodePatch &p)
{
	if (!p.from || !p.to || p.len == 0u || p.len > kCefCapMaxPatch)
		return false;
	for (size_t i = 0; i < p.len; ++i)
		if (p.from[i] != p.to[i])
			return true;
	return false;
}

constexpr bool CefCapPatchesUsable()
{
	for (const CodePatch &p : kCefCapPatches)
		if (!CefCapPatchUsable(p))
			return false;
	return true;
}

// Walks [start, start + size) through a caller-supplied reader, so the same code runs over the section the
// scan reads and over the bytes a write reads back. A second match is refused rather than guessed at: two
// clamp sites mean this pattern no longer identifies the one the table was written for.
template <typename ReadFn>
ScanVerdict FindUniquePatch(uint64_t start, uint64_t size, const CodePatch &p, ReadFn read, ScanHit &hit)
{
	hit = ScanHit{};
	if (!CefCapPatchUsable(p) || start == 0u || size < p.len || size > kCefCapMaxScanBytes)
		return ScanVerdict::kNotFound;
	uint8_t buf[kCefCapScanChunk + kCefCapMaxPatch]{};
	bool found = false;
	for (uint64_t pos = start; pos + p.len <= start + size; pos += kCefCapScanChunk) {
		const uint64_t room = (start + size) - pos;
		const uint64_t want = (room < kCefCapScanChunk + p.len - 1u) ? room : (kCefCapScanChunk + p.len - 1u);
		if (!read(pos, buf, static_cast<size_t>(want)))
			return ScanVerdict::kNotFound;
		const uint64_t starts = ((want - p.len + 1u) < kCefCapScanChunk) ? (want - p.len + 1u) : kCefCapScanChunk;
		for (uint64_t i = 0; i < starts; ++i) {
			const bool isFrom = memcmp(buf + i, p.from, p.len) == 0;
			const bool isTo   = !isFrom && memcmp(buf + i, p.to, p.len) == 0;
			if (!isFrom && !isTo)
				continue;
			if (found)
				return ScanVerdict::kAmbiguous;
			found = true;
			hit.at = pos + i;
			hit.alreadyPatched = isTo;
		}
	}
	return found ? ScanVerdict::kFound : ScanVerdict::kNotFound;
}

enum class PeVerdict
{
	kOk,
	kNotMz,        // no IMAGE_DOS_SIGNATURE
	kBadLfanew,    // e_lfanew outside the bytes we managed to read
	kNotPe,        // no IMAGE_NT_SIGNATURE
	kBadOptional,  // optional header missing, truncated, not PE32, or SizeOfImage is zero
	kBadSections,  // section count/table inconsistent with the header block
	kNoSection,    // the named section is absent
	kSectionRange, // the section does not fit SizeOfImage
};

struct PeImageInfo
{
	uint32_t timeDateStamp = 0u; // logged so a build that does not match can be reported
	uint32_t sizeOfImage   = 0u;
	uint32_t numberOfSections = 0u;
};

// Validates as much of the header block as the section lookup needs. Everything is bounds-checked against
// headerBytes, because a packed image can hand back a truncated or self-contradicting header table and the
// scan range must not be taken from it unchecked.
inline PeVerdict ReadPeSection(const uint8_t *headers, size_t headerBytes, const char *name,
                               uint32_t &sectionVa, uint32_t &sectionSize, PeImageInfo &info)
{
	sectionVa = 0u;
	sectionSize = 0u;
	info = PeImageInfo{};
	if (!headers || headerBytes < 0x40u || !name || name[0] == '\0')
		return PeVerdict::kBadLfanew;
	if (headers[0] != 'M' || headers[1] != 'Z')
		return PeVerdict::kNotMz;
	int32_t lfanew = 0;
	memcpy(&lfanew, headers + 0x3C, sizeof(lfanew));
	if (lfanew < 0x40 || static_cast<size_t>(lfanew) + 0x18u > headerBytes)
		return PeVerdict::kBadLfanew;
	uint32_t signature = 0;
	memcpy(&signature, headers + static_cast<size_t>(lfanew), sizeof(signature));
	if (signature != 0x00004550u) // IMAGE_NT_SIGNATURE
		return PeVerdict::kNotPe;
	const size_t fileHeader = static_cast<size_t>(lfanew) + 4u;
	uint16_t numberOfSections = 0, sizeOfOptional = 0;
	memcpy(&numberOfSections, headers + fileHeader + 2u, sizeof(numberOfSections));
	memcpy(&sizeOfOptional, headers + fileHeader + 16u, sizeof(sizeOfOptional));
	memcpy(&info.timeDateStamp, headers + fileHeader + 4u, sizeof(info.timeDateStamp));
	if (numberOfSections == 0u || numberOfSections > 96u || sizeOfOptional < 0x60u)
		return PeVerdict::kBadSections;
	const size_t optional = fileHeader + 20u;
	if (optional + sizeOfOptional > headerBytes)
		return PeVerdict::kBadOptional;
	uint16_t magic = 0;
	memcpy(&magic, headers + optional, sizeof(magic));
	if (magic != 0x010Bu) // PE32: the loader is a 32-bit image
		return PeVerdict::kBadOptional;
	memcpy(&info.sizeOfImage, headers + optional + 56u, sizeof(info.sizeOfImage));
	if (info.sizeOfImage == 0u)
		return PeVerdict::kBadOptional;
	info.numberOfSections = numberOfSections;
	const size_t table = optional + sizeOfOptional;
	const size_t tableBytes = static_cast<size_t>(numberOfSections) * 40u;
	if (table + tableBytes > headerBytes)
		return PeVerdict::kBadSections;
	const size_t nameLen = strlen(name);
	for (uint16_t i = 0; i < numberOfSections; ++i) {
		const uint8_t *entry = headers + table + static_cast<size_t>(i) * 40u;
		char sectionName[9]{};
		memcpy(sectionName, entry, 8u);
		if (strncmp(sectionName, name, nameLen) != 0 || sectionName[nameLen] != '\0')
			continue;
		uint32_t vsize = 0, vaddr = 0;
		memcpy(&vsize, entry + 8u, sizeof(vsize));
		memcpy(&vaddr, entry + 12u, sizeof(vaddr));
		if (vsize == 0u || vaddr >= info.sizeOfImage)
			return PeVerdict::kSectionRange;
		// A section may run past SizeOfImage by the rounding the linker applies to the last page; more than
		// one page means the header and the section table disagree, and the range is not trusted.
		if (vaddr + vsize > info.sizeOfImage && (vaddr + vsize - info.sizeOfImage) > 0x1000u)
			return PeVerdict::kSectionRange;
		sectionVa = vaddr;
		sectionSize = vsize;
		return PeVerdict::kOk;
	}
	return PeVerdict::kNoSection;
}

inline const char *PeVerdictName(PeVerdict v)
{
	switch (v) {
	case PeVerdict::kOk: return "ok";
	case PeVerdict::kNotMz: return "no DOS signature";
	case PeVerdict::kBadLfanew: return "e_lfanew outside the header block";
	case PeVerdict::kNotPe: return "no NT signature";
	case PeVerdict::kBadOptional: return "optional header unusable";
	case PeVerdict::kBadSections: return "section table inconsistent";
	case PeVerdict::kNoSection: return "named section absent";
	case PeVerdict::kSectionRange: return "section does not fit SizeOfImage";
	}
	return "unknown";
}

enum class SiteResult
{
	kOk,
	kWrite,   // the bytes did not go in: the page could not be made writable, or did not hold what the scan saw
	kVerify,  // the bytes went in and do not read back
};

inline const char *SiteResultName(SiteResult r)
{
	switch (r) {
	case SiteResult::kOk: return "ok";
	case SiteResult::kWrite: return "write failed";
	case SiteResult::kVerify: return "read-back mismatch";
	}
	return "unknown";
}

struct ApplyStats
{
	size_t     patched        = 0u;
	size_t     skipped        = 0u; // already held the replacement bytes
	size_t     reverted       = 0u;
	size_t     revertFailures = 0u;
	size_t     failedAt       = 0u;
	SiteResult failReason     = SiteResult::kOk;
	bool       complete       = true;

	// Every write went in, or every write was undone and the module has to say so loudly.
	bool Clean() const { return complete && revertFailures == 0u; }
};

// Applies sites one by one and undoes them if one refuses. already(i) reports a site that holds the
// replacement already; apply(i, revert) performs the write or puts the original bytes back and reports
// what happened. A failed site is reverted before the ones that went in, because the write that failed
// may have left half of the new bytes behind, and a revert that itself fails is the one state that must
// never pass unnoticed.
template <typename AlreadyFn, typename ApplyFn>
ApplyStats ApplySites(size_t count, AlreadyFn already, ApplyFn apply)
{
	ApplyStats stats{};
	for (size_t i = 0; i < count; ++i) {
		if (already(i)) {
			++stats.skipped;
			continue;
		}
		const SiteResult wrote = apply(i, false);
		if (wrote == SiteResult::kOk) {
			++stats.patched;
			continue;
		}
		stats.complete    = false;
		stats.failedAt    = i;
		stats.failReason  = wrote;
		if (apply(i, true) == SiteResult::kOk)
			++stats.reverted;
		else
			++stats.revertFailures;
		for (size_t j = i; j > 0u; --j) {
			if (already(j - 1u))
				continue;
			if (apply(j - 1u, true) == SiteResult::kOk)
				++stats.reverted;
			else
				++stats.revertFailures;
		}
		return stats;
	}
	return stats;
}

// Patches the loader's own bytes or none of them. Runs on a worker thread started from the device-ready
// callback, so a 64 KiB-window walk over the section never happens inside device creation, and repeated
// calls are no-ops.
void InstallCefHostCap();

} // namespace mc
