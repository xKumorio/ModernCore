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
#include "input/raw_input_thread.h"
#include <cstdio>

using mc::input::RawInputThread;
struct Fixture {
	friend void Send(Fixture, RawInputThread &, bool, USHORT, LONG, LONG, HANDLE);
};
template<auto LastGate, auto GateOk>
struct Access {
	friend void Send(Fixture, RawInputThread &input, bool gate, USHORT flags, LONG x, LONG y, HANDLE device)
	{
		(input.*GateOk).store(gate, std::memory_order_relaxed);
		(input.*LastGate).store(GetTickCount(), std::memory_order_relaxed);
		RAWINPUT packet{};
		packet.header.dwType = RIM_TYPEMOUSE;
		packet.header.hDevice = device;
		packet.data.mouse.usFlags = flags;
		packet.data.mouse.lLastX = x;
		packet.data.mouse.lLastY = y;
		input.ObserveRawInputPacket(&packet);
	}
};
template struct Access<&RawInputThread::m_lastGateMs, &RawInputThread::m_cachedGateOk>;

static void Send(Fixture f, RawInputThread &input, bool gate, USHORT flags, LONG x, LONG y)
{
	Send(f, input, gate, flags, x, y, nullptr);
}

static int failures;
static void Expect(const char *what, int32_t wantX, int32_t wantY)
{
	int32_t x = 0, y = 0;
	RawInputThread::Instance().ReadTotalRaw(x, y);
	const bool ok = x == wantX && y == wantY;
	failures += !ok;
	std::printf("%s %s: %d,%d expected %d,%d\n", ok ? "PASS" : "FAIL", what, x, y, wantX, wantY);
}

int main()
{
	auto &input = RawInputThread::Instance();
	const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
	const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
	if (w <= 0 || h <= 0 || vw <= 0) return 2;
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE, 0, 65535);
	Expect("the first position does not move the camera", 0, 0);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE, 65535, 0);
	Expect("absolute move", w, -h);
	Send(Fixture{}, input, true, MOUSE_MOVE_RELATIVE, 3, 4);
	Expect("relative move", w + 3, 4 - h);
	Send(Fixture{}, input, false, MOUSE_MOVE_ABSOLUTE, 0, 0);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE, 30000, 30000);
	Expect("no jump after the cursor was shown", w + 3, 4 - h);
	Send(Fixture{}, input, false, MOUSE_MOVE_ABSOLUTE, 0, 0);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP, 0, 0);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP, 65535, 0);
	Expect("virtual desktop", w + 3 + vw, 4 - h);
	const HANDLE tablet = reinterpret_cast<HANDLE>(1u);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP, 0, 0, tablet);
	Expect("an independent absolute device starts from its own origin", w + 3 + vw, 4 - h);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE, 30000, 0, tablet);
	Expect("switching coordinate spaces does not move the camera", w + 3 + vw, 4 - h);
	Send(Fixture{}, input, true, MOUSE_MOVE_RELATIVE, 1, 0, tablet);
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE, 0, 0, tablet);
	Expect("switching back from relative mode starts a new origin", w + 4 + vw, 4 - h);
	input.ResetAbsoluteInput();
	Send(Fixture{}, input, true, MOUSE_MOVE_ABSOLUTE, 65535, 0, tablet);
	Expect("focus loss without a raw packet still resets the origin", w + 4 + vw, 4 - h);
	return failures != 0;
}
