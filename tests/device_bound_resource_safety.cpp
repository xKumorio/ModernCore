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

#include "gfx/d3d11_device9.h"
#include <cstdio>
#include <cstring>

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;

struct Fixture {
	friend void SetCmd(Fixture, Device *, FrameCmdBuffer *);
	friend void CallSyncHeld(Fixture, Device *);
};
template<auto CurCmd, auto SyncFn>
struct Access {
	friend void SetCmd(Fixture, Device *d, FrameCmdBuffer *b) { d->*CurCmd = b; }
	friend void CallSyncHeld(Fixture, Device *d) { (d->*SyncFn)(); }
};
template struct Access<&Device::m_curCmd, &Device::SyncHeldDeviceRefs>;

int g_fail = 0;
void Check(bool ok, const char *msg)
{
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", msg);
	if (!ok) ++g_fail;
}

struct ForeignVb final : public IDirect3DVertexBuffer9 {
	ULONG refs = 1;
	uint8_t sentinel[256];
	ForeignVb() { std::memset(sentinel, 0x5A, sizeof(sentinel)); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **p) override { if (p) *p = nullptr; return E_NOINTERFACE; }
	ULONG   STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG   STDMETHODCALLTYPE Release() override { return --refs; }
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, CONST void *, DWORD, DWORD) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_FAIL; }
	DWORD   STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
	DWORD   STDMETHODCALLTYPE GetPriority() override { return 0; }
	void    STDMETHODCALLTYPE PreLoad() override {}
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_VERTEXBUFFER; }
	HRESULT STDMETHODCALLTYPE Lock(UINT, UINT, void **, DWORD) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE Unlock() override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC *) override { return E_FAIL; }
};

struct ForeignIb final : public IDirect3DIndexBuffer9 {
	ULONG refs = 1;
	uint8_t sentinel[256];
	ForeignIb() { std::memset(sentinel, 0x5B, sizeof(sentinel)); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **p) override { if (p) *p = nullptr; return E_NOINTERFACE; }
	ULONG   STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG   STDMETHODCALLTYPE Release() override { return --refs; }
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, CONST void *, DWORD, DWORD) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_FAIL; }
	DWORD   STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
	DWORD   STDMETHODCALLTYPE GetPriority() override { return 0; }
	void    STDMETHODCALLTYPE PreLoad() override {}
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_INDEXBUFFER; }
	HRESULT STDMETHODCALLTYPE Lock(UINT, UINT, void **, DWORD) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE Unlock() override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC *) override { return E_FAIL; }
};

struct ForeignTex final : public IDirect3DTexture9 {
	ULONG refs = 1;
	uint8_t sentinel[256];
	ForeignTex() { std::memset(sentinel, 0x5C, sizeof(sentinel)); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **p) override { if (p) *p = nullptr; return E_NOINTERFACE; }
	ULONG   STDMETHODCALLTYPE AddRef() override { return ++refs; }
	ULONG   STDMETHODCALLTYPE Release() override { return --refs; }
	HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9 **) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, CONST void *, DWORD, DWORD) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, void *, DWORD *) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID) override { return E_FAIL; }
	DWORD   STDMETHODCALLTYPE SetPriority(DWORD) override { return 0; }
	DWORD   STDMETHODCALLTYPE GetPriority() override { return 0; }
	void    STDMETHODCALLTYPE PreLoad() override {}
	D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override { return D3DRTYPE_TEXTURE; }
	DWORD   STDMETHODCALLTYPE SetLOD(DWORD) override { return 0; }
	DWORD   STDMETHODCALLTYPE GetLOD() override { return 0; }
	DWORD   STDMETHODCALLTYPE GetLevelCount() override { return 1; }
	HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE) override { return E_FAIL; }
	D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override { return D3DTEXF_NONE; }
	void    STDMETHODCALLTYPE GenerateMipSubLevels() override {}
	HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT, D3DSURFACE_DESC *) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT, IDirect3DSurface9 **) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE LockRect(UINT, D3DLOCKED_RECT *, CONST RECT *, DWORD) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE UnlockRect(UINT) override { return E_FAIL; }
	HRESULT STDMETHODCALLTYPE AddDirtyRect(CONST RECT *) override { return E_FAIL; }
};

bool AllByte(const uint8_t *p, size_t n, uint8_t v)
{
	for (size_t i = 0; i < n; ++i)
		if (p[i] != v) return false;
	return true;
}

} // namespace

