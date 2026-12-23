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

static int failures;
static void Check(bool ok, const char *what)
{
	if (!ok) ++failures;
	std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

int main()
{
	mc::input::RawPacketReaders readers;
	const auto h1 = reinterpret_cast<HRAWINPUT>(static_cast<uintptr_t>(0x10)), h2 = reinterpret_cast<HRAWINPUT>(static_cast<uintptr_t>(0x20));
	int a = 0, b = 0;
	RAWINPUT p{};
	p.header.dwType = RIM_TYPEMOUSE;
	p.data.mouse.lLastX = 1;
	Check(readers.IsFirstRead(h1, &a, 100, p), "the first module moves the camera");
	Check(!readers.IsFirstRead(h1, &b, 100, p), "the second module does not move it again");
	Check(readers.IsFirstRead(h1, &a, 100, p), "an equal packet with a reused handle counts");
	Check(!readers.IsFirstRead(h1, &b, 100, p), "and is still read twice");
	Check(readers.IsFirstRead(h2, &a, 101, p), "next packet");
	Check(!readers.IsFirstRead(h2, &b, 101, p), "next packet, second module");
	p.data.mouse.lLastX = 2;
	Check(readers.IsFirstRead(h2, &b, 101, p), "another movement counts from any module");
	Check(readers.IsFirstRead(h2, &a, 102, p), "a later message counts from any module");
	p.header.dwType = RIM_TYPEKEYBOARD;
	Check(!readers.IsFirstRead(h1, &a, 103, p), "keyboard packets are skipped");
	return failures != 0;
}
