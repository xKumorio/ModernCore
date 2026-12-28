// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Host test for the launcher CEF frame-cap patch: the scan, the PE header gate and the write/rollback run.
#include "core/cef_host_cap.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace mc;

static int g_fails = 0;

static void Check(bool cond, const char *what)
{
	if (!cond) {
		std::printf("FAIL %s\n", what);
		++g_fails;
	}
}

static constexpr uint64_t kMemBase = 0x10000000ull;
static constexpr size_t kMemSize = 3u * kCefCapScanChunk;
static uint8_t g_mem[kMemSize];

struct Reader
{
	size_t failAt = kMemSize; // offset that stops the walk, as a read of a torn section would

	bool operator()(uint64_t addr, uint8_t *dst, size_t len) const
	{
		const uint64_t off = addr - kMemBase;
		if (off + len > kMemSize || off + len > failAt)
			return false;
		std::memcpy(dst, g_mem + off, len);
		return true;
	}
};

static void Place(const uint8_t *bytes, size_t len, size_t off)
{
	if (off + len <= kMemSize)
		std::memcpy(g_mem + off, bytes, len);
}

static void Put32(uint8_t *at, uint32_t v) { std::memcpy(at, &v, sizeof(v)); }
static void Put16(uint8_t *at, uint16_t v) { std::memcpy(at, &v, sizeof(v)); }

// Builds a minimal PE32 header block with one section named `name`.
static void BuildHeaders(uint8_t *h, size_t cap, const char *name, uint32_t sectionVa, uint32_t sectionVSize,
                         uint32_t sizeOfImage, uint16_t numberOfSections = 1u)
{
	std::memset(h, 0, cap);
	h[0] = 'M';
	h[1] = 'Z';
	const uint32_t lfanew = 0x80u;
	Put32(h + 0x3C, lfanew);
	Put32(h + lfanew, 0x00004550u);
	const size_t fileHeader = lfanew + 4u;
	Put16(h + fileHeader + 2u, numberOfSections);
	Put16(h + fileHeader + 16u, 0xE0u);          // SizeOfOptionalHeader
	Put32(h + fileHeader + 4u, 0x6870F927u);     // TimeDateStamp
	const size_t optional = fileHeader + 20u;
	Put16(h + optional, 0x010Bu);                // PE32
	Put32(h + optional + 56u, sizeOfImage);
	const size_t table = optional + 0xE0u;
	if (!name || table + 40u > cap)
		return;
	std::memcpy(h + table, name, std::strlen(name) < 8u ? std::strlen(name) : 8u);
	Put32(h + table + 8u, sectionVSize);
	Put32(h + table + 12u, sectionVa);
}

