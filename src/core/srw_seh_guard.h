// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <windows.h>
#include <type_traits>

namespace mc {

// Under /EHs-c-, C++ destructors do not run when std::bad_alloc (0xE06D7363) or an SEH fault unwinds
// to D3D11Presenter::ThreadEntry's __except handler (#499079). Running cross-thread SRWLOCK critical
// sections through a leaf __try/__finally helper guarantees locks are never orphaned on RenderThread crash.
namespace detail {

inline void RunSrwExclusiveSeh(SRWLOCK *lock, void (*cb)(void *), void *user)
{
	AcquireSRWLockExclusive(lock);
	__try {
		cb(user);
	} __finally {
		ReleaseSRWLockExclusive(lock);
	}
}

inline void RunSrwSharedSeh(SRWLOCK *lock, void (*cb)(void *), void *user)
{
	AcquireSRWLockShared(lock);
	__try {
		cb(user);
	} __finally {
		ReleaseSRWLockShared(lock);
	}
}

inline void RunWithFinallySeh(void (*body)(void *), void *bodyUser, void (*cleanup)(void *), void *cleanupUser)
{
	__try {
		body(bodyUser);
	} __finally {
		cleanup(cleanupUser);
	}
}

} // namespace detail

template <class Fn>
inline void WithSrwExclusiveSeh(SRWLOCK *lock, Fn &&fn)
{
	using F = std::remove_reference_t<Fn>;
	auto invoke = [](void *u) { (*static_cast<F *>(u))(); };
	detail::RunSrwExclusiveSeh(lock, invoke, &fn);
}

template <class Fn>
inline void WithSrwSharedSeh(SRWLOCK *lock, Fn &&fn)
{
	using F = std::remove_reference_t<Fn>;
	auto invoke = [](void *u) { (*static_cast<F *>(u))(); };
	detail::RunSrwSharedSeh(lock, invoke, &fn);
}

template <class BodyFn, class CleanupFn>
inline void WithSehFinally(BodyFn &&body, CleanupFn &&cleanup)
{
	using B = std::remove_reference_t<BodyFn>;
	using C = std::remove_reference_t<CleanupFn>;
	auto runBody = [](void *u) { (*static_cast<B *>(u))(); };
	auto runClean = [](void *u) { (*static_cast<C *>(u))(); };
	detail::RunWithFinallySeh(runBody, &body, runClean, &cleanup);
}

} // namespace mc
