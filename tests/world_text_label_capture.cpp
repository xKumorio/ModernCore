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
static uint32_t g_stubMid = 0u;
static float    g_stubNeg[3]{};
static bool     g_stubLocalVeh = false;
MotionTracker::MotionTracker() = default;
MotionTracker &MotionTracker::Instance() { static MotionTracker mt; return mt; }
uint32_t MotionTracker::FindNearestMovingMotionIdByVelocity(float, float, float, float, float, float, float) const { return g_stubMid; }
bool MotionTracker::GetDeltaNegPosAtPoint(uint32_t mid, const float[3], float out[3]) const
{
	if (mid == 0u || mid != g_stubMid) return false;
	out[0] = g_stubNeg[0]; out[1] = g_stubNeg[1]; out[2] = g_stubNeg[2];
	return true;
}
bool IsLocalVehicleMotionId(uint32_t mid) { return g_stubLocalVeh && mid != 0u && mid == g_stubMid; }
bool HasLocalLivePose() { return g_stubLocalVeh; }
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
	// SA-MP /dl vehicle debug labels change Distance/Health/cPos/sPos every single frame and switch between
	// close and far formats: Pass 3 dynamic template hashing must track them across frames and lock local vehicle!
	{
		using namespace mc::retained;
		mc::g_cfg.cameraInterp = true;
		mc::g_cfg.simHz = 100u;
		g_dev = &dev;
		g_prevLabelCount = g_currLabelCount = 0u;
		g_prevLabelFrame = g_currLabelFrame = UINT64_MAX;
		g_stubMid = 55u;
		g_stubNeg[0] = -1.10f; g_stubNeg[1] = 0.0f; g_stubNeg[2] = 0.0f;
		g_stubLocalVeh = true;

		dev.frame = 100u;
		g_labelCount = 0u;
		const float p0[3]{ 100.0f, 200.0f, 15.0f };
		StageLabelSeh(p0, "[id: 42, type: 560 subtype: 1 Health: 1000.0 preloaded: 0]\nDistance: 5.23m\ncPos: 100.000,200.000,15.000", 0xFF99CCFFu, 1, 0u);
		FlushLabelsSeh();

		dev.frame = 101u;
		g_labelCount = 0u;
		const float p1[3]{ 101.10f, 200.0f, 15.0f };
		StageLabelSeh(p1, "[id: 42, type: 560 subtype: 1 Health: 998.5 preloaded: 0]\nDistance: 5.41m\ncPos: 101.100,200.000,15.000", 0xFF99CCFFu, 1, 0u);
		FlushLabelsSeh();
		if (fabsf(g_labelStaged[0].negDeltaPos[0] - (-1.10f)) > 1e-3f ||
		    (g_labelStaged[0].flags & mc::gfx::kWorldTextFlagLocalVeh) == 0u) {
			std::fputs("SA-MP /dl label failed dynamic motion match or LocalVeh lock\n", stderr);
			return 1;
		}

		// Close -> Far /dl format switch ("[id: 42, type: 560]\nDistance: 25.40m") stays locked via "[id: 42".
		dev.frame = 102u;
		g_labelCount = 0u;
		const float p2[3]{ 102.20f, 200.0f, 15.0f };
		StageLabelSeh(p2, "[id: 42, type: 560]\nDistance: 25.40m", 0xFF99CCFFu, 1, 0u);
		FlushLabelsSeh();
		if (fabsf(g_labelStaged[0].negDeltaPos[0] - (-1.10f)) > 1e-3f) {
			std::fputs("SA-MP /dl close->far format switch lost vehicle motion\n", stderr);
			return 1;
		}

		// Duplicate family 3D text moving 1.10 m/tick (> old 0.8 m cap) must still match without freezing!
		g_stubMid = 0u; g_stubLocalVeh = false;
		dev.frame = 110u;
		g_labelCount = 0u;
		const float fa0[3]{ 10.0f, 0.0f, 5.0f }, fb0[3]{ 30.0f, 0.0f, 5.0f };
		StageLabelSeh(fa0, "[E] THE INCIDENT Family", 0xFFFFFFFFu, 1, 0u);
		StageLabelSeh(fb0, "[E] THE INCIDENT Family", 0xFFFFFFFFu, 1, 0u);
		FlushLabelsSeh();
		dev.frame = 111u;
		g_labelCount = 0u;
		const float fa1[3]{ 11.10f, 0.0f, 5.0f }, fb1[3]{ 31.10f, 0.0f, 5.0f };
		StageLabelSeh(fa1, "[E] THE INCIDENT Family", 0xFFFFFFFFu, 1, 0u);
		StageLabelSeh(fb1, "[E] THE INCIDENT Family", 0xFFFFFFFFu, 1, 0u);
		FlushLabelsSeh();
		if (fabsf(g_labelStaged[0].negDeltaPos[0] - (-1.10f)) > 1e-3f ||
		    fabsf(g_labelStaged[1].negDeltaPos[0] - (-1.10f)) > 1e-3f) {
			std::fputs("Duplicate 150mph family 3D text froze instead of matching\n", stderr);
			return 1;
		}
	}
	std::puts("world_text_label_capture: PASS");
}
