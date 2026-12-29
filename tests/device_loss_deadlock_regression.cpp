// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")

#include "core/patch.h"
#include "gfx/live_res_snapshot.h"
#include <cstdio>
#include <cstring>
#include <unordered_set>
#include <windows.h>

namespace {

int g_failures = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		std::printf("FAIL: %s\n", msg);
		++g_failures;
	}
}

void RaiseCxxOomUnderLock(void *)
{
	RaiseException(0xE06D7363u, 0u, 0u, nullptr);
}

void TestSrwLockReleasedOnOomException()
{
	SRWLOCK lock = SRWLOCK_INIT;
	bool caught = false;
	__try {
		mc::gfx::RunSrwExclusiveSehSafe(&lock, &RaiseCxxOomUnderLock, nullptr);
	} __except (GetExceptionCode() == 0xE06D7363u ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		caught = true;
	}
	Check(caught, "0xE06D7363 exception propagated out of RunSrwExclusiveSehSafe");
	const BOOLEAN reacquired = TryAcquireSRWLockExclusive(&lock);
	Check(reacquired != FALSE, "SRWLOCK must be released by __finally after 0xE06D7363 (#375351)");
	if (reacquired) ReleaseSRWLockExclusive(&lock);
}

struct FakeRes {
	int refs = 1;
	void AddRefPrivate() { ++refs; }
	void ReleasePrivate() { --refs; }
};

void TestLivePtrArrayAndRebuildPolicy()
{
	FakeRes a{}, b{}, c{};
	std::unordered_set<FakeRes *> set{ &a, &b, &c };
	mc::gfx::LivePtrArray<FakeRes> arr;
	arr.SnapshotFrom(set, true);
	Check(set.empty() && arr.size() == 3u && a.refs == 2 && b.refs == 2 && c.refs == 2,
	      "LivePtrArray snapshots pointers with AddRefPrivate and optional clear");
	arr.ReleaseAll();
	Check(arr.empty() && a.refs == 1 && b.refs == 1 && c.refs == 1,
	      "LivePtrArray ReleaseAll restores refcounts and frees buffer");

	Check(!mc::gfx::ShouldAbortDeviceLossRebuild(S_OK, 0u), "healthy rebuild continues");
	Check(!mc::gfx::ShouldAbortDeviceLossRebuild(S_OK, 7u), "below OOM streak limit continues");
	Check(mc::gfx::ShouldAbortDeviceLossRebuild(S_OK, 8u), "8 consecutive OOM fails aborts rebuild");
	Check(mc::gfx::ShouldAbortDeviceLossRebuild(DXGI_ERROR_DEVICE_REMOVED, 1u), "DEVICE_REMOVED aborts rebuild immediately");
	Check(mc::gfx::ShouldAbortDeviceLossRebuild(static_cast<HRESULT>(0x887A0020u), 1u), "0x887A0020 aborts rebuild immediately");

	Check(mc::gfx::IsFseDeviceLossSource("YieldFSE"), "YieldFSE recognized as FSE TDR source");
	Check(mc::gfx::IsFseDeviceLossSource("EnterFSE"), "EnterFSE recognized as FSE TDR source");
	Check(mc::gfx::IsFseDeviceLossSource("ExitFSE"), "ExitFSE recognized as FSE TDR source");
	Check(mc::gfx::IsFseDeviceLossSource("VsyncExitFSE"), "VsyncExitFSE recognized as FSE TDR source");
	Check(!mc::gfx::IsFseDeviceLossSource("CreateTexture"), "CreateTexture is not an FSE TDR source");
}

struct FakeVbCom {
	void *vtable;
	int   releases;
};

ULONG __stdcall FakeVbRelease(FakeVbCom *self)
{
	++self->releases;
	return 0u;
}

struct FakeDynNode {
	uint32_t size;
	uint32_t used;
	FakeVbCom *vb;
};

int g_lateThirdPartyReleases = 0;

void __cdecl FakeLateReleaseHookBody(FakeVbCom *vb)
{
	++g_lateThirdPartyReleases;
	if (vb && vb->vtable) {
		auto **vt = static_cast<void **>(vb->vtable);
		reinterpret_cast<ULONG(__stdcall *)(FakeVbCom *)>(vt[2])(vb);
	}
}

// Simulates Arizona's late E8 CALL hook at 0x007F5A39 receiving eax = [esi+8].
__declspec(naked) void FakeLateCallAt7F5A39()
{
	__asm {
		push eax
		call FakeLateReleaseHookBody
		add  esp, 4
		ret
	}
}

