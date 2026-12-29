// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc {

inline constexpr uint32_t kLowVaSoftThresholdMB = 550u;
inline constexpr uint32_t kLowVaCritThresholdMB = 260u;

enum class DegradeLevel : uint32_t {
	kL1PassiveSafe     = 1, // Zero rendering/game hooks active
	kL2Passthrough     = 2, // Pure D3D11.1 passthrough + Flip + Glyph Atlas
	kL3CoupledRetained = 3, // + Leaf-Capture Retained Scene (M2+)
	kL4UniversalUltra  = 4, // + Decoupled Tick + 1000 Hz Camera (M4+)
	kL5FullUltra       = 5, // + Optional Tier-2 SA-MP 3D Anchors (M5+)
};

struct EnvInfo {
	bool     isGta10US     = false;
	bool     isLAA         = false;
	bool     hasLocalD3D9  = false;
	bool     hasArizona    = false;
	bool     hasAmazing    = false;
	bool     hasEvolve     = false;
	bool     hasCoherentUi = false;
	bool     hasFLA        = false;
	bool     hasModLoader  = false;
	bool     hasSAMPFUNCS  = false;
	bool     hasMoonLoader = false;
	bool     hasOBS        = false;
	uint32_t initFreeVaMB  = 0;
};

void         SentinelBootBegin();
void         SentinelSetPhase(const char *phase);
void         SentinelOnHealthyFrame();
void         SentinelPromoteToL5();
void         SentinelStepDown(const char *reason);
void         SentinelStepDownTo(DegradeLevel targetLevel, const char *reason);
void         SentinelDisableQuiet();
void         SentinelOnTdr();
uint32_t     SentinelQueryFreeVaMB();
[[nodiscard]] bool SentinelTakeVaTrimRequest(uint32_t &outFreeVaMB);
DegradeLevel SentinelLevel();
bool         SentinelHadPrevBootFail();
const char  *SentinelBootReason();
const EnvInfo &SentinelEnv();
void         SentinelShutdown();

} // namespace mc