int main()
{
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1u);
	SetCmd(Fixture{}, dev, cmd);

	// 1. Foreign VB/IB must be rejected without touching foreign object memory.
	auto *ownVb = new D11VertexBuffer9(dev, nullptr, 64u, 0u, 0u, D3DPOOL_DEFAULT);
	auto *ownIb = new D11IndexBuffer9(dev, nullptr, 64u, 0u, D3DFMT_INDEX16, D3DPOOL_DEFAULT);
	ForeignVb fvb;
	ForeignIb fib;
	Check(dev->SetStreamSource(0u, &fvb, 0u, 28u) == D3DERR_INVALIDCALL, "SetStreamSource rejects foreign VB");
	Check(dev->SetIndices(&fib) == D3DERR_INVALIDCALL, "SetIndices rejects foreign IB");
	Check(AllByte(fvb.sentinel, sizeof(fvb.sentinel), 0x5Au), "foreign VB memory untouched");
	Check(AllByte(fib.sentinel, sizeof(fib.sentinel), 0x5Bu), "foreign IB memory untouched");

	// Also during StateBlock recording.
	Check(dev->BeginStateBlock() == D3D_OK, "BeginStateBlock succeeds");
	Check(dev->SetStreamSource(0u, &fvb, 0u, 28u) == D3DERR_INVALIDCALL, "recording SetStreamSource rejects foreign VB");
	Check(dev->SetIndices(&fib) == D3DERR_INVALIDCALL, "recording SetIndices rejects foreign IB");
	IDirect3DStateBlock9 *recSb = nullptr;
	Check(dev->EndStateBlock(&recSb) == D3D_OK && recSb != nullptr, "EndStateBlock succeeds");
	if (recSb) recSb->Release();
	Check(AllByte(fvb.sentinel, sizeof(fvb.sentinel), 0x5Au), "foreign VB memory untouched after recording");
	Check(AllByte(fib.sentinel, sizeof(fib.sentinel), 0x5Bu), "foreign IB memory untouched after recording");

	// 2. Foreign Texture must use public COM AddRef/Release only (never static_cast to D11Texture9).
	ForeignTex ftex;
	Check(dev->SetTexture(0u, &ftex) == D3D_OK, "SetTexture accepts foreign texture safely");
	Check(ftex.refs == 2u, "foreign texture retained via COM AddRef");
	IDirect3DStateBlock9 *sbTex = nullptr;
	Check(dev->CreateStateBlock(D3DSBT_ALL, &sbTex) == D3D_OK && sbTex != nullptr, "CreateStateBlock with foreign tex");
	Check(ftex.refs == 3u, "StateBlock holds foreign texture via COM AddRef");
	Check(dev->SetTexture(0u, nullptr) == D3D_OK, "unbind foreign texture");
	CallSyncHeld(Fixture{}, dev);
	cmd->ReleaseRetained();
	cmd->Reset(2u);
	Check(ftex.refs == 2u, "cmd release dropped foreign tex COM ref");
	if (sbTex) sbTex->Release();
	Check(ftex.refs == 1u, "StateBlock release returned foreign tex refcount to 1");
	Check(AllByte(ftex.sentinel, sizeof(ftex.sentinel), 0x5Cu), "foreign texture memory untouched");

	// 3. Bound own VB/IB survives Release + SyncHeldDeviceRefs + cmd ReleaseRetained + StateBlock capture/release.
	Check(dev->SetStreamSource(0u, ownVb, 0u, 28u) == D3D_OK, "bind own VB");
	Check(dev->SetIndices(ownIb) == D3D_OK, "bind own IB");
	Check(ownVb->Release() == 0u, "public Release on bound own VB");
	Check(ownIb->Release() == 0u, "public Release on bound own IB");
	CallSyncHeld(Fixture{}, dev);
	cmd->ReleaseRetained();
	cmd->Reset(3u);
	IDirect3DStateBlock9 *sbBuf = nullptr;
	Check(dev->CreateStateBlock(D3DSBT_ALL, &sbBuf) == D3D_OK && sbBuf != nullptr, "CreateStateBlock captures held VB/IB");
	if (sbBuf) {
		Check(sbBuf->Capture() == D3D_OK, "second Capture on StateBlock succeeds");
		Check(sbBuf->Apply() == D3D_OK, "Apply on StateBlock succeeds");
		sbBuf->Release();
	}
	Check(dev->SetStreamSource(0u, nullptr, 0u, 0u) == D3D_OK, "unbind own VB");
	Check(dev->SetIndices(nullptr) == D3D_OK, "unbind own IB");
	CallSyncHeld(Fixture{}, dev);
	cmd->ReleaseRetained();

	SetCmd(Fixture{}, dev, nullptr);
	delete cmd;
	dev->Release();
	return g_fail ? 1 : 0;
}
