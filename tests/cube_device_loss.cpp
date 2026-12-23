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

constexpr UINT kEdge = 64u;

// Generated mips are compared too, so those cubes get one color per face.
uint8_t Channel(UINT face, UINT level, UINT x, UINT y, UINT c, bool solid)
{
	return static_cast<uint8_t>(20u + face * 30u + c * 7u + (solid ? 0u : level * 11u + x + y * 3u));
}

bool WriteFaces(IDirect3DCubeTexture9 *cube, UINT levels, UINT bpp, bool solid, UINT firstFace)
{
	for (UINT face = firstFace; face < 6u; ++face)
		for (UINT lvl = 0; lvl < levels; ++lvl) {
			D3DLOCKED_RECT lr{};
			if (FAILED(cube->LockRect(static_cast<D3DCUBEMAP_FACES>(face), lvl, &lr, nullptr, 0)) || !lr.pBits) return false;
			for (UINT y = 0; y < kEdge >> lvl; ++y) {
				auto *row = static_cast<uint8_t *>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch;
				for (UINT x = 0; x < kEdge >> lvl; ++x)
					for (UINT c = 0; c < bpp; ++c)
						row[x * bpp + c] = (c == 3u) ? 255u : Channel(face, lvl, x, y, c, solid);
			}
			if (FAILED(cube->UnlockRect(static_cast<D3DCUBEMAP_FACES>(face), lvl))) return false;
		}
	return true;
}

bool MatchesGpu(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *tex, bool solid, UINT firstFace)
{
	D3D11_TEXTURE2D_DESC td{};
	tex->GetDesc(&td);
	td.Usage = D3D11_USAGE_STAGING;
	td.BindFlags = td.MiscFlags = 0u;
	td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *staging = nullptr;
	if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging))) return false;
	ctx->CopyResource(staging, tex);
	bool same = true;
	for (UINT sub = firstFace * td.MipLevels; same && sub < 6u * td.MipLevels; ++sub) {
		const UINT face = sub / td.MipLevels, lvl = sub % td.MipLevels;
		D3D11_MAPPED_SUBRESOURCE map{};
		if (FAILED(ctx->Map(staging, sub, D3D11_MAP_READ, 0u, &map))) { same = false; break; }
		for (UINT y = 0; y < kEdge >> lvl; ++y) {
			const auto *row = static_cast<const uint8_t *>(map.pData) + static_cast<size_t>(y) * map.RowPitch;
			for (UINT x = 0; x < kEdge >> lvl; ++x)
				for (UINT c = 0; c < 3u; ++c)
					same &= row[x * 4u + c] == Channel(face, lvl, x, y, c, solid);
		}
		ctx->Unmap(staging, sub);
	}
	staging->Release();
	return same;
}

bool TestCube(Device &dev, ID3D11Device *warp, ID3D11DeviceContext *ctx, D3DFORMAT fmt, UINT bpp, bool autoGen,
              const char *name, UINT firstFace = 0u)
{
	IDirect3DCubeTexture9 *cube = nullptr;
	const UINT levels = autoGen ? 1u : 2u;
	if (FAILED(dev.CreateCubeTexture(kEdge, levels, autoGen ? D3DUSAGE_AUTOGENMIPMAP : 0u, fmt, D3DPOOL_MANAGED,
	                                 &cube, nullptr)) || !cube) {
		std::printf("FAIL %s: create\n", name);
		return false;
	}
	bool ok = WriteFaces(cube, levels, bpp, autoGen, firstFace);
	auto *d11 = static_cast<D11CubeTexture9 *>(cube);
	// Two losses in a row: the first recovery must leave the data for the next one.
	for (int loss = 0; ok && loss < 2; ++loss) {
		d11->RebuildForNewDevice(nullptr, nullptr);
		ok = d11->RebuildForNewDevice(warp, ctx) && MatchesGpu(warp, ctx, d11->D3DTex(), autoGen, firstFace);
	}
	std::printf("%s %s keeps its faces after device loss\n", ok ? "PASS" : "FAIL", name);
	cube->Release();
	return ok;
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

	bool ok = TestCube(*dev, warp, ctx, D3DFMT_A8R8G8B8, 4u, false, "A8R8G8B8 cube");
	ok &= TestCube(*dev, warp, ctx, D3DFMT_R8G8B8, 3u, false, "R8G8B8 cube");
	ok &= TestCube(*dev, warp, ctx, D3DFMT_A8R8G8B8, 4u, true, "cube with generated mips");

	ok &= TestCube(*dev, warp, ctx, D3DFMT_A8R8G8B8, 4u, true, "cube with unpopulated first face", 1u);

	cmd->ReleaseRetained();
	Attach(Fixture{}, *dev, nullptr, nullptr);
	delete cmd;
	dev->Release();
	ctx->Release();
	warp->Release();
	return ok ? 0 : 1;
}
