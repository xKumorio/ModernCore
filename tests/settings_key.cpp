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
#include "core/config.cpp"
#include <initializer_list>

static int failures;
static void Check(bool ok, const char *message)
{
	if (ok) return;
	++failures;
	printf("FAIL %s\n", message);
}

int main()
{
	using namespace mc;
	char tmp[MAX_PATH]{};
	if (!GetTempPathA(MAX_PATH, tmp) || !GetTempFileNameA(tmp, "mck", 0, g_iniPath)) return 2;
	struct Cleanup { ~Cleanup() { DeleteFileA(g_iniPath); } } cleanup;

	for (uint32_t key = 0; key <= 254; ++key) {
		char text[16]{};
		FormatVkName(key, text, sizeof(text));
		if (ParseKeyNameToVk(text) != key) {
			printf("FAIL key %u (%s)\n", key, text);
			++failures;
		}
	}
	Check(ParseKeyNameToVk("0") == 0u, "legacy disabled binding");
	for (uint32_t key : { static_cast<uint32_t>('0'), static_cast<uint32_t>(VK_NUMPAD0), 0u }) {
		const uint32_t single[1] = { key };
		SetHudToggleCombo(single, key ? 1u : 0u);
		SaveConfig();
		LoadConfig();
		Check(g_cfg.hudToggleVk == key, "binding changed on reload");
		Check(g_cfg.hudToggleVkCount == (key ? 1u : 0u), "single key count changed on reload");
	}

	// 2-key and 3-key combinations: parse, normalize, save and reload round-trip.
	struct ComboCase { const char *input; uint8_t count; uint32_t vks[3]; const char *canonical; };
	const ComboCase combos[] = {
		{ "CTRL+M", 2u, { VK_CONTROL, 'M', 0u }, "CTRL+M" },
		{ "m + ctrl", 2u, { VK_CONTROL, 'M', 0u }, "CTRL+M" },
		{ "ALT+SHIFT+F12", 3u, { VK_SHIFT, VK_MENU, VK_F12 }, "SHIFT+ALT+F12" },
		{ "CTRL+SHIFT+F12", 3u, { VK_CONTROL, VK_SHIFT, VK_F12 }, "CTRL+SHIFT+F12" },
		{ "Q+W+E", 3u, { 'Q', 'W', 'E' }, "Q+W+E" },
		{ "CTRL+NUM+", 2u, { VK_CONTROL, VK_ADD, 0u }, "CTRL+NUM+" },
		{ "CTRL+PLUS", 2u, { VK_CONTROL, VK_OEM_PLUS, 0u }, "CTRL+PLUS" },
		{ "CTRL+CTRL+F10", 2u, { VK_CONTROL, VK_F10, 0u }, "CTRL+F10" },
		{ "CTRL+0", 2u, { VK_CONTROL, '0', 0u }, "CTRL+0x30" },
		// A typo must give the default key, never a different shortcut.
		{ "F1O", 1u, { VK_F12, 0u, 0u }, "F12" },
		{ "CTRL+F1O", 1u, { VK_F12, 0u, 0u }, "F12" },
		{ "CTRL+HOEM", 1u, { VK_F12, 0u, 0u }, "F12" },
		{ "CTRL+NONE", 1u, { VK_F12, 0u, 0u }, "F12" },
	};
	for (const auto &c : combos) {
		uint32_t parsed[3]{};
		const uint8_t cnt = ParseKeyComboToVks(c.input, parsed);
		Check(cnt == c.count, c.input);
		for (uint8_t i = 0u; i < 3u; ++i) Check(parsed[i] == c.vks[i], c.canonical);
		SetHudToggleCombo(parsed, cnt);
		Check(strcmp(g_cfg.hudToggleKeyName, c.canonical) == 0, c.canonical);
		SaveConfig();
		LoadConfig();
		Check(g_cfg.hudToggleVkCount == c.count, "combo count lost on reload");
		Check(strcmp(g_cfg.hudToggleKeyName, c.canonical) == 0, "combo name changed on reload");
		for (uint8_t i = 0u; i < 3u; ++i) Check(g_cfg.hudToggleVks[i] == c.vks[i], "combo vk changed on reload");
	}
	Check(NormalizeComboVk(VK_LCONTROL) == VK_CONTROL && NormalizeComboVk(VK_RSHIFT) == VK_SHIFT &&
	      NormalizeComboVk(VK_LMENU) == VK_MENU, "modifier side normalization");
	printf("Menu key failures=%d\n", failures);
	return failures != 0;
}
