// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/sim/ped_col_light.cpp"

#include <cstdio>

namespace {
int g_installs = 0;
bool g_rolledBack = false;
bool g_invalidProbe = false;
} // namespace

namespace mc {

void LogInfo(const char *, ...) {}
void LogWarn(const char *, ...) {}
bool IsGta10US() { return true; }
bool ValidateJumpChainExecutable(void *, uintptr_t *) { return true; }

bool SafeReadBytes(const void *site, void *data, size_t size)
{
	uint8_t bytes[8] = {0x0f, 0xb6, 0x84, 0x24, 0x89, 0, 0, 0};
	if (size != sizeof(bytes)) return false;
	if (reinterpret_cast<uintptr_t>(site) == gta::kPedGroundColLitLerp) {
		bytes[0] = 0xe9;
	} else if (g_invalidProbe) {
		bytes[0] = 0xcc;
	}
	memcpy(data, bytes, size);
	return true;
}

bool PatchTrampoline(uintptr_t address, size_t, const uint8_t *, void *, void **resume, const char *)
{
	++g_installs;
	if (address != gta::kPedGroundColLitLerp) return false;
	*resume = reinterpret_cast<void *>(address + 128u);
	return true;
}

bool PatchBytes(uintptr_t address, const void *expected, const void *restore, size_t count)
{
	g_rolledBack = address == gta::kPedGroundColLitLerp && expected && count == 5u &&
	               *static_cast<const uint8_t *>(restore) == 0xe9;
	return g_rolledBack;
}

} // namespace mc

namespace mc::sim {

// Build a local CPed contact frame without touching a game process.
__declspec(naked) unsigned __cdecl ReadContact(unsigned, unsigned, const void *)
{
	__asm {
		push esi
		sub esp, 0x90
		mov esi, [esp + 0xa0]
		mov al, [esp + 0x98]
		mov [esp + 0x87], al
		mov al, [esp + 0x9c]
		mov [esp + 0x89], al
		mov byte ptr [esp + 0x88], 0x55
		call PrepareRailContact
		movzx eax, word ptr [esp + 0x88]
		add esp, 0x90
		pop esi
		ret
	}
}
} // namespace mc::sim

int main()
{
	float ped[0x130 / sizeof(float)]{};
	ped[0x12c / sizeof(float)] = 0.3f;
	if (mc::sim::ReadContact(178, 0x0c, ped) != 0x9c55 ||
	    mc::sim::ReadContact(0, 0x0c, ped) != 0x0c55 ||
	    mc::sim::ReadContact(178, 0x30, ped) != 0x3055 ||
	    mc::sim::ReadContact(178, 0x8c, ped) != 0x8c55) return 1;

	g_invalidProbe = true;
	if (mc::sim::InstallPedNoColLightFix() || g_installs) return 2;
	g_invalidProbe = false;
	if (mc::sim::InstallPedNoColLightFix() || g_installs != 2 || !g_rolledBack) return 3;
	if (mc::sim::InstallPedNoColLightFix() || g_installs != 4) return 4;
	puts("Ped rail contact: x86 frame, validation and rollback passed");
	return 0;
}
