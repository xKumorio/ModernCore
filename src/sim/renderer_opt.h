// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::sim {

// 0x554992 sends occluded entities through the ordinary queue even in a near or forward sector.
inline bool ShouldRequestSectorModel(bool nearOrFacing, bool loaded, bool occluded,
                                     uint8_t &loadingPriority, int32_t pending)
{
	if (nearOrFacing && (loaded || !occluded)) {
		if (!loaded) loadingPriority = 1u;
		return true;
	}
	return !loadingPriority || pending < 1;
}

// GTA SA 1.0 US CEntity::m_pRwObject and CBaseModelInfo::m_pRwObject. An uninstanced
// model can still be rendered immediately if its shared geometry is already resident.
inline bool ReplayEntityResident(const uint8_t *entity, int id, void *const *models, int32_t count,
                                 const void *activeTable, int32_t minId = 0)
{
	if (*reinterpret_cast<void *const *>(entity + 0x18)) return true;
	// The capacity probe and sector scan read different instructions, which can be patched independently.
	if (!models || models != activeTable || id == -1 || id < minId || id == 0xFFFF || id >= count) return false;
	const auto *mi = static_cast<const uint8_t *>(models[id]);
	return reinterpret_cast<uintptr_t>(mi) >= 0x10000u && *reinterpret_cast<void *const *>(mi + 0x1C);
}

// Replay needs a wider draw list, but a synchronous load can drain every speculative request.
template <typename Check>
inline bool InStreamingView(bool &wideScan, bool &widePhase, Check onScreen)
{
	const bool scan = wideScan, phase = widePhase;
	wideScan = widePhase = false;
	const bool visible = onScreen();
	wideScan = scan;
	widePhase = phase;
	return visible;
}

// Runs the final 3D effects pass with widePhase intact, then ends the wide replay frustum before
// Render2dStuff() and EndScene() so 2D HUD / nametag visibility checks (e.g. samp.dll CPlayerTags
// calling CEntity::GetIsOnScreen) never report behind-camera peds as on-screen (#462).
template <typename RenderEffectsFn>
inline void FinishWidePhaseAfterEffects(bool &widePhase, RenderEffectsFn renderEffects)
{
	renderEffects();
	widePhase = false;
}

// samp.dll hooks CRenderer::AddEntityToRenderList, drops server objects there and pre-renders them itself, but only
// while they are inside the real frustum. An object kept only by the replay guard then gets no PreRender at all and
// its 2dfx lights go out. Returns true when the caller has to treat such an object as off-screen, like vanilla does.
template <typename Add, typename Listed, typename OnScreen>
inline bool AddOrKeepOffscreen(bool hasPreRenderEffects, Add add, Listed listed, OnScreen onScreen)
{
	if (!hasPreRenderEffects) {
		add();
		return false;
	}
	const auto before = listed();
	add();
	return listed() == before && !onScreen();
}

// Ordinary map requests are consumed on a later streaming tick. A client 038B inside
// the current draw would drain them synchronously along with its own urgent requests.
struct SectorHandoff {
	static constexpr unsigned kCapacity = 256;
	uint16_t models[kCapacity];
	unsigned count = 0;
	bool overflow = false;

	int32_t Pending(int32_t queued) const
	{
		return !queued && count ? 1 : queued;
	}

	template <typename Request>
	void Flush(Request request)
	{
		const auto n = count;
		count = 0;
		for (unsigned i = 0; i < n; ++i) request(models[i], 0);
	}

	template <typename Request>
	bool Hold(int id, unsigned type, unsigned state, Request request)
	{
		// Only unloaded buildings and dummies. Existing priority, residency and script requests stay native.
		if (overflow || state || (type != 1 && type != 5) || id < 0 || id >= 0xFFFF) return false;
		if (count == kCapacity) {
			overflow = true;
			Flush(request);
			return false;
		}
		models[count++] = static_cast<uint16_t>(id);
		return true;
	}
};
inline thread_local SectorHandoff *g_sectorHandoff = nullptr; // [SimThread] Scoped to one outer idle call.

