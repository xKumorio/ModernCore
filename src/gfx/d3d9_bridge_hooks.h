// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stddef.h>
#include <stdint.h>

// Naked-hook helpers for the D3D9 bottom-hook path, moved out of d3d9_bridge.cpp unchanged.
// tests/hook_chain_probe.cpp calls DescribeModuleAt and InlineJumpTarget by name.
namespace mc::gfx {

bool HookBottomAfterE9Frame(void *fnEntry, void *nakedStub, void **origOut);
bool HookBottomAfterE9Seh(void *fnEntry, void *nakedStub, void **origOut);
void DescribeModuleAt(uintptr_t addr, char *out, size_t cap);
uintptr_t InlineJumpTarget(uintptr_t at);

} // namespace mc::gfx
