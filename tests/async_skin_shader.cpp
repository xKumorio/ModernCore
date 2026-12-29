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
#include "core/debug_cpu_profiler.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_presenter.h"
#include "gfx/d3d11_resources.h"
#include "gfx/world2d_reproj.h"
#include <algorithm>
#include <new>
#include <cstdio>
#include <thread>
#include "../src/gfx/d3d11_shader_transpile.cpp"
#include "gfx/d3d11_device9.h"
using namespace mc::gfx;

// Inspect private CPU state using an explicit instantiation, without changing production headers.
template<class Tag, auto member> struct Access {
	Access() { Tag::value=member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag,member> Access<Tag,member>::inst{};
struct Cur { inline static FrameCmdBuffer *ProxyD3D11Device9::*value{}; };
#pragma comment(lib, "winhttp.lib")
struct Presenter { inline static D3D11Presenter ProxyD3D11Device9::*value{}; };
struct Device { inline static ID3D11Device *D3D11Presenter::*value{}; };
struct Fps { inline static std::atomic<float> D3D11Presenter::*value{}; };
template struct Access<Cur, &ProxyD3D11Device9::m_curCmd>;
template struct Access<Presenter, &ProxyD3D11Device9::m_presenter>;
template struct Access<Device, &D3D11Presenter::m_dev>;
template struct Access<Fps, &D3D11Presenter::m_measuredRenderFps>;

int main()
{
	SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr);
	ID3D11Device *warp = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
	                             &warp, nullptr, nullptr))) return 2;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, D3DCREATE_MULTITHREADED);
	auto &presenter = dev->*Presenter::value;
	presenter.*Device::value = warp;
	(presenter.*Fps::value).store(120.0f);
	auto *cmd = new FrameCmdBuffer;
	cmd->Reset(1);
	dev->*Cur::value = cmd;
	// vs_2_a, dcl_position v0, dcl_blendindices v1, mova a0.x, v1.x, dp4 oPos.x, v0, c[a0.x+9].
	const DWORD code[] = {
		0xfffe0201, 0x0200001f, 0x80000000, 0x900f0000,
		0x0200001f, 0x80000002, 0x900f0001,
		0x0200002e, 0xb0010000, 0x90000001,
		0x04000009, 0xc0010000, 0x90e40000, 0xa0e42009, 0xb0000000,
		0x02000001, 0xc00e0000, 0x90e40000, 0x0000ffff
	};
	const uint64_t hash = HashBytecode(code, _countof(code));
	g_shCacheLoaded = true;
	HANDLE issued = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	IDirect3DVertexShader9 *vs = nullptr;
	std::thread sim;
	bool ok = true;
	{
		// Hold the same cold key as a prewarm worker. No timing assumption about the compiler.
		ShaderCompileClaim claim(hash, false);
		sim = std::thread([&]() {
			dev->CreateVertexShader(code, &vs);
			if (vs) dev->SetVertexShader(vs);
			SetEvent(issued);
		});
		ok = WaitForSingleObject(issued, 1000) == WAIT_OBJECT_0;
		if (ok) ok = cmd->HasPendingVs();
		if (ok && vs) {
			auto *d11vs = static_cast<D11VertexShader9 *>(vs);
			// Non-blocking inspection helper must report pending VS without waiting on m_job->done.
			ok &= d11vs->Pending() && d11vs->HasCompiledOrPending();
		}
		std::printf("Create and bind during compilation: %s\n", ok ? "PASS" : "FAIL");
	}
	sim.join();
	CloseHandle(issued);
	if (!vs) return 3;
	const auto &out = static_cast<D11VertexShader9 *>(vs)->Compiled();
	DWORD bytes[_countof(code)]{};
	UINT size = sizeof(bytes);
	ok &= SUCCEEDED(vs->GetFunction(bytes, &size)) && size == sizeof(code) && !memcmp(code, bytes, size);
	const bool valid = out.vs && out.usesRelativeConst && out.maxConstF == 256 && out.hash == hash;
	std::printf("Relative VS ready: %s\n", valid ? "PASS" : "FAIL");
	ok &= valid && !cmd->HasPendingVs();
	IDirect3DVertexShader9 *hit = nullptr;
	ok &= SUCCEEDED(dev->CreateVertexShader(code, &hit)) && hit;
	if (hit) {
		auto *cached = static_cast<D11VertexShader9 *>(hit);
		ok &= !cached->Pending() && cached->Compiled().dxbc == out.dxbc && cached->Compiled().vs != nullptr;
		hit->Release();
	}
	dev->SetVertexShader(nullptr);
	vs->Release();
	cmd->ReleaseRetained();
	// Closing a preview before its shader arrives must not tie worker lifetime to the proxy.
	DWORD other[_countof(code)]{};
	memcpy(other, code, sizeof(other));
	other[13] = 0xa0e4200a;
	HANDLE finished = nullptr;
	{
		ShaderCompileClaim claim(HashBytecode(other, _countof(other)), false);
		auto *job = VertexCompileJob::Start(warp, other, _countof(other));
		if (!job) return 4;
		ok &= DuplicateHandle(GetCurrentProcess(), job->done, GetCurrentProcess(), &finished,
		                      SYNCHRONIZE, FALSE, 0) != FALSE;
		auto *preview = new D11VertexShader9(dev, other, _countof(other), {}, job);
		cmd->Reset(2);
		cmd->Retain(preview);
		ok &= cmd->HasPendingVs();
		preview->Release();
		cmd->ReleaseRetained();
		ok &= !cmd->HasPendingVs();
	}
	const bool released = finished && WaitForSingleObject(finished, 5000) == WAIT_OBJECT_0;
	std::printf("Release before completion: %s\n", released ? "PASS" : "FAIL");
	ok &= released;
	if (finished) CloseHandle(finished);
	dev->*Cur::value = nullptr;
	delete cmd;
	presenter.*Device::value = nullptr;
	dev->Release();
	warp->Release();
	return ok ? 0 : 1;
}