static void TestScan()
{
	Check(CefCapPatchesUsable(), "the shipped table is well formed");
	Check(kCefCapSiteCount == 1u, "the shipped table has one site");

	{
		std::memset(g_mem, 0xCC, sizeof(g_mem));
		Place(kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom), 0x40u);
		ScanHit hit{};
		Check(FindUniquePatch(kMemBase, kMemSize, kCefCapPatches[0], Reader{}, hit) == ScanVerdict::kFound,
		      "an untouched site is found");
		Check(hit.at == kMemBase + 0x40u && !hit.alreadyPatched, "at the offset it was placed at");

		Place(kCefCapLoaderTo, sizeof(kCefCapLoaderTo), 0x40u);
		Check(FindUniquePatch(kMemBase, kMemSize, kCefCapPatches[0], Reader{}, hit) == ScanVerdict::kFound,
		      "a patched site is still found");
		Check(hit.at == kMemBase + 0x40u && hit.alreadyPatched, "and reported as already patched");
	}
	{
		std::memset(g_mem, 0xCC, sizeof(g_mem));
		Place(kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom), 0x100u);
		Place(kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom), 0x9000u);
		ScanHit hit{};
		Check(FindUniquePatch(kMemBase, kMemSize, kCefCapPatches[0], Reader{}, hit) == ScanVerdict::kAmbiguous,
		      "two sites are ambiguous");
	}
	{
		std::memset(g_mem, 0xCC, sizeof(g_mem));
		const size_t off = kCefCapScanChunk - 3u;
		Place(kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom), off);
		ScanHit hit{};
		Check(FindUniquePatch(kMemBase, kMemSize, kCefCapPatches[0], Reader{}, hit) == ScanVerdict::kFound,
		      "a site across a window boundary is found once");
		Check(hit.at == kMemBase + off, "at the boundary offset");
	}
	{
		std::memset(g_mem, 0xCC, sizeof(g_mem));
		Place(kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom), 0x200u);
		g_mem[0x200u + 1u] ^= 0xFFu; // the constant itself: 144 is what makes the site a site
		ScanHit hit{};
		Check(FindUniquePatch(kMemBase, kMemSize, kCefCapPatches[0], Reader{}, hit) == ScanVerdict::kNotFound,
		      "one wrong byte is a miss");
		Check(FindUniquePatch(kMemBase, 4u, kCefCapPatches[0], Reader{}, hit) == ScanVerdict::kNotFound,
		      "a section smaller than the pattern is a miss");
		Check(FindUniquePatch(kMemBase, kMemSize, kCefCapPatches[0], Reader{ .failAt = 0x400u }, hit) ==
		          ScanVerdict::kNotFound,
		      "a failed read is a miss, not a partial answer");
		Check(FindUniquePatch(kMemBase, kCefCapMaxScanBytes + 1u, kCefCapPatches[0], Reader{}, hit) ==
		          ScanVerdict::kNotFound,
		      "an implausible section size is not walked");
	}
	{
		std::memset(g_mem, 0xCC, sizeof(g_mem)); // the shortened pattern below must not match anything
		const CodePatch noop{ kCefCapLoaderFrom, kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom) };
		Check(!CefCapPatchUsable(noop), "an unchanged replacement is refused");
		const CodePatch tooLong{ kCefCapLoaderFrom, kCefCapLoaderTo, kCefCapMaxPatch + 1u };
		Check(!CefCapPatchUsable(tooLong), "a pattern past the walk limit is refused");
		Place(kCefCapLoaderFrom, sizeof(kCefCapLoaderFrom) - 1u, 0x200u);
		const CodePatch shortTo{ kCefCapLoaderFrom, kCefCapLoaderTo, sizeof(kCefCapLoaderFrom) - 1u };
		ScanHit hit{};
		Check(FindUniquePatch(kMemBase, kMemSize, shortTo, Reader{}, hit) == ScanVerdict::kFound,
		      "a shortened pattern is a different pattern, not a refusal");
	}
}

static void TestPeHeaders()
{
	uint8_t h[0x1000];
	uint32_t va = 0u, vsize = 0u;

	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kOk, "a sane header is accepted");
		Check(va == 0x1000u && vsize == 0x4000u, "the section range comes from the table");
		Check(info.sizeOfImage == 0x6000u && info.numberOfSections == 1u, "SizeOfImage and the count are reported");
		Check(info.timeDateStamp == 0x6870F927u, "the build stamp is reported for mismatch reports");
		Check(ReadPeSection(h, sizeof(h), ".data", va, vsize, info) == PeVerdict::kNoSection, "a missing section");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u);
		h[0] = 'X';
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kNotMz, "no DOS signature");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u);
		Put32(h + 0x3C, 0x8000u);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kBadLfanew,
		      "an e_lfanew past the block is refused");
		Check(ReadPeSection(h, 0x40u, ".text", va, vsize, info) == PeVerdict::kBadLfanew, "a short block is refused");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u);
		Put32(h + 0x80, 0x00004551u);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kNotPe, "no NT signature");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u);
		Put16(h + 0x80u + 4u + 20u, 0x020Bu);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kBadOptional,
		      "a PE32+ image is not a launcher child");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0u);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kBadOptional,
		      "a zero SizeOfImage is refused");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u, 0u);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kBadSections,
		      "a zero section count is refused");
		const uint16_t many = 200u;
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u, many);
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kBadSections,
		      "an implausible section count is refused");
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x4000u, 0x6000u, 8u);
		Check(ReadPeSection(h, 0x180u, ".text", va, vsize, info) == PeVerdict::kBadSections,
		      "a section table past the block is refused");
	}
	{
		BuildHeaders(h, sizeof(h), ".text", 0x1000u, 0x40000u, 0x6000u);
		PeImageInfo info{};
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kSectionRange,
		      "a section far past SizeOfImage is refused");
		BuildHeaders(h, sizeof(h), ".text", 0x6000u, 0x1000u, 0x6000u);
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kSectionRange,
		      "a section starting past SizeOfImage is refused");
		// The linker rounds the last section to a page, so a page of overrun is still the same image.
		BuildHeaders(h, sizeof(h), ".text", 0x5000u, 0x1800u, 0x6000u);
		Check(ReadPeSection(h, sizeof(h), ".text", va, vsize, info) == PeVerdict::kOk,
		      "one page of overrun is accepted");
	}
}

