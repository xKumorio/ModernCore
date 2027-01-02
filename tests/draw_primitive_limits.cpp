// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Non-UP draws must enforce the advertised PrimitiveCount cap. Indexed draws must also reject a
// source range beyond the bound index buffer before the executor forms pointers or emits the draw.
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
#include "gfx/d3d9_prim_limit.h"
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;
struct Fixture {
	friend void Attach(Fixture, Device &, ID3D11Device *, FrameCmdBuffer *);
};
template<auto Presenter, auto Device11, auto Cmd>
struct Access {
	friend void Attach(Fixture, Device &dev, ID3D11Device *warp, FrameCmdBuffer *cmd)
	{
		(dev.*Presenter).*Device11 = warp;
		dev.*Cmd = cmd;
	}
};
template struct Access<&Device::m_presenter, &D3D11Presenter::m_dev, &Device::m_curCmd>;

int g_failures = 0;
void Check(bool ok, const char *msg)
{
	if (!ok) {
		std::printf("FAIL %s\n", msg);
		++g_failures;
	}
}
void CheckHr(HRESULT hr, HRESULT want, const char *msg)
{
	if (hr == want) return;
	std::printf("FAIL %s (hr=0x%08lX, want=0x%08lX)\n", msg,
	            static_cast<unsigned long>(hr), static_cast<unsigned long>(want));
	++g_failures;
}
}

int main()
{
	ID3D11Device *warp = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                             D3D11_SDK_VERSION, &warp, nullptr, &ctx))) return 2;
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Attach(Fixture{}, *dev, warp, cmd);

	IDirect3DVertexBuffer9 *vb = nullptr;
	IDirect3DIndexBuffer9 *ib = nullptr;
	CheckHr(dev->CreateVertexBuffer(64u, 0u, 0u, D3DPOOL_MANAGED, &vb, nullptr), D3D_OK,
	        "create vertex buffer");
	CheckHr(dev->CreateIndexBuffer(24u, D3DUSAGE_DYNAMIC, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, nullptr),
	        D3D_OK, "create dynamic index buffer");
	if (!vb || !ib) return 3;
	void *indices = nullptr;
	CheckHr(ib->Lock(0u, 0u, &indices, D3DLOCK_DISCARD), D3D_OK, "lock index buffer");
	if (indices) {
		const WORD values[12]{ 0u, 1u, 2u, 2u, 3u, 0u, 0u, 2u, 4u, 4u, 5u, 0u };
		std::memcpy(indices, values, sizeof(values));
	}
	CheckHr(ib->Unlock(), D3D_OK, "unlock index buffer");
	CheckHr(dev->SetStreamSource(0u, vb, 0u, 16u), D3D_OK, "bind vertex stream");
	CheckHr(dev->SetIndices(ib), D3D_OK, "bind index buffer");

	const size_t before = cmd->CmdBytes();
	CheckHr(dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0u, kD3D9MaxPrimitiveCount + 1u),
	        D3DERR_INVALIDCALL, "non-UP count above the advertised cap");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0u, 3u, 0u,
	                                  kD3D9MaxPrimitiveCount + 1u),
	        D3DERR_INVALIDCALL, "non-UP indexed count above the advertised cap");
	// The legacy uint32_t byte count wraps to six here. On x86 the scaled pointer can also wrap back
	// to the mirror and mask the invalid read; neighboring values read outside it. Reject the actual
	// source range, which is over 4 GB, before forming that pointer.
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN, 0, 0u, 3u, 0x80000000u, 1u),
	        D3DERR_INVALIDCALL, "indexed fan source range wraps");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0u, 3u, 10u, 1u),
	        D3DERR_INVALIDCALL, "indexed list start range exceeds the index buffer");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, 0, 0u, 3u, 11u, 1u),
	        D3DERR_INVALIDCALL, "indexed strip start range exceeds the index buffer");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_POINTLIST, 0, 0u, 1u, 12u, 1u),
	        D3DERR_INVALIDCALL, "indexed point start range exceeds the index buffer");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0u, 3u, 0x80000000u, 1u),
	        D3DERR_INVALIDCALL, "indexed list source range wraps");
	Check(cmd->CmdBytes() == before, "rejected draws emit no commands");

	CheckHr(dev->DrawPrimitive(D3DPT_TRIANGLELIST, 0u, 1u), D3D_OK,
	        "an ordinary non-UP draw remains accepted");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, 0, 0u, 3u, 0u, 1u), D3D_OK,
	        "an ordinary indexed draw remains accepted");
	CheckHr(dev->DrawIndexedPrimitive(D3DPT_TRIANGLEFAN, 0, 0u, 3u, 0u, 1u), D3D_OK,
	        "an in-range CPU-backed fan remains accepted");

	dev->SetStreamSource(0u, nullptr, 0u, 0u);
	dev->SetIndices(nullptr);
	vb->Release();
	ib->Release();
	cmd->ReleaseRetained();
	Attach(Fixture{}, *dev, nullptr, nullptr);
	delete cmd;
	dev->Release();
	ctx->Release();
	warp->Release();
	std::printf("draw_primitive_limits: failures=%d\n", g_failures);
	return g_failures != 0;
}
