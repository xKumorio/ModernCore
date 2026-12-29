// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// A buffer filled in one frame must still hold its data in the frames after it. When every draw of a frame takes
// its vertices from the shared ring, the upload into the buffer itself is left out.
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#include <initializer_list>
#include <cstdio>
#include <cstring>
#include <wrl/client.h>
#include "core/config.h"
#include "gfx/d3d11_buf_snapshot.h"
#include "gfx/d3d11_device9.h"

using namespace mc::gfx;
using Microsoft::WRL::ComPtr;

static int failures;
static void Check(bool ok, const char *msg)
{
	if (ok) return;
	++failures;
	std::printf("FAILED: %s\n", msg);
}

static constexpr int kSize = 128, kSlots = 4;
static constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
struct Vertex { float x, y, z, w; DWORD colour; };

struct Scene {
	IDirect3DDevice9 *dev = nullptr;
	ComPtr<IDirect3DVertexBuffer9> vb;
	ComPtr<IDirect3DIndexBuffer9> ib;
	ComPtr<IDirect3DSurface9> main, cpu;

	bool Create()
	{
		return SUCCEEDED(dev->CreateVertexBuffer(kSlots * 6 * sizeof(Vertex), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, kFvf, D3DPOOL_DEFAULT, &vb, nullptr)) &&
		       SUCCEEDED(dev->CreateIndexBuffer(6 * sizeof(WORD), D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_DEFAULT, &ib, nullptr)) &&
		       SUCCEEDED(dev->GetRenderTarget(0, &main)) &&
		       SUCCEEDED(dev->CreateOffscreenPlainSurface(kSize, kSize, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &cpu, nullptr));
	}
	// Slot n is the n-th column of the picture.
	void Fill(int slot, DWORD colour, bool discard)
	{
		void *p = nullptr;
		if (FAILED(vb->Lock(static_cast<UINT>(slot * 6 * sizeof(Vertex)), 6 * sizeof(Vertex), &p, discard ? D3DLOCK_DISCARD : D3DLOCK_NOOVERWRITE))) return;
		const float x0 = static_cast<float>(slot * kSize / kSlots), x1 = x0 + static_cast<float>(kSize / kSlots), y1 = static_cast<float>(kSize);
		const Vertex v[6] = { { x0, 0.0f, 0.5f, 1.0f, colour }, { x1, 0.0f, 0.5f, 1.0f, colour }, { x0, y1, 0.5f, 1.0f, colour },
		                      { x1, 0.0f, 0.5f, 1.0f, colour }, { x1, y1, 0.5f, 1.0f, colour },   { x0, y1, 0.5f, 1.0f, colour } };
		memcpy(p, v, sizeof(v));
		vb->Unlock();
	}
	void FillIndices()
	{
		void *p = nullptr;
		if (FAILED(ib->Lock(0, 0, &p, D3DLOCK_DISCARD))) return;
		const WORD v[6] = { 0, 1, 2, 3, 4, 5 };
		memcpy(p, v, sizeof(v));
		ib->Unlock();
	}
	void Begin()
	{
		dev->BeginScene();
		dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF101010u, 1.0f, 0);
		dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
		dev->SetRenderState(D3DRS_ZENABLE, FALSE);
		dev->SetRenderState(D3DRS_LIGHTING, FALSE);
		dev->SetFVF(kFvf);
		dev->SetStreamSource(0, vb.Get(), 0, sizeof(Vertex));
		dev->SetIndices(ib.Get());
	}
	void Draw(int slot) { dev->DrawPrimitive(D3DPT_TRIANGLELIST, static_cast<UINT>(slot * 6), 2); }
	void DrawIndexed(int slot) { dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, slot * 6, 0, 6, 0, 2); }
	void End()
	{
		dev->EndScene();
		dev->Present(nullptr, nullptr, nullptr, nullptr);
	}
	void Expect(std::initializer_list<DWORD> columns, const char *what)
	{
		D3DLOCKED_RECT lr{};
		if (FAILED(dev->GetRenderTargetData(main.Get(), cpu.Get())) || FAILED(cpu->LockRect(&lr, nullptr, D3DLOCK_READONLY))) { Check(false, what); return; }
		const auto *row = reinterpret_cast<const DWORD *>(static_cast<const uint8_t *>(lr.pBits) + lr.Pitch * (kSize / 2));
		int slot = 0;
		bool ok = true;
		for (const DWORD c : columns) {
			const DWORD got = row[slot++ * kSize / kSlots + 8] & 0xFFFFFFu;
			if (got != (c & 0xFFFFFFu)) { ok = false; std::printf("  column %d: %06lX instead of %06lX\n", slot - 1, got, c & 0xFFFFFFu); }
		}
		cpu->UnlockRect();
		Check(ok, what);
	}
};

