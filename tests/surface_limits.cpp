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

#include "core/debug_diag.h"
#include "gfx/d3d11_device9.h"
#include "gfx/d3d9_dim_limit.h"
#include <cstdio>

// End-to-end cover for the limits that the pure helpers already pin:
//   * d3d9_dim_limit.h  - IsOversizeDim gates every Create* entry point (#392, 16384 after the maintainer's follow-up)
//   * d3d9_buffer_size.h - AlignUp16Fits refuses a length that would wrap the 16-byte rounding (#394)
//   * d3d9_slice_math.h  - SliceBytesFits sizes the CPU mirror (#393, #395)
// The unit tests prove the arithmetic; this one proves the wiring, which had no coverage at all - every Create*
// path could drop its RejectOversizeDim call and the suite would still be green.

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;
struct Fixture {
	friend bool Attach(Fixture, Device &, ID3D11Device *, FrameCmdBuffer *);
};

template<auto Presenter, auto Device11, auto Cmd>
struct Access {
	friend bool Attach(Fixture, Device &dev, ID3D11Device *warp, FrameCmdBuffer *cmd)
	{
		(dev.*Presenter).*Device11 = warp;
		dev.*Cmd = cmd;
		return true;
	}
};
template struct Access<&Device::m_presenter, &D3D11Presenter::m_dev, &Device::m_curCmd>;

int g_failures = 0;

void Check(bool ok, const char *what)
{
	if (ok) return;
	std::printf("FAIL: %s\n", what);
	++g_failures;
}

void CheckHr(HRESULT hr, HRESULT want, const char *what)
{
	if (hr == want) return;
	std::printf("FAIL: %s (hr=0x%08lX, want 0x%08lX)\n", what, static_cast<unsigned long>(hr),
	            static_cast<unsigned long>(want));
	++g_failures;
}
} // namespace

