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
#include "sim/decoupled_loop.cpp"
#include <cstdio>

int main()
{
	using namespace mc::sim;
	auto *image = static_cast<uint8_t *>(VirtualAlloc(nullptr, 0x3000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
	if (!image) return 2;
	auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(image);
	dos->e_magic = IMAGE_DOS_SIGNATURE;
	dos->e_lfanew = 0x80;
	auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(image + 0x80);
	nt->Signature = IMAGE_NT_SIGNATURE;
	nt->FileHeader.NumberOfSections = 1;
	nt->FileHeader.SizeOfOptionalHeader = sizeof(nt->OptionalHeader);
	nt->OptionalHeader.SizeOfImage = 0x3000;
	auto *text = IMAGE_FIRST_SECTION(nt);
	text->VirtualAddress = 0x1000;
	text->Misc.VirtualSize = 0x1000;
	text->Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE;

	// Still packed: nothing to find yet.
	UnlockSampSleepLimiters(image);
	const uint8_t code[] = { 0x83, 0xFE, 0x0B, 0x7D, 0x10, 0xBA, 0x0A, 0, 0, 0, 0x2B, 0xD6, 0x52, 0xFF, 0x15 };
	uint8_t *site = image + 0x1100;
	memcpy(site, code, sizeof(code));
	const uint32_t slot = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(image + 0x2000));
	memcpy(site + sizeof(code), &slot, sizeof(slot));
	UnlockSampSleepLimiters(image);
	bool ok = true;
	for (int i = 12; i < 19; ++i) ok &= site[i] == 0x90;
	std::puts(ok ? "PASS limiter unlocked on the second try" : "FAIL limiter is never looked for again");
	std::fflush(stdout);
	ExitProcess(ok ? 0 : 1);
}