// Stands in for the Win32 write path: records the order of writes and reverts and can fail any of them.
struct FakeWriter
{
	SiteResult writeFails[4]  = { SiteResult::kOk, SiteResult::kOk, SiteResult::kOk, SiteResult::kOk };
	SiteResult revertFails[4] = { SiteResult::kOk, SiteResult::kOk, SiteResult::kOk, SiteResult::kOk };
	bool       already[4]     = { false, false, false, false };
	bool       patched[4]     = { false, false, false, false };
	char       order[16]      = {};
	size_t     orderLen       = 0u;

	void Record(char kind, size_t i)
	{
		if (orderLen + 2u < sizeof(order)) {
			order[orderLen++] = kind;
			order[orderLen++] = static_cast<char>('0' + i);
			order[orderLen] = '\0';
		}
	}

	bool IsAlready(size_t i) const { return already[i]; }

	SiteResult Apply(size_t i, bool revert)
	{
		Record(revert ? 'R' : 'W', i);
		if (revert) {
			if (revertFails[i] != SiteResult::kOk)
				return revertFails[i];
			patched[i] = false;
			return SiteResult::kOk;
		}
		if (writeFails[i] != SiteResult::kOk)
			return writeFails[i];
		patched[i] = true;
		return SiteResult::kOk;
	}
};

static void TestApply()
{
	{
		FakeWriter w;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(s.complete && s.Clean() && s.patched == 4u && s.reverted == 0u, "a clean run writes every site");
	}
	{
		// A second device-ready after a patched run finds everything in place and writes nothing.
		FakeWriter w;
		for (bool &a : w.already)
			a = true;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(s.complete && s.Clean() && s.patched == 0u && s.skipped == 4u && w.orderLen == 0u,
		      "an already patched run touches nothing");
	}
	{
		FakeWriter w;
		w.writeFails[0] = SiteResult::kWrite;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(!s.complete && s.failedAt == 0u && s.failReason == SiteResult::kWrite, "the first site can fail");
		Check(s.reverted == 1u && s.revertFailures == 0u && std::strcmp(w.order, "W0R0") == 0,
		      "the site that failed is reverted even though nothing else was written");
	}
	{
		// The failure may have left half of the new bytes behind, so the failing site is undone first and
		// the ones that went in follow in reverse order.
		FakeWriter w;
		w.writeFails[2] = SiteResult::kVerify;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(!s.complete && s.failedAt == 2u && s.failReason == SiteResult::kVerify, "a later site can fail");
		Check(s.patched == 2u && s.reverted == 3u && s.revertFailures == 0u, "all three touched sites are undone");
		Check(std::strcmp(w.order, "W0W1W2R2R1R0") == 0, "reverts run from the failing site backwards");
	}
	{
		FakeWriter w;
		w.already[1] = true;
		w.writeFails[2] = SiteResult::kWrite;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(!s.complete && s.skipped == 1u && std::strcmp(w.order, "W0W2R2R0") == 0,
		      "a site that was already patched is never reverted");
	}
	{
		FakeWriter w;
		w.writeFails[3] = SiteResult::kWrite;
		w.revertFails[3] = SiteResult::kVerify;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(!s.complete && s.revertFailures == 1u && s.reverted == 3u, "a failed rollback is counted, not hidden");
		Check(!s.Clean(), "a run with a failed rollback is never reported clean");
	}
	{
		FakeWriter w;
		w.writeFails[1] = SiteResult::kWrite;
		w.revertFails[0] = SiteResult::kVerify;
		w.revertFails[1] = SiteResult::kVerify;
		const ApplyStats s = ApplySites(4u, [&](size_t i) { return w.IsAlready(i); }, [&](size_t i, bool r) { return w.Apply(i, r); });
		Check(s.revertFailures == 2u && s.reverted == 0u && !s.Clean(), "several failed reverts are all counted");
	}
}

int main()
{
	TestScan();
	TestPeHeaders();
	TestApply();

	if (g_fails == 0)
		std::printf("cef_host_cap: all checks passed\n");
	return g_fails == 0 ? 0 : 1;
}
