// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d11_device9.h"
#include "gfx/d3d11_shaders.h"
#include "core/config.h"
#include "core/debug_diag.h"
#include <cstdio>
#include <cstdlib>
#include <new>

static bool countRefs = false;
static size_t largestAllocation = 0;
static bool denyMetadata = false;
static unsigned recycled = 0;
static size_t lastSize = 0;

void *operator new(size_t n)
{
	if (countRefs && n > largestAllocation) largestAllocation = n;
	if (void *p = malloc(n)) return p;
	std::abort();
}

void *operator new(size_t n, const std::nothrow_t &) noexcept
{
	if (denyMetadata) return nullptr;
	return ::operator new(n);
}

namespace mc {
// This test textually includes d3d11_cmd_buffer.cpp, so every symbol that file touches has to be stubbed
// here; the executor's blit now reads the config (filter/mip-bias settings), and config.cpp is not linked.
Config g_cfg{};
DiagCounters &Diag() { static DiagCounters d{}; return d; }
bool ShouldLogAnomaly(std::atomic<uint32_t> &, uint32_t) { return false; }
void LogWarn(const char *, ...) {}
void LogError(const char *, ...) {}
std::atomic<bool> g_debugSessionActive{ false };
void DebugSessionRecordBlitGamma() {}
namespace gfx {
// BlitToBackbuffer calls the sharpen entry point, which lives in d3d11_shaders.cpp - a TU this test does not
// link. A stub is enough: the test never enables the sharpen path.
bool EnsureBlitSharpen(ID3D11Device *, FfpShaders &) { return false; }
void RawByteBufRecycle(uint8_t *p, size_t n) noexcept
{
	++recycled;
	lastSize = n;
	delete[] p;
}
void HbaoPass::ReleaseTargets() {}
void D3D11Executor::InvalidateReplayCache() {}
void D3D11Executor::InvalidateReplayCl() {}
void D3D11Executor::ReleaseHudLayers() {}
void D3D11Executor::ReleaseSmallOffSnaps() {}
void D11Surface9::AddRefPrivate() {}
void D11Surface9::ReleasePrivate() {}
}
}

#include "../src/gfx/d3d11_cmd_buffer.cpp"

int main()
{
	using namespace mc::gfx;
	FrameCmdBuffer cmd;
	int failures = 0;
	const auto check = [&](bool ok, const char *label) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", label); }
	};
	{
		FrameCmdBuffer ordinary;
		int callbacks = 0;
		const auto cb = [](void *p) { ++*static_cast<int *>(p); };
		for (unsigned i = 0; i < 1024; ++i) ordinary.RetainCustom(&callbacks, cb);
		countRefs = true;
		ordinary.RetainCustom(&callbacks, cb);
		countRefs = false;
		// Use the same STL allocator and alignment as the real list, including its large-block padding.
		const size_t actual = largestAllocation;
		std::vector<std::pair<void *, void *>> compact(1024);
		largestAllocation = 0;
		countRefs = true;
		compact.emplace_back(nullptr, nullptr);
		countRefs = false;
		printf("first growth bytes: actual=%zu two pointers=%zu\n", actual, largestAllocation);
		check(actual > 0 && actual == largestAllocation, "extra metadata bloats regular resource refs");
		ordinary.ReleaseRetained();
		check(callbacks == 1025, "ordinary release callbacks");
	}
	for (unsigned pass = 0; pass < 3; ++pass) {
		cmd.Reset(pass + 1);
		const size_t size = 262144u << pass;
		auto *data = new uint8_t[size];
		data[0] = 17;
		data[size - 1] = 33;
		denyMetadata = pass != 0;
		const bool emitted = EmitPooledTex2D(cmd, nullptr, nullptr, 0, 0, 0, 256, 256u << pass, 1024, 0, data, size);
		denyMetadata = false;
		check(recycled == pass && cmd.ArenaBytes() == 0, "no early release or extra texture copy");
		check(emitted && cmd.CmdBytes() == sizeof(CmdHeader) + sizeof(CmdUploadTex2D), "queued texture despite descriptor OOM");
		if (emitted && cmd.CmdBytes()) {
			auto &op = *reinterpret_cast<const CmdUploadTex2D *>(cmd.CmdData() + sizeof(CmdHeader));
			const auto *pixels = op.extData ? op.extData : cmd.ArenaPtr(op.arenaOff);
			check(pixels == data && pixels[0] == 17 && pixels[size - 1] == 33, "queued data intact");
			if (pass != 2) {
				cmd.ReleaseRetainedSlot(op.retainIdx);
				cmd.ReleaseRetainedSlot(op.retainIdx);
				check(recycled == pass + 1, "early release exactly once");
			}
		}
		cmd.ReleaseRetained();
		check(recycled == pass + 1 && lastSize == size, "discard recycles original allocation exactly once");
	}
	cmd.Reset(4);
	int ordinaryCount = 0;
	const auto ordinaryIdx = cmd.RetainCustom(&ordinaryCount, [](void *p) { ++*static_cast<int *>(p); });
	const unsigned prior = recycled;
	for (unsigned i = 0; i < 1100; ++i) {
		const size_t bytes = 64u + i;
		auto *data = new uint8_t[bytes];
		data[0] = static_cast<uint8_t>(i);
		check(EmitPooledTex2D(cmd, nullptr, nullptr, 0, 0, 0, bytes, 1, bytes, 0, data, bytes), "record across vector growth");
	}
	for (unsigned i = 0; i < 1100; i += 2) {
		const auto *hdr = reinterpret_cast<const CmdHeader *>(cmd.CmdData() + i * (sizeof(CmdHeader) + sizeof(CmdUploadTex2D)));
		const auto &op = *reinterpret_cast<const CmdUploadTex2D *>(hdr + 1);
		cmd.ReleaseRetainedSlot(op.retainIdx);
		check(lastSize == 64u + i, "size survives relocation");
	}
	cmd.ReleaseRetainedSlot(UINT32_MAX);
	check(ordinaryCount == 0, "texture indices cannot release other objects");
	cmd.ReleaseRetainedSlot(ordinaryIdx);
	check(ordinaryCount == 1, "ordinary index remains valid");
	check(recycled == prior + 550u, "only selected uploads retired");
	cmd.Reset(5);
	check(ordinaryCount == 1 && recycled == prior + 1100u && lastSize == 1163u, "reset retires remaining uploads");
	printf("pooled uploads: %d failures\n", failures);
	return failures != 0;
}
