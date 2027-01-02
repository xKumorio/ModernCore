// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

namespace mc::gfx {

// Lock-free per-entry taint table for D3D9 detour hooks (Present / Reset / EndScene).
// Once a capture/overlay DLL (Bandicam, OBS, Discord, RTSS, Steam, etc.) has been seen on a D3D9
// entry, any game plugin (SAMPFUNCS, MoonLoader) that later hooks on top of that entry still chains
// through its saved trampoline into the capture DLL. Remembering the taint while the capture DLL
// remains loaded keeps ModernCore routing to native D3D11/DXGI instead of crashing/deadlocking
// inside the capture hook (#533).
struct CaptureDetourTaint {
	static constexpr size_t kMaxSlots = 8u;

	struct Slot {
		std::atomic<uintptr_t> entryAddr{ 0u };
		std::atomic<uintptr_t> captureMod{ 0u };
	};

	Slot slots[kMaxSlots]{};

	void Record(uintptr_t entryAddr, uintptr_t captureMod) noexcept
	{
		if (!entryAddr || !captureMod) return;
		for (auto &s : slots) {
			uintptr_t cur = s.entryAddr.load(std::memory_order_acquire);
			if (cur == entryAddr) {
				s.captureMod.store(captureMod, std::memory_order_release);
				return;
			}
			if (cur == 0u && s.entryAddr.compare_exchange_strong(cur, entryAddr, std::memory_order_acq_rel, std::memory_order_acquire)) {
				s.captureMod.store(captureMod, std::memory_order_release);
				return;
			}
		}
	}

	uintptr_t Find(uintptr_t entryAddr) const noexcept
	{
		if (!entryAddr) return 0u;
		for (const auto &s : slots) {
			if (s.entryAddr.load(std::memory_order_acquire) == entryAddr)
				return s.captureMod.load(std::memory_order_acquire);
		}
		return 0u;
	}

	void ClearModule(uintptr_t captureMod) noexcept
	{
		if (!captureMod) return;
		for (auto &s : slots) {
			if (s.captureMod.load(std::memory_order_acquire) == captureMod) {
				s.captureMod.store(0u, std::memory_order_relaxed);
				s.entryAddr.store(0u, std::memory_order_release);
			}
		}
	}

	void ClearAll() noexcept
	{
		for (auto &s : slots) {
			s.captureMod.store(0u, std::memory_order_relaxed);
			s.entryAddr.store(0u, std::memory_order_release);
		}
	}
};

} // namespace mc::gfx
