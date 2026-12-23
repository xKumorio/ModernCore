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

namespace {
using namespace mc::gfx;
using Device = ProxyD3D11Device9;
struct Fixture {
	friend void Record(Fixture, Device *, FrameCmdBuffer *);
};
template<auto Current>
struct Access {
	friend void Record(Fixture, Device *device, FrameCmdBuffer *buffer) { device->*Current = buffer; }
};
template struct Access<&Device::m_curCmd>;

int failures;

constexpr D3DRENDERSTATETYPE kVertexOnly[] = { D3DRS_FOGENABLE, D3DRS_SPECULARENABLE, D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_CULLMODE };
constexpr D3DRENDERSTATETYPE kPixelOnly[]  = { D3DRS_ZENABLE, D3DRS_FILLMODE, D3DRS_WRAP8, D3DRS_WRAP15, D3DRS_ZWRITEENABLE };
constexpr D3DRENDERSTATETYPE kBoth[]       = { D3DRS_SHADEMODE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_FOGDENSITY };
constexpr D3DTEXTURESTAGESTATETYPE kPixelStage[] = { D3DTSS_BUMPENVMAT00, D3DTSS_BUMPENVLSCALE, D3DTSS_BUMPENVLOFFSET, D3DTSS_COLOROP };
constexpr D3DTEXTURESTAGESTATETYPE kBothStage[]  = { D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS };

template<size_t N>
void SetAll(Device *dev, const D3DRENDERSTATETYPE (&states)[N], DWORD v) { for (auto s : states) dev->SetRenderState(s, v); }
template<size_t N>
void SetAll(Device *dev, const D3DTEXTURESTAGESTATETYPE (&states)[N], DWORD v) { for (auto s : states) dev->SetTextureStageState(0u, s, v); }

void Expect(DWORD got, DWORD want, unsigned state, const char *block)
{
	if (got == want) return;
	std::printf("FAIL %s, state %u: %lu, expected %lu\n", block, state, got, want);
	++failures;
}

template<size_t N>
void Compare(Device *dev, const D3DRENDERSTATETYPE (&states)[N], DWORD want, const char *block)
{
	for (auto s : states) { DWORD v = 0; dev->GetRenderState(s, &v); Expect(v, want, s, block); }
}
template<size_t N>
void Compare(Device *dev, const D3DTEXTURESTAGESTATETYPE (&states)[N], DWORD want, const char *block)
{
	for (auto s : states) { DWORD v = 0; dev->GetTextureStageState(0u, s, &v); Expect(v, want, s, block); }
}

void SetEverything(Device *dev, DWORD v)
{
	SetAll(dev, kVertexOnly, v); SetAll(dev, kPixelOnly, v); SetAll(dev, kBoth, v);
	SetAll(dev, kPixelStage, v); SetAll(dev, kBothStage, v);
}

// Values differ from every default: 1 is saved, 2 is what stays when the block does not own the state.
bool Run(Device *dev, D3DSTATEBLOCKTYPE type, DWORD vertex, DWORD pixel, const char *name)
{
	IDirect3DStateBlock9 *block = nullptr;
	SetEverything(dev, 1u);
	if (FAILED(dev->CreateStateBlock(type, &block)) || !block) return false;
	SetEverything(dev, 2u);
	block->Apply();
	block->Release();
	Compare(dev, kVertexOnly, vertex, name);
	Compare(dev, kPixelOnly, pixel, name);
	Compare(dev, kPixelStage, pixel, name);
	Compare(dev, kBoth, 1u, name);
	Compare(dev, kBothStage, 1u, name);
	return true;
}
}

int main()
{
	auto *dev = new Device(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, 0);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	Record(Fixture{}, dev, cmd);
	if (!Run(dev, D3DSBT_ALL, 1u, 1u, "ALL") || !Run(dev, D3DSBT_VERTEXSTATE, 1u, 2u, "VERTEXSTATE") ||
	    !Run(dev, D3DSBT_PIXELSTATE, 2u, 1u, "PIXELSTATE")) return 2;
	cmd->ReleaseRetained();
	Record(Fixture{}, dev, nullptr);
	delete cmd;
	dev->Release();
	std::printf("stateblock_masks failures=%d\n", failures);
	return failures != 0;
}
