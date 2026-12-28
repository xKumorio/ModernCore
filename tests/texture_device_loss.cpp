// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/texture_device_loss.h"
#include <cstdio>

namespace {
using namespace mc::gfx;

struct Device {
	HRESULT first, next, reason;
	unsigned calls = 0, queries = 0;
	HRESULT CreateTexture2D(const D3D11_TEXTURE2D_DESC *, const void *, ID3D11Texture2D **out)
	{
		const HRESULT hr = (calls++ == 0) ? first : next;
		if (SUCCEEDED(hr)) *out = reinterpret_cast<ID3D11Texture2D *>(this);
		return hr;
	}
	HRESULT GetDeviceRemovedReason() { ++queries; return reason; }
};

HRESULT Allocate(TextureDeviceLoss &loss, Device &dev, unsigned &fallbacks, bool canRetry = true)
{
	D3D11_TEXTURE2D_DESC td{};
	td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *tex = nullptr;
	const HRESULT hr = loss.Create(&dev, td, tex, canRetry, [&]() {
		++fallbacks;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	});
	return FAILED(hr) || !tex ? TextureCreateError(hr) : D3D_OK;
}

bool Terminal(HRESULT hr)
{
	TextureDeviceLoss loss;
	Device dev{hr, hr, DXGI_ERROR_DEVICE_HUNG};
	unsigned retries = 0;
	bool ok = true;
	for (unsigned i = 0; i < 15; ++i)
		ok &= Allocate(loss, dev, retries) == D3DERR_DEVICELOST;
	return ok && dev.calls == 1 && dev.queries == 1 && retries == 0 && loss.Reason() == dev.reason;
}

bool Transient()
{
	TextureDeviceLoss loss;
	Device mux{DXGI_ERROR_DEVICE_REMOVED, S_OK, S_OK};
	unsigned retries = 0;
	return Allocate(loss, mux, retries) == D3DERR_DEVICELOST && mux.calls == 1 && loss.Reason() == S_OK &&
	       Allocate(loss, mux, retries) == D3D_OK && mux.queries == 1 && retries == 0;
}

bool RecoveryBoundary()
{
	TextureDeviceLoss oldDevice, newDevice;
	Device view{S_OK, S_OK, DXGI_ERROR_DEVICE_HUNG}, replacement{S_OK, S_OK, S_OK};
	unsigned retries = 0;
	if (!oldDevice.Observe(&view, DXGI_ERROR_DEVICE_REMOVED)) return false;
	view.reason = DXGI_ERROR_DEVICE_RESET;
	oldDevice.Observe(&view, DXGI_ERROR_DEVICE_RESET);
	return oldDevice.Reason() == DXGI_ERROR_DEVICE_HUNG && Allocate(oldDevice, view, retries) == D3DERR_DEVICELOST &&
	       view.calls == 0 && Allocate(newDevice, replacement, retries) == D3D_OK && replacement.calls == 1 &&
	       retries == 0 && replacement.queries == 0;
}

bool Fallback()
{
	TextureDeviceLoss loss;
	Device format{E_INVALIDARG, S_OK, S_OK}, oom{E_OUTOFMEMORY, E_OUTOFMEMORY, S_OK};
	Device rt{E_OUTOFMEMORY, S_OK, S_OK}, removed{E_INVALIDARG, DXGI_ERROR_DEVICE_RESET, DXGI_ERROR_DEVICE_RESET};
	unsigned retries = 0;
	return Allocate(loss, format, retries) == D3D_OK && format.queries == 0 && retries == 1 &&
	       Allocate(loss, oom, retries) == D3DERR_OUTOFVIDEOMEMORY && oom.queries == 0 && retries == 2 &&
	       Allocate(loss, rt, retries, false) == D3DERR_OUTOFVIDEOMEMORY && rt.calls == 1 && retries == 2 &&
	       Allocate(loss, removed, retries) == D3DERR_DEVICELOST && retries == 3 && removed.queries == 1 &&
	       loss.Reason() == DXGI_ERROR_DEVICE_RESET;
}
bool CpuFallbackPolicy()
{
	return CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_MANAGED, 0u, false) &&
	       CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_SYSTEMMEM, 0u, false) &&
	       CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_SCRATCH, 0u, false) &&
	       CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_MANAGED, D3DUSAGE_AUTOGENMIPMAP, false) &&
	       !CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_DEFAULT, 0u, false) &&
	       !CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_DEFAULT, D3DUSAGE_DYNAMIC, false) &&
	       !CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_MANAGED, D3DUSAGE_RENDERTARGET, false) &&
	       !CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_MANAGED, D3DUSAGE_DEPTHSTENCIL, false) &&
	       !CanCreateCpuBackedTextureOnDeviceLoss(D3DPOOL_MANAGED, 0u, true);
}
}

int main()
{
	const bool lost = Terminal(DXGI_ERROR_DEVICE_REMOVED) && Terminal(DXGI_ERROR_DEVICE_HUNG) &&
	                  Terminal(DXGI_ERROR_DEVICE_RESET) && Terminal(DXGI_ERROR_DRIVER_INTERNAL_ERROR);
	const bool mux = Transient(), fallback = Fallback(), recovery = RecoveryBoundary(), cpu = CpuFallbackPolicy();
	std::printf("Texture device loss: stop=%d MUX=%d fallback=%d recovery=%d cpu=%d\n", lost, mux, fallback, recovery, cpu);
	return lost && mux && fallback && recovery && cpu ? 0 : 1;
}