void TestRwDynVbNullGuard()
{
	// Synthetic function mimicking RwD3D9DynamicVertexBufferCreate (0x007F5A32..0x007F5A64):
	//   [+00] 56 8B 74 24 08                   push esi; mov esi, [esp+8]
	//   [+05] 85 F6 74 2E 8B 46 08             exact 7 bytes at 0x007F5A32..0x007F5A38
	//   [+0C] 50 8B 08 FF 51 08                exact 6 bytes at 0x007F5A39..0x007F5A3E (must remain untouched!)
	//   [+12] C7 46 08 00 00 00 00             mov dword ptr [esi+8], 0 (0x007F5A3F)
	//   [+19] B8 01 00 00 00 5E C3             mov eax, 1; pop esi; ret
	//   [+20..+36] 90 * 23                     padding so je +0x2E lands at +0x37
	//   [+37] B8 02 00 00 00 5E C3             mov eax, 2; pop esi; ret (0x007F5A64 alloc_new path)
	auto *buf = reinterpret_cast<uint8_t *>(
		VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	Check(buf != nullptr, "VirtualAlloc synthetic RwDynVb");
	if (!buf) return;
	memset(buf, 0x90, 128);
	static constexpr uint8_t kHead[32] = {
		0x56u, 0x8Bu, 0x74u, 0x24u, 0x08u,
		0x85u, 0xF6u, 0x74u, 0x2Eu, 0x8Bu, 0x46u, 0x08u,
		0x50u, 0x8Bu, 0x08u, 0xFFu, 0x51u, 0x08u,
		0xC7u, 0x46u, 0x08u, 0x00u, 0x00u, 0x00u, 0x00u,
		0xB8u, 0x01u, 0x00u, 0x00u, 0x00u, 0x5Eu, 0xC3u
	};
	static constexpr uint8_t kAllocTail[7] = {
		0xB8u, 0x02u, 0x00u, 0x00u, 0x00u, 0x5Eu, 0xC3u
	};
	memcpy(buf, kHead, sizeof(kHead));
	memcpy(buf + 0x37, kAllocTail, sizeof(kAllocTail));
	FlushInstructionCache(GetCurrentProcess(), buf, 128);

	Check(mc::InstallRwDynVbNullGuardAt(reinterpret_cast<uintptr_t>(buf + 5)),
	      "InstallRwDynVbNullGuardAt succeeds on exact 0x007F5A32 bytes");
	// Verify 0x007F5A39..0x007F5A3E (buf+0x0C..0x11) was NOT touched by our patch!
	static constexpr uint8_t kUntouched39[6] = { 0x50u, 0x8Bu, 0x08u, 0xFFu, 0x51u, 0x08u };
	Check(memcmp(buf + 0x0C, kUntouched39, sizeof(kUntouched39)) == 0,
	      "0x007F5A39..0x007F5A3E left completely untouched for late third-party hooks");

	using RunNodeFn = int(__cdecl *)(FakeDynNode *);
	auto fn = reinterpret_cast<RunNodeFn>(buf);

	// 1. NULL esi must branch to alloc_new (0x007F5A64).
	Check(fn(nullptr) == 2, "NULL node takes alloc_new path cleanly");

	// 2. NULL vb (TDR/OOM state) must NOT crash and must skip Release().
	FakeDynNode nullNode{ 64u, 0u, nullptr };
	Check(fn(&nullNode) == 1 && nullNode.vb == nullptr, "NULL vb node handled cleanly without AV");

	// 3. Non-null vb with NULL vtable pointer must also skip Release() cleanly.
	FakeVbCom nullVtblCom{ nullptr, 0 };
	FakeDynNode nullVtblNode{ 64u, 0u, &nullVtblCom };
	Check(fn(&nullVtblNode) == 1 && nullVtblNode.vb == nullptr, "NULL vtable vb node handled cleanly without AV");

	// 4. Live vb must invoke COM Release() (vtable+8) via untouched 0x007F5A39 and clear vb.
	void *vtbl[3] = { nullptr, nullptr, reinterpret_cast<void *>(&FakeVbRelease) };
	FakeVbCom com{ vtbl, 0 };
	FakeDynNode liveNode{ 64u, 0u, &com };
	Check(fn(&liveNode) == 1 && com.releases == 1 && liveNode.vb == nullptr,
	      "live vb node still invokes Release() and clears vb");

	// 5. Simulate Arizona (vorbisfile.dll) late-patching E8 <rel32> 90 at 0x007F5A39 (buf+0x0C) AFTER us!
	g_lateThirdPartyReleases = 0;
	const int32_t lateRel = static_cast<int32_t>(
		reinterpret_cast<uintptr_t>(&FakeLateCallAt7F5A39) - (reinterpret_cast<uintptr_t>(buf + 0x0C) + 5u));
	buf[0x0C] = 0xE8u;
	memcpy(buf + 0x0D, &lateRel, 4);
	buf[0x11] = 0x90u;
	FlushInstructionCache(GetCurrentProcess(), buf + 0x0C, 6);

	FakeDynNode nullAfterLate{ 64u, 0u, nullptr };
	Check(fn(&nullAfterLate) == 1 && g_lateThirdPartyReleases == 0,
	      "NULL vb skips late 0x007F5A39 hook cleanly without clobbered JMP");

	FakeVbCom com2{ vtbl, 0 };
	FakeDynNode liveAfterLate{ 64u, 0u, &com2 };
	Check(fn(&liveAfterLate) == 1 && g_lateThirdPartyReleases == 1 && com2.releases == 1 && liveAfterLate.vb == nullptr,
	      "live vb coexists cleanly with late E8 hook at 0x007F5A39");

	VirtualFree(buf, 0, MEM_RELEASE);
}

} // namespace

int main()
{
	TestSrwLockReleasedOnOomException();
	TestLivePtrArrayAndRebuildPolicy();
	TestRwDynVbNullGuard();
	if (g_failures == 0)
		std::puts("PASS: device_loss_deadlock_regression");
	return g_failures ? 1 : 0;
}
