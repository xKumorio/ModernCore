// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <windows.h>

namespace mc::gfx {

inline int DecodeSampTextWithCodePage(const char *text, int bytes, UINT codePage, wchar_t *out, int capacity)
{
	return MultiByteToWideChar(codePage, 0, text, bytes, out, capacity);
}

inline int DecodeSampText(const char *text, int bytes, wchar_t *out, int capacity)
{
	// SA-MP passes native ANSI byte strings to ID3DXFont::DrawTextA using the active Windows code page
	// (CP_ACP: 936 GBK, 950 Big5, 932 Shift-JIS, 1251 Cyrillic, 1252 Western, or 65001 if UTF-8 locale).
	// Probing CP_UTF8 before CP_ACP corrupts valid ANSI/DBCS strings whose bytes happen to form valid
	// UTF-8 sequences (e.g. GBK "沙漠之鹰" -> "ɳĮ֮ӥ", "C4炸药" -> "C4ըҩ", #516).
	return DecodeSampTextWithCodePage(text, bytes, CP_ACP, out, capacity);
}

} // namespace mc::gfx
