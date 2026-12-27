// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "gfx/d3d11_device9.h"
#include <cstdio>
#include <cstring>
#include <limits>

namespace mc::gfx {
class WorldTextDevice {
public:
	bool IsRenderingToMainTarget() const { return true; }
	uint64_t frame = 1;
	uint32_t hpSubmitted = 0;
	uint64_t CurrentFrameId() const { return frame; }
	uint32_t CurrentFrameSeq() const { return static_cast<uint32_t>(frame); }
	bool GetLast3DEyePos(float *) const { return true; }
	WorldTextAnchor *GetSubmittedWorldTextSlice(uint32_t, uint32_t &) { return nullptr; }
	uint32_t SubmitWorldTextBatch(const WorldTextAnchor *anchors, uint32_t count,
	                             const char *labelText = nullptr, uint32_t labelTextBytes = 0u)
	{
		if (count && (anchors[0].flags & kWorldTextFlagHealthBar)) {
			hpSubmitted += count;
			return UINT32_MAX;
		}
		if (count == 1u) {
			if (labelText)
				copied = labelTextBytes == sizeof(text) && memcmp(labelText, text, sizeof(text)) == 0;
			else
				copied = strcmp(anchors[0].text, text) == 0;
		}
		if (count == 2u && labelText && labelTextBytes == 2u * sizeof(text)) {
			packed = anchors[0].labelTextOffset == 0 && anchors[1].labelTextOffset == sizeof(text) &&
			         memcmp(labelText, text, sizeof(text)) == 0 && memcmp(labelText + sizeof(text), text, sizeof(text)) == 0;
		}
		return UINT32_MAX;
	}
	char text[4096]{};
	bool copied = false;
	bool packed = false;
};
}

#define ProxyD3D11Device9 WorldTextDevice
#include "../src/retained/world_text_bridge.cpp"
#undef ProxyD3D11Device9

namespace mc::retained {
MotionTracker::MotionTracker() = default;
MotionTracker &MotionTracker::Instance() { static MotionTracker mt; return mt; }
uint32_t MotionTracker::FindNearestMovingMotionIdByVelocity(float, float, float, float, float, float, float) const { return 0u; }
bool MotionTracker::GetDeltaNegPosAtPoint(uint32_t, const float[3], float[3]) const { return false; }
bool IsLocalVehicleMotionId(uint32_t) { return false; }
bool HasLocalLivePose() { return false; }
bool MatchLocalVehOccupantPoint(const float[3]) { return false; }
bool MatchLocalVehPoint(const float[3]) { return false; }
bool MatchLocalPedSimPoint(const float[3], bool, const float[3], uint8_t &) { return false; }
bool EvalLocalVehLiveDeltaForPoint(uint32_t, const float[3], int64_t, float[3]) { return false; }
bool EvalLocalPedLiveDeltaForPoint(uint32_t, uint32_t, const float[3], int64_t, float[3]) { return false; }
}

namespace mc {
Config g_cfg{};
bool g_isGta10Us = true;
bool IsGta10US() { return g_isGta10Us; }
uint32_t GetMaxFps() { return 0u; }
const SampInfo &ScanSampModule() { static SampInfo info{}; return info; }
DegradeLevel SentinelLevel() { return DegradeLevel::kL5FullUltra; }
void SentinelPromoteToL5() {}
void SentinelStepDown(const char *) {}
const EnvInfo &SentinelEnv() { static EnvInfo env{}; return env; }
void LogInfo(const char *, ...) {}
void LogWarn(const char *, ...) {}
bool PatchTrampoline(uintptr_t, size_t, const uint8_t *, void *, void **, const char *) { return false; }
}

namespace mc::sim {
void PureStaticLosQueryBatch(const float *, const LosRayInput *, uint32_t count, uint8_t *visible)
{
	memset(visible, 1, count);
	if (count == 4u) visible[0] = visible[2] = 0;
}
}

