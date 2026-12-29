// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "../core/gpu_memory_log.h"

#include <d3d11.h>
#include <dxgi1_4.h>

namespace mc::gfx {

// Zeros when the system has no IDXGIAdapter3 (before Windows 10) or the driver refuses.
inline GpuMemoryMb QueryGpuMemory(ID3D11Device *device)
{
	GpuMemoryMb mb{};
	IDXGIDevice *dxgi = nullptr;
	if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || !dxgi) return mb;
	IDXGIAdapter *adapter = nullptr;
	if (SUCCEEDED(dxgi->GetAdapter(&adapter)) && adapter) {
		IDXGIAdapter3 *a3 = nullptr;
		if (SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&a3))) && a3) {
			DXGI_QUERY_VIDEO_MEMORY_INFO info{};
			if (SUCCEEDED(a3->QueryVideoMemoryInfo(0u, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
				mb.localUsed   = static_cast<uint32_t>(info.CurrentUsage >> 20);
				mb.localBudget = static_cast<uint32_t>(info.Budget >> 20);
			}
			info = {};
			if (SUCCEEDED(a3->QueryVideoMemoryInfo(0u, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &info))) {
				mb.sharedUsed   = static_cast<uint32_t>(info.CurrentUsage >> 20);
				mb.sharedBudget = static_cast<uint32_t>(info.Budget >> 20);
			}
			a3->Release();
		}
		adapter->Release();
	}
	dxgi->Release();
	return mb;
}

} // namespace mc::gfx
