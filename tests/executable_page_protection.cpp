// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/memory_protect.h"

#include <cstdio>
#include <initializer_list>

namespace {
int failures = 0;
void Check(bool condition, const char *what)
{
	if (!condition) {
		std::printf("FAIL %s\n", what);
		++failures;
	}
}
}

int main()
{
	// WinNT.h base protections: EXECUTE, EXECUTE_READ, EXECUTE_READWRITE, EXECUTE_WRITECOPY.
	for (const uint32_t prot : { 0x10u, 0x20u, 0x40u, 0x80u })
		Check(mc::IsExecutablePageProtection(prot), "an executable base protection is accepted");

	// PAGE_GUARD is a modifier above the base-protection byte, not part of that byte.
	for (const uint32_t prot : { 0x10u, 0x20u, 0x40u, 0x80u })
		Check(!mc::IsExecutablePageProtection(prot | 0x100u), "PAGE_GUARD is not a safe executable target");

	Check(!mc::IsExecutablePageProtection(0x01u), "PAGE_NOACCESS is rejected");
	Check(!mc::IsExecutablePageProtection(0x02u), "PAGE_READONLY is not executable");
	Check(!mc::IsExecutablePageProtection(0x04u), "PAGE_READWRITE is not executable");
	Check(!mc::IsExecutablePageProtection(0x08u), "PAGE_WRITECOPY is not executable");
	Check(mc::IsExecutablePageProtection(0x20u | 0x200u), "PAGE_NOCACHE does not hide the base protection");

	if (failures) std::printf("executable_page_protection: %d failures\n", failures);
	else std::printf("executable_page_protection: OK\n");
	return failures != 0;
}