namespace {
unsigned nativeTagBegins, nativeHealthDraws;
void __fastcall NativeTagBegin(void *, void *) { ++nativeTagBegins; }
void __fastcall NativeHealthDraw(void *, void *, const float *, float hp, float armor, float dist)
{
	if (hp == 73.0f && armor == 15.0f && dist == 5.0f) ++nativeHealthDraws;
}

bool CheckOptionalHooks(mc::gfx::WorldTextDevice &dev)
{
	using namespace mc::retained;
	const float pos[3]{1.0f, 2.0f, 3.0f};
	mc::g_cfg.worldTextGpu = true;
	g_installed = true;
	g_origTagBegin = &NativeTagBegin;
	g_origHealthBarDraw = &NativeHealthDraw;
	bool ok = true;
	for (unsigned mask = 0; mask < 4; ++mask) {
		DetachWorldTextDevice();
		g_dev = &dev;
		g_hasNameTags = (mask & 1u) != 0;
		g_hasHealthBars = (mask & 2u) != 0;
		nativeTagBegins = nativeHealthDraws = 0;
		hkTagBegin(nullptr, nullptr);
		hkHealthBarDraw(nullptr, nullptr, pos, 73.0f, 15.0f, 5.0f);
		if (nativeTagBegins != unsigned(!g_hasNameTags) || g_inTagPass != g_hasNameTags ||
		    nativeHealthDraws != unsigned(!g_hasHealthBars) || g_hpStage.count != unsigned(g_hasHealthBars) ||
		    (g_hpStage.count && g_hpStaged[0].health != 73.0f)) {
			std::printf("World text hooks mask=%u native begin=%u native HP=%u staged HP=%u\n",
			            mask, nativeTagBegins, nativeHealthDraws, g_hpStage.count);
			ok = false;
		}
	}
	// The final mask left one bar staged. Skip End and advance to a client that never ends the pass.
	for (unsigned i = 0; i < 2; ++i) {
		++dev.frame;
		hkHealthBarDraw(nullptr, nullptr, pos, 73.0f, 15.0f, 5.0f);
	}
	hkHealthBarEnd(nullptr, nullptr);
	if (nativeHealthDraws != 2 || dev.hpSubmitted || g_hpStage.count) {
		puts("Missed End lost bars or leaked a stale submission");
		ok = false;
	}
	++dev.frame;
	for (uint32_t i = 0; i <= kMaxAnchors; ++i)
		hkHealthBarDraw(nullptr, nullptr, pos, 73.0f, 15.0f, 5.0f);
	hkHealthBarEnd(nullptr, nullptr);
	if (nativeHealthDraws != 3 || dev.hpSubmitted != kMaxAnchors) {
		puts("A live full batch was overwritten or lost");
		ok = false;
	}
	ShutdownWorldTextL5();
	return ok;
}
}

int main()
{
	mc::gfx::WorldTextDevice dev{};
	memset(dev.text, 'A', sizeof(dev.text) - 1u);
	dev.text[sizeof(dev.text) - 2u] = 'Z';
	mc::retained::g_dev = &dev;
	const float pos[3]{};
	mc::retained::StageLabelSeh(pos, dev.text, 0xFFFFFFFFu, 1, 0u);
	mc::retained::FlushLabelsSeh();
	if (!dev.copied) {
		std::fputs("World text capture lost the tail of the label\n", stderr);
		return 1;
	}
	mc::retained::g_labelCount = 0;
	memcpy(dev.text, "\xCF\xF0\xE8\xE2\xE5\xF2{00FF00}\r\n", 16u);
	for (unsigned i = 0; i < 4; ++i)
		mc::retained::StageLabelSeh(pos, dev.text, 0xFFFFFFFFu, 1, 0u);
	mc::retained::FlushLabelsSeh();
	if (!dev.packed) {
		std::fputs("Hidden labels consumed frame arena bytes or visible text has stale offsets\n", stderr);
		return 1;
	}
	if (!CheckOptionalHooks(dev)) return 1;
	// Non-1.0US executables must stay at L4 so native samp.dll handles 3D label LOS.
	{
		mc::g_cfg.worldTextGpu = true;
		mc::g_isGta10Us = false;
		mc::retained::g_scanAttempted = false;
		if (mc::retained::TryActivateWorldTextL5(&dev)) {
			std::fputs("TryActivateWorldTextL5 activated on non-1.0US executable\n", stderr);
			return 1;
		}
		mc::g_isGta10Us = true;
		mc::retained::g_scanAttempted = false;
	}
	// Behavioral Issue #19 verification: StageHealthBarSeh must stage 0.0f / -0.0f HP bars (alive player with 0 < HP < 1)
	// and reject negative / NaN / Inf values without relying on source-text greps.
	{
		using namespace mc::retained;
		g_dev = &dev;
		g_hpStage.count = 0u;
		const float p[3]{ 1.0f, 2.0f, 3.0f };
		StageHealthBarSeh(p, 0.0f, 0.0f, 5.0f);
		if (g_hpStage.count != 1u || g_hpStaged[0].health != 0.0f) {
			std::fputs("StageHealthBarSeh dropped valid 0.0f HP bar\n", stderr);
			return 1;
		}
		StageHealthBarSeh(p, -0.0f, 25.0f, 5.0f);
		if (g_hpStage.count != 2u || g_hpStaged[1].armor != 25.0f) {
			std::fputs("StageHealthBarSeh dropped valid -0.0f HP bar\n", stderr);
			return 1;
		}
		const float badValues[] = {
			-0.001f, -1.0f,
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::infinity(),
			-std::numeric_limits<float>::infinity(),
		};
		for (float bad : badValues) {
			StageHealthBarSeh(p, bad, 50.0f, 5.0f);
			if (g_hpStage.count != 2u) {
				std::fputs("StageHealthBarSeh accepted invalid negative/NaN/Inf HP bar\n", stderr);
				return 1;
			}
		}
		g_hpStage.count = 0u;
	}
	std::puts("world_text_label_capture: PASS");
}
