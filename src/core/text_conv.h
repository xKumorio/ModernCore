// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <windows.h>
#include <stddef.h>
#include <string.h>
#include <wchar.h>

namespace mc {

// A failed MultiByteToWideChar/WideCharToMultiByte leaves the destination untouched, so the caller that
// passed cch = -1 (which makes the API write the terminating null too) with a destination sized without
// that room did not get a truncated name back - it got whatever was in the buffer, i.e. nothing. These two
// pass an explicit count, keep room for the null, and say whether the name fitted at all.
inline bool CodePageToWide(const char *src, UINT codePage, wchar_t *dst, size_t cap)
{
	if (!src || !dst || cap < 2)
		return false;
	dst[0] = L'\0';
	const int bytes = static_cast<int>(strlen(src));
	if (bytes <= 0)
		return false;
	const int wlen = MultiByteToWideChar(codePage, 0, src, bytes, nullptr, 0);
	if (wlen <= 0 || static_cast<size_t>(wlen) + 1u > cap)
		return false;
	const int wrote = MultiByteToWideChar(codePage, 0, src, bytes, dst, static_cast<int>(cap) - 1);
	if (wrote != wlen) {
		dst[0] = L'\0';
		return false;
	}
	dst[wrote] = L'\0';
	return true;
}

inline bool WideToCodePage(const wchar_t *src, UINT codePage, char *dst, size_t cap)
{
	if (!src || !dst || cap < 2)
		return false;
	dst[0] = '\0';
	const int wchars = static_cast<int>(wcslen(src));
	if (wchars <= 0)
		return false;
	const int need = WideCharToMultiByte(codePage, 0, src, wchars, nullptr, 0, nullptr, nullptr);
	if (need <= 0 || static_cast<size_t>(need) + 1u > cap)
		return false;
	const int wrote = WideCharToMultiByte(codePage, 0, src, wchars, dst, static_cast<int>(cap) - 1, nullptr, nullptr);
	if (wrote != need) {
		dst[0] = '\0';
		return false;
	}
	dst[wrote] = '\0';
	return true;
}

} // namespace mc