int main()
{
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &warp, nullptr, nullptr))) return 2;
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Attach(Fixture{}, *dev, warp, cmd);

	// One pixel past the advertised cap is D3DERR_INVALIDCALL in D3D9. Before #392 all of these were accepted:
	// the offscreen surface then tried to reserve 4 * w * h bytes in EnsureCpuBuf on the first lock.
	IDirect3DSurface9 *surf = nullptr;
	CheckHr(dev->CreateOffscreenPlainSurface(kMaxTextureDim + 1u, 1u, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &surf, nullptr),
	        D3DERR_INVALIDCALL, "offscreen surface one column past the cap is refused");
	Check(surf == nullptr, "a refused offscreen surface must not hand back a pointer");
	CheckHr(dev->CreateOffscreenPlainSurface(1u, kMaxTextureDim + 1u, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &surf, nullptr),
	        D3DERR_INVALIDCALL, "offscreen surface one row past the cap is refused");

	IDirect3DTexture9 *tex = nullptr;
	CheckHr(dev->CreateTexture(20000u, 20000u, 1u, 0u, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr),
	        D3DERR_INVALIDCALL, "texture past the cap is refused");
	Check(tex == nullptr, "a refused texture must not hand back a pointer");
	IDirect3DCubeTexture9 *cube = nullptr;
	CheckHr(dev->CreateCubeTexture(kMaxTextureDim + 1u, 1u, 0u, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &cube, nullptr),
	        D3DERR_INVALIDCALL, "cube edge past the cap is refused");
	IDirect3DSurface9 *rt = nullptr;
	CheckHr(dev->CreateRenderTarget(kMaxTextureDim + 1u, 64u, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &rt, nullptr),
	        D3DERR_INVALIDCALL, "render target past the cap is refused");
	IDirect3DSurface9 *ds = nullptr;
	CheckHr(dev->CreateDepthStencilSurface(64u, kMaxTextureDim + 1u, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &ds, nullptr),
	        D3DERR_INVALIDCALL, "depth stencil past the cap is refused");

	// The cap itself stays legal - that is the half of the contract #392 had to get right, and #395 had to keep
	// right when the CPU slice limit started deriving from it. Creation is lazy: no CPU mirror is allocated
	// until the surface is locked, so this does not reserve a gigabyte.
	CheckHr(dev->CreateOffscreenPlainSurface(kMaxTextureDim, kMaxTextureDim, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &surf, nullptr),
	        D3D_OK, "a surface at the cap is accepted");
	if (surf) {
		D3DSURFACE_DESC sd{};
		surf->GetDesc(&sd);
		Check(sd.Width == kMaxTextureDim && sd.Height == kMaxTextureDim, "the capped surface reports its real size");
		surf->Release();
		surf = nullptr;
	}

	// len + 15 used to wrap for len >= 0xFFFFFFF1: ByteWidth became 0, CreateBuffer failed, and the CPU fallback
	// then reserved the full length (4 GB in a 32-bit process) instead of answering out-of-memory.
	IDirect3DVertexBuffer9 *vb = nullptr;
	CheckHr(dev->CreateVertexBuffer(0xFFFFFFF1u, D3DUSAGE_DYNAMIC, 0, D3DPOOL_DEFAULT, &vb, nullptr),
	        D3DERR_OUTOFVIDEOMEMORY, "vertex buffer length that wraps the alignment is refused");
	Check(vb == nullptr, "a refused vertex buffer must not hand back a pointer");
	IDirect3DIndexBuffer9 *ib = nullptr;
	CheckHr(dev->CreateIndexBuffer(0xFFFFFFFFu, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib, nullptr),
	        D3DERR_OUTOFVIDEOMEMORY, "index buffer length that wraps the alignment is refused");
	Check(ib == nullptr, "a refused index buffer must not hand back a pointer");

	// #400: a length that passes the alignment gate but cannot be mirrored in a 32-bit process must be refused at
	// lock time. 0xFFFFFFF0 is the last length AlignUp16Fits accepts, CreateBuffer cannot allocate it, the object
	// stays CPU-backed, and the mirror growth used to terminate the process under /EHs-c-.
	IDirect3DVertexBuffer9 *huge = nullptr;
	if (SUCCEEDED(dev->CreateVertexBuffer(0xFFFFFFF0u, 0, 0, D3DPOOL_MANAGED, &huge, nullptr)) && huge) {
		void *hugePtr = reinterpret_cast<void *>(static_cast<uintptr_t>(1));
		CheckHr(huge->Lock(0, 0, &hugePtr, 0), D3DERR_OUTOFVIDEOMEMORY,
		        "a 4 GB CPU mirror is refused at lock time");
		Check(hugePtr == nullptr, "a refused lock must not hand back a pointer");
		huge->Release();
	} else {
		Check(false, "a huge vertex buffer keeps the CPU-backed fallback D3D9 documents");
		if (huge) huge->Release();
	}

	// Positive controls: the guard must not eat ordinary sizes, and the CPU mirror must still size correctly.
	CheckHr(dev->CreateVertexBuffer(1024u, D3DUSAGE_DYNAMIC, 0, D3DPOOL_DEFAULT, &vb, nullptr), D3D_OK,
	        "an ordinary dynamic vertex buffer is created");
	if (vb) {
		D3DVERTEXBUFFER_DESC vd{};
		vb->GetDesc(&vd);
		Check(vd.Size == 1024u, "the vertex buffer keeps the requested size");
		void *p = nullptr;
		Check(SUCCEEDED(vb->Lock(0, 0, &p, D3DLOCK_DISCARD)) && p, "the buffer locks");
		if (p) vb->Unlock();
		vb->Release();
	}
	CheckHr(dev->CreateOffscreenPlainSurface(512u, 512u, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &surf, nullptr), D3D_OK,
	        "a 512x512 offscreen surface is created");
	if (surf) {
		D3DLOCKED_RECT lr{};
		Check(SUCCEEDED(surf->LockRect(&lr, nullptr, 0)) && lr.pBits, "the surface locks");
		Check(lr.Pitch >= 512 * 4, "the pitch covers the row");
		Check((lr.Pitch % 4) == 0, "the pitch is DWORD aligned, as RenderWare assumes");
		if (lr.pBits) {
			// Touch the last byte of the last row: the wrap bug wrote the caller past the end of exactly this
			// buffer, so a short CPU mirror fails here rather than in the game.
			auto *last = static_cast<uint8_t *>(lr.pBits) + static_cast<size_t>(lr.Pitch) * 511u + 511u * 4u + 3u;
			*last = 0xAB;
		}
		surf->UnlockRect();
		surf->Release();
	}

	cmd->ReleaseRetained();
	Attach(Fixture{}, *dev, nullptr, nullptr);
	delete cmd;
	dev->Release();
	warp->Release();
	if (g_failures == 0) std::printf("surface_limits: OK\n");
	return g_failures == 0 ? 0 : 1;
}
