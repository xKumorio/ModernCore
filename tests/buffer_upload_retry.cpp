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
#include <thread>

using namespace mc::gfx;

struct Fixture {
	friend void Bind(Fixture, ProxyD3D11Device9 &, FrameCmdBuffer *);
	friend bool Drain(Fixture, ProxyD3D11Device9 &);
	friend size_t &ArenaUsed(Fixture, FrameCmdBuffer &);
};
template<auto Cmd, auto DrainUploads> struct DeviceAccess {
	friend void Bind(Fixture, ProxyD3D11Device9 &dev, FrameCmdBuffer *cmd) { dev.*Cmd = cmd; }
	friend bool Drain(Fixture, ProxyD3D11Device9 &dev) { return (dev.*DrainUploads)(); }
};
template struct DeviceAccess<&ProxyD3D11Device9::m_curCmd, &ProxyD3D11Device9::DrainAsyncUploads>;
template<auto Used> struct ArenaAccess {
	friend size_t &ArenaUsed(Fixture, FrameCmdBuffer &cmd) { return cmd.*Used; }
};
template struct ArenaAccess<&FrameCmdBuffer::m_arenaBytes>;

static unsigned failures;
static void Check(bool ok, const char *what, const char *kind)
{
	if (!ok) { ++failures; std::printf("FAIL %s: %s\n", kind, what); }
}

// Past the 128 MB ceiling every allocation fails, as it does when a 32-bit process runs out of space.
static void FillArena(FrameCmdBuffer &cmd) { ArenaUsed(Fixture{}, cmd) = 128u * 1024u * 1024u; }

static const CmdUploadBuffer *Upload(const FrameCmdBuffer &cmd, size_t index)
{
	constexpr size_t stride = sizeof(CmdHeader) + sizeof(CmdUploadBuffer);
	if (cmd.CmdBytes() < (index + 1u) * stride) return nullptr;
	const auto *hdr = reinterpret_cast<const CmdHeader *>(cmd.CmdData() + index * stride);
	return hdr->op == CmdOp::UploadBuffer ? reinterpret_cast<const CmdUploadBuffer *>(hdr + 1) : nullptr;
}

static bool Has(const FrameCmdBuffer &cmd, size_t index, UINT off, UINT size, BYTE value)
{
	const auto *up = Upload(cmd, index);
	if (!up || up->dstOff != off || up->size != size) return false;
	const auto *bytes = cmd.ArenaPtr(up->arenaOff, size);
	return bytes && bytes[0] == value && bytes[size - 1u] == value;
}

template<class T> static bool Write(T *buf, UINT off, UINT size, BYTE value)
{
	void *p = nullptr;
	if (FAILED(buf->Lock(off, size, &p, 0)) || !p) return false;
	std::memset(p, value, size);
	return SUCCEEDED(buf->Unlock());
}

template<class T> static void TestRetry(ProxyD3D11Device9 &dev, FrameCmdBuffer &cmd, T *buf, const char *kind)
{
	const UINT size = buf->Desc().Size;
	cmd.Reset(1);
	FillArena(cmd);
	Check(Write(buf, 0, size, 11), "write in a full frame", kind);
	Check(Write(buf, 32, 4, 22), "second write in the same frame", kind);
	Check(!cmd.CmdBytes() && !cmd.CanReplay(), "arena must reject both writes", kind);

	cmd.Reset(2);
	Check(Drain(Fixture{}, dev), "next frame accepts the queue", kind);
	Check(Has(cmd, 0, 0, size, 11) && Has(cmd, 1, 32, 4, 22), "lost writes arrive in the next frame in order", kind);

	std::thread worker([&] { Check(Write(buf, 0, size, 33), "worker write", kind); });
	worker.join();
	cmd.Reset(3);
	FillArena(cmd);
	Drain(Fixture{}, dev);
	Check(!cmd.CmdBytes(), "arena must reject the worker write", kind);
	cmd.Reset(4);
	Check(Write(buf, 64, 4, 44), "write after a failed worker upload", kind);
	Check(Has(cmd, 0, 0, size, 33) && Has(cmd, 1, 64, 4, 44), "worker data stays ahead of a newer write", kind);

	cmd.Reset(5);
	Check(Drain(Fixture{}, dev) && !cmd.CmdBytes(), "nothing is uploaded twice", kind);
}

int main()
{
	ID3D11Device *gpu = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
	                             &gpu, nullptr, nullptr))) return 2;
	auto *dev = new ProxyD3D11Device9(nullptr, nullptr, {}, 0, D3DDEVTYPE_HAL, D3DCREATE_MULTITHREADED);
	auto *cmd = new FrameCmdBuffer;
	Bind(Fixture{}, *dev, cmd);

	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = 131088u;
	desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	ID3D11Buffer *raw = nullptr;
	if (FAILED(gpu->CreateBuffer(&desc, nullptr, &raw))) return 2;
	auto *vb = new D11VertexBuffer9(dev, raw, desc.ByteWidth, 0, 0, D3DPOOL_MANAGED);
	raw->Release();
	TestRetry(*dev, *cmd, vb, "VB");
	vb->Release();

	desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
	raw = nullptr;
	if (FAILED(gpu->CreateBuffer(&desc, nullptr, &raw))) return 2;
	auto *ib = new D11IndexBuffer9(dev, raw, desc.ByteWidth, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED);
	raw->Release();
	TestRetry(*dev, *cmd, ib, "IB");
	ib->Release();

	cmd->Reset(6);
	Bind(Fixture{}, *dev, nullptr);
	delete cmd;
	dev->Release();
	gpu->Release();
	if (!failures) std::puts("PASS buffer writes survive a full command arena");
	return failures ? 1 : 0;
}