static void CheckPolicy()
{
	Check(OwedUploadReplaced({ 1u, 1u, false, true }), "a frame that replaces the buffer first needs no old data");
	Check(!OwedUploadReplaced({ 0u, 0u, false, true }), "a buffer that is not filled again keeps its data");
	Check(!OwedUploadReplaced({ 2u, 1u, true, true }), "an addition before the replacement needs the old data");
	Check(!OwedUploadReplaced({ 1u, 0u, true, true }), "an addition needs the old data");
	Check(!OwedUploadReplaced({ 1u, 1u, false, false }), "a draw outside the new data needs the old data");
}

static void CheckPictures(Scene &s)
{
	constexpr DWORD red = 0xFFFF0000u, green = 0xFF00FF00u, blue = 0xFF0000FFu, white = 0xFFFFFFFFu, back = 0xFF101010u;
	s.Begin(); s.Fill(0, red, true); s.Draw(0); s.End();
	s.Begin(); s.Draw(0); s.Expect({ red, back }, "filled once, drawn in the next frame"); s.End();
	s.Begin(); s.Fill(1, green, false); s.Draw(1); s.End();
	s.Begin(); s.End();
	s.Begin(); s.Draw(0); s.Draw(1); s.Expect({ red, green, back }, "an addition keeps what was there"); s.End();

	s.Begin(); s.Fill(0, blue, true); s.Draw(0); s.End();
	s.Begin(); s.Fill(1, white, false); s.Draw(1); s.Draw(0); s.Expect({ blue, white }, "new and old data in one frame"); s.End();

	for (const DWORD c : { red, green, blue }) {
		s.Begin(); s.Fill(2, c, true); s.Draw(2); s.Expect({ back, back, c }, "filled again in every frame"); s.End();
	}

	s.Begin(); s.Fill(3, green, true); s.FillIndices(); s.DrawIndexed(3); s.End();
	s.Begin(); s.DrawIndexed(3); s.Expect({ back, back, back, green }, "indices filled once"); s.End();
	s.Begin(); s.Fill(0, red, false); s.DrawIndexed(0); s.DrawIndexed(3);
	s.Expect({ red, back, back, green }, "old indices with new vertices"); s.End();
}

int main()
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	CheckPolicy();
	HWND wnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, kSize, kSize, nullptr, nullptr, nullptr, nullptr);
	if (!wnd) return 2;
	mc::g_cfg.borderless          = false;
	mc::g_cfg.exclusiveFullscreen = false;
	mc::g_cfg.hudEnabled          = false;
	D3DPRESENT_PARAMETERS pp{};
	pp.hDeviceWindow          = wnd;
	pp.Windowed               = TRUE;
	pp.BackBufferWidth        = kSize;
	pp.BackBufferHeight       = kSize;
	pp.BackBufferFormat       = D3DFMT_X8R8G8B8;
	pp.BackBufferCount        = 1u;
	pp.SwapEffect             = D3DSWAPEFFECT_DISCARD;
	pp.EnableAutoDepthStencil = TRUE;
	pp.AutoDepthStencilFormat = D3DFMT_D24S8;
	auto *dev = new ProxyD3D11Device9(nullptr, wnd, pp, 0, D3DDEVTYPE_HAL, 0);
	if (!dev->Initialize(pp)) { std::printf("FAILED: no device\n"); return 2; }
	Scene s;
	s.dev = dev;
	if (s.Create()) CheckPictures(s);
	else Check(false, "resources");
	std::printf("failures=%d\n", failures);
	std::fflush(stdout);
	TerminateProcess(GetCurrentProcess(), failures ? 1u : 0u);
	return 1;
}
