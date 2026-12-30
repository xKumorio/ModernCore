// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include "d3d11_device9.h"

namespace mc::gfx {

inline void SetStateBit256(uint64_t mask[4], uint32_t idx)
{
	if (idx < 256u)
		mask[idx >> 6] |= (1ull << (idx & 63u));
}

inline bool HasStateBit256(const uint64_t mask[4], uint32_t idx)
{
	return (idx < 256u) && ((mask[idx >> 6] & (1ull << (idx & 63u))) != 0);
}

inline void AddRefTexPrivate(IDirect3DBaseTexture9 *tex)
{
	if (!tex) return;
	if (auto *t = AsOwnTexture9(tex))          t->AddRefPrivate();
	else if (auto *c = AsOwnCubeTexture9(tex)) c->AddRefPrivate();
	else                                       tex->AddRef();
}

inline void ReleaseTexPrivate(IDirect3DBaseTexture9 *tex)
{
	if (!tex) return;
	if (auto *t = AsOwnTexture9(tex))          t->ReleasePrivate();
	else if (auto *c = AsOwnCubeTexture9(tex)) c->ReleasePrivate();
	else                                       tex->Release();
}

class D11StateBlock9 final : public IDirect3DStateBlock9 {
public:
	explicit D11StateBlock9(ProxyD3D11Device9 *dev);
	~D11StateBlock9();
	D11StateBlock9 *Publish();

	ProxyD3D11Device9::StateSnapshot &Snap() { return m_snap; }
	void InitStandardMask(D3DSTATEBLOCKTYPE type);

	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override;
	ULONG   STDMETHODCALLTYPE AddRef() override;
	ULONG   STDMETHODCALLTYPE Release() override;
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **pp) override;
	HRESULT STDMETHODCALLTYPE Capture() override;
	HRESULT STDMETHODCALLTYPE Apply() override;

private:
	void ReleaseRefs();

	volatile LONG                    m_ref = 1;
	ProxyD3D11Device9               *m_dev;
	bool                             m_published = false;
	ProxyD3D11Device9::StateSnapshot m_snap{};
};

} // namespace mc::gfx
