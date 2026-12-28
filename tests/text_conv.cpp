// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/text_conv.h"
#include <cstdio>
#include <string.h>

int main()
{
	bool ok = true;
	auto check = [&ok](bool cond, const char *what) {
		if (!cond) { std::printf("FAIL: %s\n", what); ok = false; }
	};

	// Uninitialized stack buffers (non-zero fill) must still receive an explicit null terminator.
	wchar_t wbuf[16];
	memset(wbuf, 0xCC, sizeof(wbuf));
	check(mc::CodePageToWide("Tahoma", CP_ACP, wbuf, 16), "CodePageToWide ASCII");
	check(wcscmp(wbuf, L"Tahoma") == 0, "CodePageToWide exact null-terminated output");

	char cbuf[16];
	memset(cbuf, 0xCC, sizeof(cbuf));
	check(mc::WideToCodePage(L"amazing.exe", CP_UTF8, cbuf, 16), "WideToCodePage ASCII");
	check(strcmp(cbuf, "amazing.exe") == 0, "WideToCodePage exact null-terminated output");

	// Exact-fit buffer (len + 1 == cap) must succeed; len == cap must fail and leave empty string.
	memset(wbuf, 0xCC, sizeof(wbuf));
	check(mc::CodePageToWide("abc", CP_ACP, wbuf, 4), "CodePageToWide exact fit");
	check(wcscmp(wbuf, L"abc") == 0, "CodePageToWide exact fit null-terminated");
	check(!mc::CodePageToWide("abcd", CP_ACP, wbuf, 4), "CodePageToWide rejects missing null room");
	check(wbuf[0] == L'\0', "CodePageToWide clears dst on overflow");

	memset(cbuf, 0xCC, sizeof(cbuf));
	check(mc::WideToCodePage(L"abc", CP_UTF8, cbuf, 4), "WideToCodePage exact fit");
	check(strcmp(cbuf, "abc") == 0, "WideToCodePage exact fit null-terminated");
	check(!mc::WideToCodePage(L"abcd", CP_UTF8, cbuf, 4), "WideToCodePage rejects missing null room");
	check(cbuf[0] == '\0', "WideToCodePage clears dst on overflow");

	std::printf(ok ? "text_conv: PASS\n" : "text_conv: FAIL\n");
	return ok ? 0 : 1;
}
