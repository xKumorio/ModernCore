// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "fx_parent_lifetime.h"
#include "../core/gta_addrs.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/rw_types.h"
#include <cstring>

namespace mc::sim {
namespace {

struct FxSystem {
	FxSystem *previous, *next;
	void *blueprint;
	rw::RwMatrix *parent;
	rw::RwMatrix offset;
	uint8_t fields[18];
	uint8_t flags;
};
static_assert(offsetof(FxSystem, parent) == 0x0c && offsetof(FxSystem, flags) == 0x62);

struct FxSystems {
	FxSystem *first, *last;
	int32_t count;
};

constexpr uint8_t kOwnsParentMatrix = 1u;
using DeleteObject = void(__thiscall *)(void *);
using FindSkinHierarchy = const rw::RpHAnimHierarchy *(__cdecl *)(const rw::RwObject *);
using CreateMatrix = rw::RwMatrix *(__cdecl *)();
using MultiplyMatrix = rw::RwMatrix *(__cdecl *)(rw::RwMatrix *, const rw::RwMatrix *, const rw::RwMatrix *);
DeleteObject g_originalDelete = nullptr; // Published before the entry detour is installed.

bool IsParentBone(const rw::RwMatrix *matrix, const rw::RpHAnimHierarchy *hierarchy)
{
	if (!hierarchy || !hierarchy->pMatrixArray || hierarchy->numNodes <= 0) return false;
	const auto base = reinterpret_cast<uintptr_t>(hierarchy->pMatrixArray);
	const auto address = reinterpret_cast<uintptr_t>(matrix);
	if (address < base) return false;
	const auto offset = address - base;
	return offset % sizeof(*matrix) == 0 &&
	       offset / sizeof(*matrix) < static_cast<uint32_t>(hierarchy->numNodes);
}

void PreserveFxParents(const FxSystems &effects, const rw::RwFrame *frame, const rw::RpHAnimHierarchy *hierarchy,
                       CreateMatrix create, MultiplyMatrix multiply)
{
	auto *fx = effects.first;
	for (int32_t i = 0; fx && i < effects.count; ++i, fx = fx->next) {
		auto *parent = fx->parent;
		if (!parent || (fx->flags & kOwnsParentMatrix)) continue;
		const bool onFrame = frame && (parent == &frame->modelling || parent == &frame->ltm);
		if (!onFrame && !IsParentBone(parent, hierarchy)) continue;

		// Audio and particles can still use the effect after the entity releases its matrices.
		if (auto *copy = create()) {
			*copy = *parent;
			fx->parent = copy;
			fx->flags |= kOwnsParentMatrix;
		} else {
			// Keep the same world transform if RenderWare cannot allocate an owned matrix.
			rw::RwMatrix absolute{};
			multiply(&absolute, &fx->offset, parent);
			fx->offset = absolute;
			fx->parent = nullptr;
		}
	}
}

void __fastcall DeleteRwObjectWithFx(void *entity, void *)
{
	const auto &effects = *reinterpret_cast<const FxSystems *>(gta::kActiveFxSystems);
	if (entity && effects.first && effects.count > 0) {
		const auto *object = *reinterpret_cast<rw::RwObject *const *>(static_cast<const uint8_t *>(entity) + 0x18);
		if (object && (object->type == 1u || object->type == 2u)) {
			const auto *frame = static_cast<const rw::RwFrame *>(object->parent);
			const auto *hierarchy = object->type == 2u
				? reinterpret_cast<FindSkinHierarchy>(gta::kGetAnimHierarchyFromSkinClump)(object) : nullptr;
			PreserveFxParents(effects, frame, hierarchy, reinterpret_cast<CreateMatrix>(gta::kRwMatrixCreate),
			                  reinterpret_cast<MultiplyMatrix>(gta::kRwMatrixMultiply));
		}
	}
	g_originalDelete(entity);
}

bool Matches(uintptr_t address, const uint8_t (&signature)[8])
{
	uint8_t bytes[8]{};
	return SafeReadBytes(reinterpret_cast<const void *>(address), bytes, sizeof(bytes)) &&
	       memcmp(bytes, signature, sizeof(bytes)) == 0;
}

} // namespace

void InstallFxParentLifetimeFix()
{
	if (g_originalDelete || !IsGta10US()) return;
	constexpr uint8_t kDeleteSignature[] = {0x56, 0x8b, 0xf1, 0x57, 0x8b, 0x7e, 0x18};
	constexpr uint8_t kFxListSignature[8] = {0x57, 0x8d, 0x4b, 0x0c, 0xe8, 0x4e, 0xf6, 0xff};
	constexpr uint8_t kCopySignature[8] = {0x53, 0x56, 0x8b, 0xd9, 0x8b, 0x73, 0x0c, 0x57};
	constexpr uint8_t kHierarchySignature[8] = {0x51, 0x8b, 0x4c, 0x24, 0x08, 0x8d, 0x44, 0x24};
	constexpr uint8_t kCreateSignature[8] = {0xa1, 0x24, 0x7b, 0xc9, 0x00, 0x8b, 0x0d, 0xbc};
	if (!Matches(gta::kFxAddActiveSystem, kFxListSignature) || !Matches(gta::kFxCopyParentMatrix, kCopySignature) ||
	    !Matches(gta::kGetAnimHierarchyFromSkinClump, kHierarchySignature) || !Matches(gta::kRwMatrixCreate, kCreateSignature) ||
	    !IsReadableRange(reinterpret_cast<const void *>(gta::kActiveFxSystems), sizeof(FxSystems))) {
		LogInfo("FxParentLifetime: unsupported RenderWare layout");
		return;
	}
	if (!PatchTrampoline(gta::kEntityDeleteRwObject, sizeof(kDeleteSignature), kDeleteSignature,
	                     reinterpret_cast<void *>(&DeleteRwObjectWithFx), reinterpret_cast<void **>(&g_originalDelete),
	                     "FxParentLifetime (effect transforms before entity unload)")) {
		g_originalDelete = nullptr;
		LogInfo("FxParentLifetime: entity unload hook unavailable");
		return;
	}
	LogInfo("FxParentLifetime: preserving effect transforms before entity unload");
}

} // namespace mc::sim
