// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/srw_seh_guard.h"
#include <cstdio>

namespace {

constexpr DWORD kCxxExceptionCode = 0xE06D7363u;

void RaiseOomInsideExclusive(SRWLOCK *lock)
{
	mc::WithSrwExclusiveSeh(lock, [] {
		RaiseException(kCxxExceptionCode, 0, 0, nullptr);
	});
}

void RaiseOomInsideShared(SRWLOCK *lock)
{
	mc::WithSrwSharedSeh(lock, [] {
		RaiseException(kCxxExceptionCode, 0, 0, nullptr);
	});
}

void RaiseOomInsideFinally(bool *cleaned)
{
	mc::WithSehFinally(
		[] { RaiseException(kCxxExceptionCode, 0, 0, nullptr); },
		[&] { *cleaned = true; });
}

DWORD CatchOom(void (*fn)(void *), void *user)
{
	__try {
		fn(user);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		return GetExceptionCode();
	}
	return 0u;
}

} // namespace

int main()
{
	SRWLOCK lock = SRWLOCK_INIT;
	// 1. Exclusive lock held across a 0xE06D7363 exception must still unwind and remain acquirable (#499079).
	const DWORD ex1 = CatchOom([](void *u) { RaiseOomInsideExclusive(static_cast<SRWLOCK *>(u)); }, &lock);
	const bool acq1 = (TryAcquireSRWLockExclusive(&lock) != 0);
	if (acq1) ReleaseSRWLockExclusive(&lock);

	// 2. Shared lock held across a 0xE06D7363 exception must also unwind so exclusive writers never deadlock.
	const DWORD ex2 = CatchOom([](void *u) { RaiseOomInsideShared(static_cast<SRWLOCK *>(u)); }, &lock);
	const bool acq2 = (TryAcquireSRWLockExclusive(&lock) != 0);
	if (acq2) ReleaseSRWLockExclusive(&lock);

	// 3. WithSehFinally cleanup must run on 0xE06D7363 even under /EHs-c-.
	bool cleaned = false;
	const DWORD ex3 = CatchOom([](void *u) { RaiseOomInsideFinally(static_cast<bool *>(u)); }, &cleaned);

	// 4. Normal return path must also release the lock and run cleanup.
	bool normalClean = false;
	mc::WithSrwExclusiveSeh(&lock, [] {});
	const bool acq4 = (TryAcquireSRWLockExclusive(&lock) != 0);
	if (acq4) ReleaseSRWLockExclusive(&lock);
	mc::WithSehFinally([] {}, [&] { normalClean = true; });

	std::printf("srw_seh_unwind: ex1=0x%08lX acq1=%d ex2=0x%08lX acq2=%d ex3=0x%08lX clean=%d acq4=%d norm=%d\n",
	            static_cast<unsigned long>(ex1), acq1 ? 1 : 0,
	            static_cast<unsigned long>(ex2), acq2 ? 1 : 0,
	            static_cast<unsigned long>(ex3), cleaned ? 1 : 0,
	            acq4 ? 1 : 0, normalClean ? 1 : 0);
	return (ex1 == kCxxExceptionCode && acq1 && ex2 == kCxxExceptionCode && acq2 &&
	        ex3 == kCxxExceptionCode && cleaned && acq4 && normalClean) ? 0 : 1;
}