// Recognizes a 18-byte `cmp byte ptr [flag], 0; jne +6; jmp dword ptr [slot]; xor eax, eax; ret` wrapper
// around CVisibilityPlugins::InsertEntityIntoSortedList (e.g. arizona.asi+0x1CDF0) so RendererOpt can chain
// safely without bypassing the external module's offscreen skip toggle (#390502).
inline bool MatchBoolSkipInsertWrapper(const uint8_t bytes[18], uintptr_t &outFlagAddr, uintptr_t &outOrigSlot) noexcept
{
	if (!bytes) return false;
	if (bytes[0] != 0x80u || bytes[1] != 0x3Du || bytes[6] != 0x00u ||
	    bytes[7] != 0x75u || bytes[8] != 0x06u ||
	    bytes[9] != 0xFFu || bytes[10] != 0x25u ||
	    bytes[15] != 0x33u || bytes[16] != 0xC0u || bytes[17] != 0xC3u)
		return false;
	const uint32_t flag = static_cast<uint32_t>(bytes[2]) | (static_cast<uint32_t>(bytes[3]) << 8u) |
	                      (static_cast<uint32_t>(bytes[4]) << 16u) | (static_cast<uint32_t>(bytes[5]) << 24u);
	const uint32_t slot = static_cast<uint32_t>(bytes[11]) | (static_cast<uint32_t>(bytes[12]) << 8u) |
	                      (static_cast<uint32_t>(bytes[13]) << 16u) | (static_cast<uint32_t>(bytes[14]) << 24u);
	if (flag < 0x10000u || slot < 0x10000u) return false;
	outFlagAddr = static_cast<uintptr_t>(flag);
	outOrigSlot = static_cast<uintptr_t>(slot);
	return true;
}

// True when a module owner label returned by AppendModForAddr refers strictly to samp.dll.
// Only samp.dll's CObject-only hook at 0x00734570 is safe to bypass for non-CObjects (#339).
inline bool IsSampInsertHookOwner(const char *owner) noexcept
{
	if (!owner) return false;
	for (const char *p = owner; *p; ++p) {
		if (p != owner && p[-1] != '(' && p[-1] != ' ' && p[-1] != '\\' && p[-1] != '/')
			continue;
		auto low = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c; };
		if (low(p[0]) == 's' && low(p[1]) == 'a' && low(p[2]) == 'm' && low(p[3]) == 'p' &&
		    p[4] == '.' && low(p[5]) == 'd' && low(p[6]) == 'l' && low(p[7]) == 'l' &&
		    (p[8] == '\0' || p[8] == '+' || p[8] == ' '))
			return true;
	}
	return false;
}

// True when bypassing 0x00734570 at its 4 GTA call sites is both beneficial and safe (#339):
// only when 0x00734570 already has samp.dll's 7B SMC entry jump. When 0x00734570 is stock at
// byte 0, there is no entry SMC hook to avoid (and mid-function patches at +0x0C..+0x7C or
// external call-site wrappers like arizona.asi+0x1CDF0 stay 100% intact while still hitting our
// 0x00733910 HkInsertSorted hook).
inline bool ShouldBypassInsertEntityTarget(bool isStockHead, bool isJump, const char *owner) noexcept
{
	return !isStockHead && isJump && IsSampInsertHookOwner(owner);
}

// Installs SSE2 CCamera::IsSphereVisible, FLA-safe fused CEntity::GetIsOnScreen,
// prefetched trig-free CRenderer::ScanSectorList / ScanBigBuildingList / SetupBigBuildingVisibility,
// and finger-indexed CLinkList<AlphaObjectInfo>::InsertSorted (0x733910).
void  InstallRendererOpt(bool retainedReady = true);
void  SetRendererOptWidePhase(bool active);
int   InstallRendererPreAndInsertOpt(uintptr_t modelInfoPtrs, bool unsignedId, void *insertSortedFn);
void *GrowAlphaLinkFreeList(void *listVoid);

} // namespace mc::sim
