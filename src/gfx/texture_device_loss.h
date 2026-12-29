// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <atomic>
#include <d3d9.h>
#include <d3d11.h>

namespace mc::gfx {

inline bool IsTextureDeviceLoss(HRESULT hr)
{
	return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
	       hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

inline HRESULT TextureCreateError(HRESULT hr)
{
	return IsTextureDeviceLoss(hr) ? D3DERR_DEVICELOST : D3DERR_OUTOFVIDEOMEMORY;
}

// Real D3D9 keeps D3DPOOL_MANAGED / D3DPOOL_SYSTEMMEM / D3DPOOL_SCRATCH textures backed in system
// memory so CreateTexture() succeeds while the device is lost (TDR) and materializes them on Reset().
// Returning D3DERR_DEVICELOST for D3DPOOL_MANAGED traps RenderWare/Amazing TXD loaders in a retry
// loop instead of letting the frame reach Present()/Reset() (#530824).
constexpr bool CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL pool, DWORD usage, bool hasSharedHandle) noexcept
{
	return !hasSharedHandle && pool != D3DPOOL_DEFAULT &&
	       (usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL)) == 0u;
}

class TextureDeviceLoss {
public:
	HRESULT Reason() const { return m_reason.load(std::memory_order_acquire); }
	void Reset() { m_reason.store(S_OK, std::memory_order_release); }

	template<typename Device>
	bool Observe(Device *dev, HRESULT hr)
	{
		if (!IsTextureDeviceLoss(hr)) return false;
		// A MUX transition can invalidate DXGI objects while the device itself is still usable.
		const HRESULT reason = dev->GetDeviceRemovedReason();
		HRESULT expected = S_OK;
		if (FAILED(reason)) m_reason.compare_exchange_strong(expected, reason, std::memory_order_release);
		return true;
	}

	template<typename Device, typename StripOptionalFlags>
	HRESULT Create(Device *dev, D3D11_TEXTURE2D_DESC &td, ID3D11Texture2D *&tex, bool canRetry, StripOptionalFlags strip)
	{
		if (FAILED(Reason())) return DXGI_ERROR_DEVICE_REMOVED;
		HRESULT hr = dev->CreateTexture2D(&td, nullptr, &tex);
		if ((FAILED(hr) || !tex) && !Observe(dev, hr) && canRetry) {
			strip();
			hr = dev->CreateTexture2D(&td, nullptr, &tex);
			if (FAILED(hr)) Observe(dev, hr);
		}
		return hr;
	}

private:
	std::atomic<HRESULT> m_reason{S_OK}; // [Atomic: Resource creation -> RenderThread]
};

} // namespace mc::gfx
