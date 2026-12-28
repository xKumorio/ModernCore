// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "world_text_bridge.h"
#include "motion_tracker.h"
#include "stage_counter.h"
#include "../core/config.h"
#include "../core/log.h"
#include "../core/patch.h"
#include "../core/samp_detect.h"
#include "../core/sentinel.h"
#include "../gfx/d3d11_device9.h"
#include "../gfx/world_text_gpu.h"
#include "../sim/static_los.h"

#include <math.h>
#include <string.h>
#include <windows.h>

namespace mc::retained {

namespace {

constexpr uint32_t kMaxAnchors = 2048u;

using VoidThisFn     = void(__fastcall *)(void *self, void *edx);
using LabelDrawFn    = void(__fastcall *)(void *self, void *edx, const float *pos, const char *text,
                                          uint32_t color, int shadow, uint8_t testLos);
using NameTagDrawFn  = void(__fastcall *)(void *self, void *edx, const float *pos, const char *text,
                                          uint32_t color, float dist, int bDrawStatus, int status);
using HealthBarDrawFn = void(__fastcall *)(void *self, void *edx, const float *pos, float health, float armor, float dist);

gfx::ProxyD3D11Device9 *g_dev            = nullptr;
bool                    g_installed      = false;
bool                    g_scanAttempted  = false;
bool                    g_hasNameTags    = false;
bool                    g_hasHealthBars  = false;

VoidThisFn              g_origLabelBegin = nullptr;
VoidThisFn              g_origLabelEnd   = nullptr;
LabelDrawFn             g_origLabelDraw  = nullptr;

VoidThisFn              g_origTagBegin      = nullptr;
VoidThisFn              g_origTagEnd        = nullptr;
NameTagDrawFn           g_origTagDraw       = nullptr;
HealthBarDrawFn         g_origHealthBarDraw = nullptr;
VoidThisFn              g_origHealthBarEnd  = nullptr;

// Pre-allocated flat staging buffers (zero per-frame heap allocations on SimThread).
gfx::WorldTextAnchor    g_labelStaged[kMaxAnchors]{};
char                    g_labelText[kMaxAnchors * gfx::kWorldLabelTextCapacity]{}; // [SimThread]
uint32_t                g_labelTextBytes = 0u; // [SimThread]
sim::LosRayInput        g_labelRays[kMaxAnchors]{};
uint8_t                 g_labelVis[kMaxAnchors]{};
uint32_t                g_labelCount     = 0;
bool                    g_inLabelPass    = false;

gfx::WorldTextAnchor    g_tagStaged[kMaxAnchors]{};
float                   g_tagRawPos[kMaxAnchors][3]{};
uint32_t                g_tagCount       = 0;
bool                    g_inTagPass      = false;

gfx::WorldTextAnchor    g_hpStaged[kMaxAnchors]{};
float                   g_hpRawPos[kMaxAnchors][3]{};
StageCounter            g_hpStage{0u, kMaxAnchors};
float                   g_labelRawPos[kMaxAnchors][3]{};

struct RecentTagMotion {
	float    pos[3]{};
	float    negDelta[3]{};
	float    prevNegDelta[3]{};
	uint32_t motionId     = 0u;
	bool     hasPrevDelta = false;
};
RecentTagMotion         g_recentTags[kMaxAnchors]{};
uint32_t                g_recentTagCount = 0;
uint64_t                g_recentTagFrame = UINT64_MAX;

constexpr uint32_t      kMaxHpTrack = 512u;
struct HpTrackPos {
	float    pos[3]{};
	float    prevNegDelta[3]{};
	uint64_t frameId      = UINT64_MAX;
	bool     used         = false;
	bool     hasPrevDelta = false;
};
HpTrackPos              g_hpPrev[kMaxHpTrack]{};
uint32_t                g_hpPrevCount = 0;
uint64_t                g_hpPrevFrame = UINT64_MAX;
HpTrackPos              g_hpCurr[kMaxHpTrack]{};
uint32_t                g_hpCurrCount = 0;
uint64_t                g_hpCurrFrame = UINT64_MAX;

struct AnchorPrevEntry {
	uint64_t hash       = 0;
	uint64_t structHash = 0;
	uint32_t color      = 0;
	float    pos[3]{};
	float    prevNegDelta[3]{};
	bool     used         = false;
	bool     hasPrevDelta = false;
};
AnchorPrevEntry         g_prevLabels[kMaxAnchors]{};
uint32_t                g_prevLabelCount = 0;
uint64_t                g_prevLabelFrame = UINT64_MAX;
AnchorPrevEntry         g_currLabels[kMaxAnchors]{};
uint32_t                g_currLabelCount = 0;
uint64_t                g_currLabelFrame = UINT64_MAX;

AnchorPrevEntry         g_prevTags[kMaxAnchors]{};
uint32_t                g_prevTagCount   = 0;
uint64_t                g_prevTagFrame   = UINT64_MAX;
AnchorPrevEntry         g_currTags[kMaxAnchors]{};
uint32_t                g_currTagCount   = 0;
uint64_t                g_currTagFrame   = UINT64_MAX;

uint64_t                g_tmpHashes[kMaxAnchors]{};
uint64_t                g_tmpStructHashes[kMaxAnchors]{};
uint8_t                 g_tmpMatched[kMaxAnchors]{};
uint32_t                g_tmpMotionIds[kMaxAnchors]{};

struct AnchorCarryMeta {
	float    prevNegDelta[3]{};
	uint16_t currIdx      = 0xFFFFu;
	uint8_t  streamKind   = 0; // 0=label, 1=tag, 2=hp
	uint8_t  hasPrevDelta = 0;
};
struct SubmittedWtBatch {
	uint32_t sliceIdx = UINT32_MAX;
	uint32_t metaOff  = 0;
	uint32_t count    = 0;
};
constexpr uint32_t      kMaxFrameWtBatches = 512u;
constexpr uint32_t      kMaxFrameWtMetas   = 4096u;
AnchorCarryMeta         g_tmpCarry[kMaxAnchors]{};
SubmittedWtBatch        g_wtFrameBatches[kMaxFrameWtBatches]{};
uint32_t                g_wtFrameBatchCount = 0;
AnchorCarryMeta         g_wtFrameMetas[kMaxFrameWtMetas]{};
uint32_t                g_wtFrameMetaCount  = 0;
uint64_t                g_wtFramePatchId    = UINT64_MAX;

void RecordSubmittedWtBatch(uint64_t cf, uint32_t sliceIdx, const AnchorCarryMeta *meta, uint32_t count)
{
	if (sliceIdx == UINT32_MAX || count == 0u) return;
	if (g_wtFramePatchId != cf) {
		g_wtFramePatchId    = cf;
		g_wtFrameBatchCount = 0u;
		g_wtFrameMetaCount  = 0u;
	}
	if (g_wtFrameBatchCount < kMaxFrameWtBatches && g_wtFrameMetaCount + count <= kMaxFrameWtMetas) {
		const uint32_t off = g_wtFrameMetaCount;
		memcpy(&g_wtFrameMetas[off], meta, sizeof(AnchorCarryMeta) * count);
		g_wtFrameMetaCount += count;
		g_wtFrameBatches[g_wtFrameBatchCount++] = { sliceIdx, off, count };
	}
}

uint64_t HashAnchorKey(const char *text, bool isTag)
{
	uint64_t h = isTag ? 14695981039346656037ull : 1099511628211ull;
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
		h ^= static_cast<uint64_t>(*p);
		h *= 1099511628211ull;
	}
	return h ? h : 1ull;
}

// Frame-invariant identity hash for dynamic 3D labels whose numbers change every tick:
// - SA-MP /dl vehicle debug labels ("[id: %d, type: %d...]\nDistance: %.2fm\ncPos: ...") hash their unique "[id: <N>" prefix
//   so close <-> far format switches and moving coordinates stay 1-to-1 locked to the exact vehicle.
// - Other live numeric labels (timers, speedometers, live HP/distance) normalize numeric runs to '#'.
uint64_t HashDynamicTemplateKey(const char *text, bool isTag)
{
	if (!text) return 1ull;
	uint64_t h = isTag ? 0x9E3779B97F4A7C15ull : 0x517CC1B727220A95ull;
	if (!isTag && text[0] == '[' && text[1] == 'i' && text[2] == 'd' && text[3] == ':' && text[4] == ' ') {
		for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p && *p != ',' && *p != ']' && *p != '\n'; ++p) {
			h ^= static_cast<uint64_t>(*p);
			h *= 1099511628211ull;
		}
		return h ? h : 1ull;
	}
	bool inNum = false;
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p) {
		const unsigned char ch = *p;
		const bool isDig = (ch >= '0' && ch <= '9');
		const bool isNumPart = isDig || ((ch == '.' || ch == '-') && p[1] >= '0' && p[1] <= '9');
		if (isNumPart) {
			if (!inNum) {
				h ^= static_cast<uint64_t>('#');
				h *= 1099511628211ull;
				inNum = true;
			}
			continue;
		}
		inNum = false;
		h ^= static_cast<uint64_t>(ch);
		h *= 1099511628211ull;
	}
	return h ? h : 1ull;
}

// Two-pass 1-to-1 bijective motion matcher:
// Prevents duplicate 3D text labels (e.g. multiple simultaneous "47" damage informers) from colliding on a single
// text-hash slot and teleporting/slingshotting across each other at 20 Hz!
void MatchBatchAnchorMotion(gfx::WorldTextAnchor *anchors, uint32_t count, bool isTag,
                            AnchorPrevEntry *prevArr, uint32_t &prevCount, uint64_t &prevFrame,
                            AnchorPrevEntry *currArr, uint32_t &currCount, uint64_t &currFrame)
{
	const uint64_t curFrame = g_dev ? g_dev->CurrentFrameId() : UINT64_MAX;
	// Rotate curr -> prev strictly ONCE per SimFrame so multiple Begin/End passes in the same frame
	// (e.g. CText3DLabels + CChatBubble + standalone CLabel::Draw) never clobber prevArr or disable interp!
	if (curFrame != UINT64_MAX && currFrame != curFrame) {
		if (currFrame + 1u == curFrame) {
			prevCount = currCount;
			prevFrame = currFrame;
			if (prevCount > 0u) {
				memcpy(prevArr, currArr, sizeof(AnchorPrevEntry) * prevCount);
				for (uint32_t j = 0; j < prevCount; ++j)
					prevArr[j].used = false;
			}
		} else {
			prevCount = 0u;
			prevFrame = UINT64_MAX;
		}
		currCount = 0u;
		currFrame = curFrame;
	}
	for (uint32_t i = 0; i < count; ++i) {
		anchors[i].negDeltaPos[0] = 0.0f;
		anchors[i].negDeltaPos[1] = 0.0f;
		anchors[i].negDeltaPos[2] = 0.0f;
		const char *text = isTag ? anchors[i].text : g_labelText + anchors[i].labelTextOffset;
		g_tmpHashes[i]       = HashAnchorKey(text, isTag);
		g_tmpStructHashes[i] = HashDynamicTemplateKey(text, isTag);
		g_tmpMatched[i]      = 0u;
		g_tmpMotionIds[i]    = 0u;
		g_tmpCarry[i]        = AnchorCarryMeta{};
		g_tmpCarry[i].streamKind = isTag ? 1u : 0u;
	}

	if (IsSubTickInterpActive() && g_dev && prevFrame + 1u == curFrame && prevCount > 0u) {

		// Pass 1: lock exact stationary labels (<= 1 mm) 1-to-1 so static duplicates (e.g. "47") never get stolen.
		for (uint32_t i = 0; i < count; ++i) {
			const uint64_t h = g_tmpHashes[i];
			const uint32_t c = anchors[i].color;
			int bestJ = -1;
			float bestD2 = 1e-6f;
			for (uint32_t j = 0; j < prevCount; ++j) {
				if (prevArr[j].used || prevArr[j].hash != h || prevArr[j].color != c) continue;
				const float dx = prevArr[j].pos[0] - anchors[i].pos[0];
				const float dy = prevArr[j].pos[1] - anchors[i].pos[1];
				const float dz = prevArr[j].pos[2] - anchors[i].pos[2];
				const float d2 = dx * dx + dy * dy + dz * dz;
				if (d2 <= bestD2) { bestD2 = d2; bestJ = static_cast<int>(j); }
			}
			if (bestJ >= 0) {
				prevArr[bestJ].used = true;
				g_tmpMatched[i]     = 1u;
			}
		}

		// Pass 2: bijective nearest-neighbor for moving labels (up to 4 m with velocity prediction on duplicate texts,
		// covering 150 mph family convoys like "[E] THE INCIDENT Family"; 12+ m on unique tags/labels).
		for (uint32_t i = 0; i < count; ++i) {
			g_tmpMotionIds[i] = 0u;
			if (g_tmpMatched[i]) continue;
			const uint64_t h = g_tmpHashes[i];
			const uint32_t c = anchors[i].color;
			uint32_t dupCnt = 0u;
			for (uint32_t k = 0; k < count; ++k) {
				if (g_tmpHashes[k] == h && ++dupCnt > 1u) break;
			}
			if (dupCnt <= 1u) {
				uint32_t prevDup = 0u;
				for (uint32_t j = 0; j < prevCount; ++j) {
					if (prevArr[j].hash == h && ++prevDup > 1u) { dupCnt = 2u; break; }
				}
			}
			const bool isDup = (dupCnt > 1u);
			const float frameMax = MotionTracker::Instance().FrameMaxDistSq();
			const float maxRawD2 = isDup ? 16.0f : ((frameMax > 144.0f) ? frameMax : 144.0f);
			float bestScore = maxRawD2;
			float bestRawD2 = maxRawD2;
			int bestJ = -1;
			for (uint32_t j = 0; j < prevCount; ++j) {
				if (prevArr[j].used || prevArr[j].hash != h) continue;
				if (isDup && prevArr[j].color != c) continue;
				const float dx = prevArr[j].pos[0] - anchors[i].pos[0];
				const float dy = prevArr[j].pos[1] - anchors[i].pos[1];
				const float dz = prevArr[j].pos[2] - anchors[i].pos[2];
				const float rawD2 = dx * dx + dy * dy + dz * dz;
				if (rawD2 >= maxRawD2) continue;
				float score = rawD2;
				if (isDup && prevArr[j].hasPrevDelta) {
					const float pdx = (prevArr[j].pos[0] - prevArr[j].prevNegDelta[0]) - anchors[i].pos[0];
					const float pdy = (prevArr[j].pos[1] - prevArr[j].prevNegDelta[1]) - anchors[i].pos[1];
					const float pdz = (prevArr[j].pos[2] - prevArr[j].prevNegDelta[2]) - anchors[i].pos[2];
					const float predD2 = pdx * pdx + pdy * pdy + pdz * pdz;
					if (predD2 < score) score = predD2;
				}
				if (score < bestScore) { bestScore = score; bestRawD2 = rawD2; bestJ = static_cast<int>(j); }
			}
			if (bestJ >= 0) {
				prevArr[bestJ].used = true;
				g_tmpMatched[i]     = 1u;
				if (bestRawD2 > 1e-6f) {
					const float ndx = prevArr[bestJ].pos[0] - anchors[i].pos[0];
					const float ndy = prevArr[bestJ].pos[1] - anchors[i].pos[1];
					const float ndz = prevArr[bestJ].pos[2] - anchors[i].pos[2];
					const auto &mt = MotionTracker::Instance();
					const uint32_t mid = mt.FindNearestMovingMotionIdByVelocity(
						anchors[i].pos[0], anchors[i].pos[1], anchors[i].pos[2], -ndx, -ndy, -ndz, 16.0f);
					if (mid != 0u && mt.GetDeltaNegPosAtPoint(mid, anchors[i].pos, anchors[i].negDeltaPos)) {
						g_tmpMotionIds[i] = mid;
					} else {
						anchors[i].negDeltaPos[0] = ndx;
						anchors[i].negDeltaPos[1] = ndy;
						anchors[i].negDeltaPos[2] = ndz;
					}
					if (prevArr[bestJ].hasPrevDelta) {
						g_tmpCarry[i].prevNegDelta[0] = prevArr[bestJ].prevNegDelta[0];
						g_tmpCarry[i].prevNegDelta[1] = prevArr[bestJ].prevNegDelta[1];
						g_tmpCarry[i].prevNegDelta[2] = prevArr[bestJ].prevNegDelta[2];
						g_tmpCarry[i].hasPrevDelta    = 1u;
					}
				}
			}
		}

		// Pass 3: dynamic-text fallback (e.g. SA-MP /dl with live Distance/cPos/Health, or live speed/timer labels).
		for (uint32_t i = 0; i < count; ++i) {
			if (g_tmpMatched[i]) continue;
			const uint64_t sh = g_tmpStructHashes[i];
			const uint32_t c  = anchors[i].color;
			uint32_t dupCnt = 0u;
			for (uint32_t k = 0; k < count; ++k) {
				if (g_tmpStructHashes[k] == sh && ++dupCnt > 1u) break;
			}
			if (dupCnt <= 1u) {
				uint32_t prevDup = 0u;
				for (uint32_t j = 0; j < prevCount; ++j) {
					if (prevArr[j].structHash == sh && ++prevDup > 1u) { dupCnt = 2u; break; }
				}
			}
			const bool isDup = (dupCnt > 1u);
			const float frameMax = MotionTracker::Instance().FrameMaxDistSq();
			const float maxRawD2 = isDup ? 16.0f : ((frameMax > 144.0f) ? frameMax : 144.0f);
			float bestScore = maxRawD2;
			float bestRawD2 = maxRawD2;
			int bestJ = -1;
			for (uint32_t j = 0; j < prevCount; ++j) {
				if (prevArr[j].used || prevArr[j].structHash != sh || prevArr[j].color != c) continue;
				const float dx = prevArr[j].pos[0] - anchors[i].pos[0];
				const float dy = prevArr[j].pos[1] - anchors[i].pos[1];
				const float dz = prevArr[j].pos[2] - anchors[i].pos[2];
				const float rawD2 = dx * dx + dy * dy + dz * dz;
				if (rawD2 >= maxRawD2) continue;
				float score = rawD2;
				if (isDup && prevArr[j].hasPrevDelta) {
					const float pdx = (prevArr[j].pos[0] - prevArr[j].prevNegDelta[0]) - anchors[i].pos[0];
					const float pdy = (prevArr[j].pos[1] - prevArr[j].prevNegDelta[1]) - anchors[i].pos[1];
					const float pdz = (prevArr[j].pos[2] - prevArr[j].prevNegDelta[2]) - anchors[i].pos[2];
					const float predD2 = pdx * pdx + pdy * pdy + pdz * pdz;
					if (predD2 < score) score = predD2;
				}
				if (score < bestScore) { bestScore = score; bestRawD2 = rawD2; bestJ = static_cast<int>(j); }
			}
			if (bestJ >= 0) {
				prevArr[bestJ].used = true;
				g_tmpMatched[i]     = 1u;
				if (bestRawD2 > 1e-6f) {
					const float ndx = prevArr[bestJ].pos[0] - anchors[i].pos[0];
					const float ndy = prevArr[bestJ].pos[1] - anchors[i].pos[1];
					const float ndz = prevArr[bestJ].pos[2] - anchors[i].pos[2];
					const auto &mt = MotionTracker::Instance();
					const uint32_t mid = mt.FindNearestMovingMotionIdByVelocity(
						anchors[i].pos[0], anchors[i].pos[1], anchors[i].pos[2], -ndx, -ndy, -ndz, 16.0f);
					if (mid != 0u && mt.GetDeltaNegPosAtPoint(mid, anchors[i].pos, anchors[i].negDeltaPos)) {
						g_tmpMotionIds[i] = mid;
					} else {
						anchors[i].negDeltaPos[0] = ndx;
						anchors[i].negDeltaPos[1] = ndy;
						anchors[i].negDeltaPos[2] = ndz;
					}
					if (prevArr[bestJ].hasPrevDelta) {
						g_tmpCarry[i].prevNegDelta[0] = prevArr[bestJ].prevNegDelta[0];
						g_tmpCarry[i].prevNegDelta[1] = prevArr[bestJ].prevNegDelta[1];
						g_tmpCarry[i].prevNegDelta[2] = prevArr[bestJ].prevNegDelta[2];
						g_tmpCarry[i].hasPrevDelta    = 1u;
					}
				}
			}
		}
	}

	if (curFrame != UINT64_MAX) {
		for (uint32_t i = 0; i < count && currCount < kMaxAnchors; ++i) {
			const uint32_t ci = currCount++;
			auto &dst      = currArr[ci];
			dst.hash       = g_tmpHashes[i];
			dst.structHash = g_tmpStructHashes[i];
			dst.color      = anchors[i].color;
			dst.pos[0] = anchors[i].pos[0];
			dst.pos[1] = anchors[i].pos[1];
			dst.pos[2] = anchors[i].pos[2];
			dst.prevNegDelta[0] = anchors[i].negDeltaPos[0];
			dst.prevNegDelta[1] = anchors[i].negDeltaPos[1];
			dst.prevNegDelta[2] = anchors[i].negDeltaPos[2];
			const float nd2 = dst.prevNegDelta[0] * dst.prevNegDelta[0] +
			                  dst.prevNegDelta[1] * dst.prevNegDelta[1] +
			                  dst.prevNegDelta[2] * dst.prevNegDelta[2];
			dst.hasPrevDelta = (nd2 > 1e-12f);
			dst.used         = false;
			g_tmpCarry[i].currIdx = static_cast<uint16_t>(ci);
		}
	}
}

bool IsL5Active()
{
	return g_installed && g_dev != nullptr && g_cfg.worldTextGpu &&
	       SentinelLevel() >= DegradeLevel::kL5FullUltra &&
	       g_dev->IsRenderingToMainTarget();
}

void CopyAnchorText(char dst[160], const char *src)
{
	size_t i = 0;
	for (; i < 159u && src[i] != '\0'; ++i)
		dst[i] = src[i];
	dst[i] = '\0';
}

void StageLabelSeh(const float *pos, const char *text, uint32_t color, int shadow, uint8_t testLos)
{
	__try {
		if (!pos || !text || text[0] == '\0' || g_labelCount >= kMaxAnchors) return;
		gfx::WorldTextAnchor &a = g_labelStaged[g_labelCount];
		a.pos[0] = pos[0];
		a.pos[1] = pos[1];
		a.pos[2] = pos[2];
		a.color  = ((color & 0xFF000000u) == 0u) ? (color | 0xFF000000u) : color;
		a.flags  = shadow ? gfx::kWorldTextFlagShadow : 0u;
		a.liveBoneIdx = 0u;
		g_labelRawPos[g_labelCount][0] = pos[0];
		g_labelRawPos[g_labelCount][1] = pos[1];
		g_labelRawPos[g_labelCount][2] = pos[2];
		if (g_labelCount == 0u) g_labelTextBytes = 0u;
		a.labelTextOffset = g_labelTextBytes;
		char *dst = g_labelText + g_labelTextBytes;
		uint32_t len = 0u;
		for (; len < gfx::kWorldLabelTextCapacity - 1u && text[len] != '\0'; ++len)
			dst[len] = text[len];
		dst[len] = '\0';

		sim::LosRayInput &ray = g_labelRays[g_labelCount];
		ray.target[0] = pos[0];
		ray.target[1] = pos[1];
		ray.target[2] = pos[2];
		ray.testLos   = (testLos != 0);
		g_labelTextBytes += len + 1u;
		++g_labelCount;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		SentinelStepDown("WorldTextBridge label stage fault");
	}
}

void FlushLabelsSeh()
{
	__try {
		if (g_labelCount == 0 || !g_dev) return;
		MatchBatchAnchorMotion(g_labelStaged, g_labelCount, false,
		                       g_prevLabels, g_prevLabelCount, g_prevLabelFrame,
		                       g_currLabels, g_currLabelCount, g_currLabelFrame);
		float eye[3]{};
		if (!g_dev->GetLast3DEyePos(eye)) return;

		sim::PureStaticLosQueryBatch(eye, g_labelRays, g_labelCount, g_labelVis);

		uint32_t outCnt = 0, visibleBytes = 0;
		const bool livePoseOn = HasLocalLivePose();
		for (uint32_t i = 0; i < g_labelCount; ++i) {
			if (g_labelVis[i]) {
				// Compact visible strings with their anchors. Hidden labels must not consume frame arena space.
				auto &label = g_labelStaged[i];
				if (livePoseOn) {
					const float prevP[3] = { g_labelRawPos[i][0] + label.negDeltaPos[0],
					                         g_labelRawPos[i][1] + label.negDeltaPos[1],
					                         g_labelRawPos[i][2] + label.negDeltaPos[2] };
					const float nd2 = label.negDeltaPos[0] * label.negDeltaPos[0] +
					                  label.negDeltaPos[1] * label.negDeltaPos[1] +
					                  label.negDeltaPos[2] * label.negDeltaPos[2];
					uint8_t boneIdx = 0u;
					const uint32_t mid = g_tmpMotionIds[i];
					if (IsLocalVehicleMotionId(mid) || MatchLocalVehOccupantPoint(g_labelRawPos[i]) ||
					    (nd2 > 1e-6f && mid == 0u && MatchLocalVehPoint(g_labelRawPos[i]))) {
						label.flags |= gfx::kWorldTextFlagLocalVeh;
					} else if (MatchLocalPedSimPoint(g_labelRawPos[i], nd2 > 1e-6f, prevP, boneIdx)) {
						label.flags |= gfx::kWorldTextFlagLocalPed;
						label.liveBoneIdx = boneIdx;
					}
				}
				const uint32_t end = i + 1u < g_labelCount ? g_labelStaged[i + 1u].labelTextOffset : g_labelTextBytes;
				const uint32_t size = end - label.labelTextOffset;
				if (visibleBytes != label.labelTextOffset)
					memmove(g_labelText + visibleBytes, g_labelText + label.labelTextOffset, size);
				label.labelTextOffset = visibleBytes;
				visibleBytes += size;
				if (outCnt != i) {
					g_labelStaged[outCnt] = g_labelStaged[i];
					g_tmpCarry[outCnt]    = g_tmpCarry[i];
				}
				++outCnt;
			}
		}
		if (outCnt > 0) {
			const uint32_t sIdx = g_dev->SubmitWorldTextBatch(g_labelStaged, outCnt, g_labelText, visibleBytes);
			RecordSubmittedWtBatch(g_dev->CurrentFrameId(), sIdx, g_tmpCarry, outCnt);
		}
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		SentinelStepDown("WorldTextBridge label flush fault");
	}
}

void StageTagSeh(const float *pos, const char *text, uint32_t color, float dist, bool drawAfkIcon)
{
	__try {
		if (!pos || !text || text[0] == '\0' || g_tagCount >= kMaxAnchors) return;
		gfx::WorldTextAnchor &a = g_tagStaged[g_tagCount];
		g_tagRawPos[g_tagCount][0] = pos[0];
		g_tagRawPos[g_tagCount][1] = pos[1];
		g_tagRawPos[g_tagCount][2] = pos[2];
		a.pos[0] = pos[0];
		a.pos[1] = pos[1];
		// Exact samp.dll CPlayerTags::DrawLabel & DrawHealthBar world-Z anchor (0x686D6/0x686F7 & 0x689CE/0x689F1).
		a.pos[2] = pos[2] + 0.20f + dist * 0.0475f;
		a.color  = ((color & 0xFF000000u) == 0u) ? (color | 0xFF000000u) : color;
		a.flags  = gfx::kWorldTextFlagShadow | gfx::kWorldTextFlagNameTag |
		           (drawAfkIcon ? gfx::kWorldTextFlagAfkIcon : 0u);
		a.liveBoneIdx = 0u;
		CopyAnchorText(a.text, text);
		++g_tagCount;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		SentinelStepDown("WorldTextBridge nametag stage fault");
	}
}

void StageHealthBarSeh(const float *pos, float health, float armor, float dist)
{
	__try {
		if (!pos || !gfx::IsValidHealthBarValue(health)) return;
		gfx::WorldTextAnchor &a = g_hpStaged[g_hpStage.count];
		g_hpRawPos[g_hpStage.count][0] = pos[0];
		g_hpRawPos[g_hpStage.count][1] = pos[1];
		g_hpRawPos[g_hpStage.count][2] = pos[2];
		a.pos[0] = pos[0];
		a.pos[1] = pos[1];
		a.pos[2] = pos[2] + 0.20f + dist * 0.0475f;
		a.negDeltaPos[0] = a.negDeltaPos[1] = a.negDeltaPos[2] = 0.0f;
		a.color   = 0xFFFFFFFFu;
		a.flags   = gfx::kWorldTextFlagHealthBar;
		a.liveBoneIdx = 0u;
		a.health  = health;
		a.armor   = (isfinite(armor) && armor > 0.0f) ? armor : 0.0f;
		a.text[0] = '\0';
		++g_hpStage.count;
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		SentinelStepDown("WorldTextBridge healthbar stage fault");
	}
}

void FlushHealthBarsSeh()
{
	__try {
		if (g_hpStage.count == 0 || !g_dev) return;
		if (IsSubTickInterpActive()) {
			const uint64_t cf = g_dev->CurrentFrameId();
			if (cf != g_hpCurrFrame) {
				if (g_hpCurrFrame + 1u == cf) {
					g_hpPrevCount = g_hpCurrCount;
					g_hpPrevFrame = g_hpCurrFrame;
					for (uint32_t i = 0; i < g_hpPrevCount; ++i) {
						g_hpPrev[i]      = g_hpCurr[i];
						g_hpPrev[i].used = false;
					}
				} else {
					g_hpPrevCount = 0;
					g_hpPrevFrame = UINT64_MAX;
				}
				g_hpCurrCount = 0;
				g_hpCurrFrame = cf;
			}
			for (uint32_t hi = 0; hi < g_hpStage.count; ++hi) {
				auto &a = g_hpStaged[hi];
				g_tmpCarry[hi] = AnchorCarryMeta{};
				g_tmpCarry[hi].streamKind = 2u;
				bool matched = false;
				uint32_t hpMid = 0u;
				if (cf == g_recentTagFrame) {
					for (uint32_t i = 0; i < g_recentTagCount; ++i) {
						const auto &rt = g_recentTags[i];
						const float dx = rt.pos[0] - a.pos[0];
						const float dy = rt.pos[1] - a.pos[1];
						const float dz = rt.pos[2] - a.pos[2];
						if (dx * dx + dy * dy + dz * dz < 1e-4f) {
							a.negDeltaPos[0] = rt.negDelta[0];
							a.negDeltaPos[1] = rt.negDelta[1];
							a.negDeltaPos[2] = rt.negDelta[2];
							hpMid            = rt.motionId;
							if (rt.hasPrevDelta) {
								g_tmpCarry[hi].prevNegDelta[0] = rt.prevNegDelta[0];
								g_tmpCarry[hi].prevNegDelta[1] = rt.prevNegDelta[1];
								g_tmpCarry[hi].prevNegDelta[2] = rt.prevNegDelta[2];
								g_tmpCarry[hi].hasPrevDelta    = 1u;
							}
							matched = true;
							break;
						}
					}
				}
				if (!matched && g_hpPrevFrame + 1u == cf) {
					int bestIdx = -1;
					// Allow high-speed vehicle travel (>144 km/h) instead of dropping HP-bar motion at 4m/tick (#166).
					const float frameMax = MotionTracker::Instance().FrameMaxDistSq();
					float bestD2 = (frameMax > 16.0f) ? frameMax : 16.0f;
					for (uint32_t i = 0; i < g_hpPrevCount; ++i) {
						if (g_hpPrev[i].used) continue;
						const float dx = g_hpPrev[i].pos[0] - a.pos[0];
						const float dy = g_hpPrev[i].pos[1] - a.pos[1];
						const float dz = g_hpPrev[i].pos[2] - a.pos[2];
						const float d2 = dx * dx + dy * dy + dz * dz;
						if (d2 < bestD2) { bestD2 = d2; bestIdx = static_cast<int>(i); }
					}
					if (bestIdx >= 0) {
						g_hpPrev[bestIdx].used = true;
						const float ndx = g_hpPrev[bestIdx].pos[0] - a.pos[0];
						const float ndy = g_hpPrev[bestIdx].pos[1] - a.pos[1];
						const float ndz = g_hpPrev[bestIdx].pos[2] - a.pos[2];
						const auto &mt = MotionTracker::Instance();
						const uint32_t mid = (bestD2 > 1e-6f)
							? mt.FindNearestMovingMotionIdByVelocity(a.pos[0], a.pos[1], a.pos[2], -ndx, -ndy, -ndz, 16.0f) : 0u;
						if (mid != 0u && mt.GetDeltaNegPosAtPoint(mid, a.pos, a.negDeltaPos)) {
							hpMid = mid;
						} else {
							a.negDeltaPos[0] = ndx;
							a.negDeltaPos[1] = ndy;
							a.negDeltaPos[2] = ndz;
						}
						if (g_hpPrev[bestIdx].hasPrevDelta) {
							g_tmpCarry[hi].prevNegDelta[0] = g_hpPrev[bestIdx].prevNegDelta[0];
							g_tmpCarry[hi].prevNegDelta[1] = g_hpPrev[bestIdx].prevNegDelta[1];
							g_tmpCarry[hi].prevNegDelta[2] = g_hpPrev[bestIdx].prevNegDelta[2];
							g_tmpCarry[hi].hasPrevDelta    = 1u;
						}
					}
				}
				if (g_hpCurrCount < kMaxHpTrack) {
					const uint32_t ci = g_hpCurrCount++;
					auto &c = g_hpCurr[ci];
					c.pos[0] = a.pos[0]; c.pos[1] = a.pos[1]; c.pos[2] = a.pos[2];
					c.prevNegDelta[0] = a.negDeltaPos[0];
					c.prevNegDelta[1] = a.negDeltaPos[1];
					c.prevNegDelta[2] = a.negDeltaPos[2];
					c.hasPrevDelta    = (a.negDeltaPos[0] * a.negDeltaPos[0] +
					                     a.negDeltaPos[1] * a.negDeltaPos[1] +
					                     a.negDeltaPos[2] * a.negDeltaPos[2]) > 1e-12f;
					c.frameId = cf; c.used = false;
					g_tmpCarry[hi].currIdx = static_cast<uint16_t>(ci);
				}
				if (HasLocalLivePose()) {
					uint8_t boneIdx = 0u;
					const float prevP[3] = { g_hpRawPos[hi][0] + a.negDeltaPos[0],
					                         g_hpRawPos[hi][1] + a.negDeltaPos[1],
					                         g_hpRawPos[hi][2] + a.negDeltaPos[2] };
					const float nd2 = a.negDeltaPos[0] * a.negDeltaPos[0] +
					                  a.negDeltaPos[1] * a.negDeltaPos[1] +
					                  a.negDeltaPos[2] * a.negDeltaPos[2];
					if (IsLocalVehicleMotionId(hpMid) || MatchLocalVehOccupantPoint(g_hpRawPos[hi])) {
						a.flags |= gfx::kWorldTextFlagLocalVeh;
					} else if (MatchLocalPedSimPoint(g_hpRawPos[hi], nd2 > 1e-6f, prevP, boneIdx)) {
						a.flags |= gfx::kWorldTextFlagLocalPed;
						a.liveBoneIdx = boneIdx;
					}
				}
			}
		}
		const uint32_t sIdx = g_dev->SubmitWorldTextBatch(g_hpStaged, g_hpStage.count);
		if (IsSubTickInterpActive())
			RecordSubmittedWtBatch(g_dev->CurrentFrameId(), sIdx, g_tmpCarry, g_hpStage.count);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		SentinelStepDown("WorldTextBridge healthbar flush fault");
	}
}

void FlushTagsSeh()
{
	__try {
		if (g_tagCount == 0 || !g_dev) return;
		MatchBatchAnchorMotion(g_tagStaged, g_tagCount, true,
		                       g_prevTags, g_prevTagCount, g_prevTagFrame,
		                       g_currTags, g_currTagCount, g_currTagFrame);
		const uint64_t cf = g_dev->CurrentFrameId();
		g_recentTagFrame = cf;
		g_recentTagCount = (g_tagCount < kMaxAnchors) ? g_tagCount : kMaxAnchors;
		const bool livePoseOn = HasLocalLivePose();
		for (uint32_t i = 0; i < g_recentTagCount; ++i) {
			auto &rt = g_recentTags[i];
			auto &a = g_tagStaged[i];
			if (livePoseOn) {
				uint8_t boneIdx = 0u;
				const float prevP[3] = { g_tagRawPos[i][0] + a.negDeltaPos[0],
				                         g_tagRawPos[i][1] + a.negDeltaPos[1],
				                         g_tagRawPos[i][2] + a.negDeltaPos[2] };
				const float nd2 = a.negDeltaPos[0] * a.negDeltaPos[0] +
				                  a.negDeltaPos[1] * a.negDeltaPos[1] +
				                  a.negDeltaPos[2] * a.negDeltaPos[2];
				if (IsLocalVehicleMotionId(g_tmpMotionIds[i]) || MatchLocalVehOccupantPoint(g_tagRawPos[i])) {
					a.flags |= gfx::kWorldTextFlagLocalVeh;
				} else if (MatchLocalPedSimPoint(g_tagRawPos[i], nd2 > 1e-6f, prevP, boneIdx)) {
					a.flags |= gfx::kWorldTextFlagLocalPed;
					a.liveBoneIdx = boneIdx;
				}
			}
			rt.pos[0] = a.pos[0]; rt.pos[1] = a.pos[1]; rt.pos[2] = a.pos[2];
			rt.negDelta[0] = a.negDeltaPos[0]; rt.negDelta[1] = a.negDeltaPos[1]; rt.negDelta[2] = a.negDeltaPos[2];
			rt.prevNegDelta[0] = g_tmpCarry[i].prevNegDelta[0];
			rt.prevNegDelta[1] = g_tmpCarry[i].prevNegDelta[1];
			rt.prevNegDelta[2] = g_tmpCarry[i].prevNegDelta[2];
			rt.motionId        = g_tmpMotionIds[i];
			rt.hasPrevDelta    = (g_tmpCarry[i].hasPrevDelta != 0u);
		}
		const uint32_t sIdx = g_dev->SubmitWorldTextBatch(g_tagStaged, g_tagCount);
		RecordSubmittedWtBatch(cf, sIdx, g_tmpCarry, g_tagCount);
	} __except (EXCEPTION_EXECUTE_HANDLER) {
		SentinelStepDown("WorldTextBridge nametag flush fault");
	}
}

void __fastcall hkLabelBegin(void *self, void *edx)
{
	if (IsL5Active()) {
		g_labelCount  = 0;
		g_inLabelPass = true;
		return;
	}
	g_inLabelPass = false;
	g_origLabelBegin(self, edx);
}

void __fastcall hkLabelDraw(void *self, void *edx, const float *pos, const char *text,
                            uint32_t color, int shadow, uint8_t testLos)
{
	if (g_inLabelPass) {
		if (IsL5Active())
			StageLabelSeh(pos, text, color, shadow, testLos);
		return;
	}
	if (IsL5Active()) {
		// Standalone CLabel::Draw outside Begin/End (e.g. CChatBubble on some SA-MP versions):
		// route through GPU WorldTextBatch so chat bubbles interpolate smoothly at 3000 FPS instead of 2D 100 Hz!
		g_labelCount = 0;
		StageLabelSeh(pos, text, color, shadow, testLos);
		FlushLabelsSeh();
		g_labelCount = 0;
		return;
	}
	g_origLabelDraw(self, edx, pos, text, color, shadow, testLos);
}

void __fastcall hkLabelEnd(void *self, void *edx)
{
	if (g_inLabelPass) {
		g_inLabelPass = false;
		if (IsL5Active())
			FlushLabelsSeh();
		g_labelCount = 0;
		return;
	}
	g_origLabelEnd(self, edx);
}

void __fastcall hkTagBegin(void *self, void *edx)
{
	// L5 labels can be active even if an optional pass failed to install its remaining hooks.
	if (g_hasNameTags && IsL5Active()) {
		g_tagCount  = 0;
		g_inTagPass = true;
		return;
	}
	g_inTagPass = false;
	g_origTagBegin(self, edx);
}

void __fastcall hkTagDraw(void *self, void *edx, const float *pos, const char *text,
                          uint32_t color, float dist, int bDrawStatus, int status)
{
	if (g_inTagPass) {
		if (IsL5Active())
			StageTagSeh(pos, text, color, dist, gfx::ShouldDrawNameTagAfkIcon(bDrawStatus, status));
		return;
	}
	g_origTagDraw(self, edx, pos, text, color, dist, bDrawStatus, status);
}

void __fastcall hkTagEnd(void *self, void *edx)
{
	if (g_inTagPass) {
		g_inTagPass = false;
		if (IsL5Active())
			FlushTagsSeh();
		g_tagCount = 0;
		return;
	}
	g_origTagEnd(self, edx);
}

void __fastcall hkHealthBarDraw(void *self, void *edx, const float *pos, float health, float armor, float dist)
{
	if (g_hasHealthBars && IsL5Active() && g_hpStage.CanStage(g_dev->CurrentFrameId())) {
		StageHealthBarSeh(pos, health, armor, dist);
		return;
	}
	g_origHealthBarDraw(self, edx, pos, health, armor, dist);
}

void __fastcall hkHealthBarEnd(void *self, void *edx)
{
	if (g_origHealthBarEnd)
		g_origHealthBarEnd(self, edx);
	if (g_hpStage.count && IsL5Active() && g_hpStage.frame == g_dev->CurrentFrameId())
		FlushHealthBarsSeh();
	g_hpStage.Reset();
}

} // namespace

bool TryActivateWorldTextL5(gfx::ProxyD3D11Device9 *dev)
{
	if (!dev || !g_cfg.worldTextGpu) return false;
	if (g_installed) {
		if (!g_dev) g_dev = dev;
		return g_dev == dev;
	}
	if (GetModuleHandleA("clientside.dll") != nullptr) {
		if (!g_scanAttempted) {
			g_scanAttempted = true;
			LogInfo("WorldTextL5: Radmir clientside.dll detected (hooks CLabel::Begin/Draw) -> staying at L4");
		}
		return false;
	}
	if (!IsGta10US()) {
		if (!g_scanAttempted) {
			g_scanAttempted = true;
			LogInfo("WorldTextL5: non-1.0US executable -> staying at L4 (native samp.dll LOS)");
		}
		return false;
	}
	if (SentinelLevel() < DegradeLevel::kL4UniversalUltra) return false;
	if (g_scanAttempted && !GetModuleHandleA("samp.dll") && !GetModuleHandleA("azmp.dll")) return false;

	const SampInfo &si = ScanSampModule();
	if (!si.detected) return false;
	if (g_scanAttempted) return false;
	g_scanAttempted = true;

	if (!si.hasLabelHooks || si.labelDrawPatchLen < 5) {
		LogInfo("WorldTextL5: samp.dll Tier-2 label pattern not matched -> staying at L4");
		return false;
	}

	g_dev = dev;
	const uint8_t expBegin[5] = { 0x8B, 0x41, 0x04, 0x85, 0xC0 };
	const uint8_t expEnd[5]   = { 0x8B, 0x41, 0x04, 0x85, 0xC0 };
	if (!PatchTrampoline(si.fnLabelBegin, 5, expBegin, reinterpret_cast<void *>(&hkLabelBegin),
	                     reinterpret_cast<void **>(&g_origLabelBegin)) ||
	    !PatchTrampoline(si.fnLabelEnd, 5, expEnd, reinterpret_cast<void *>(&hkLabelEnd),
	                     reinterpret_cast<void **>(&g_origLabelEnd)) ||
	    !PatchTrampoline(si.fnLabelDraw, si.labelDrawPatchLen, si.labelDrawPrologue,
	                     reinterpret_cast<void *>(&hkLabelDraw),
	                     reinterpret_cast<void **>(&g_origLabelDraw))) {
		LogWarn("WorldTextL5: failed to patch CLabel trampolines -> staying at L4");
		return false;
	}

	if (si.hasNameTagHooks && si.tagDrawPatchLen >= 5) {
		const uint8_t expTBegin[5] = { 0x8B, 0x41, 0x08, 0x85, 0xC0 };
		const uint8_t expTEnd[5]   = { 0x8B, 0x41, 0x08, 0x85, 0xC0 };
		if (PatchTrampoline(si.fnTagBegin, 5, expTBegin, reinterpret_cast<void *>(&hkTagBegin),
		                    reinterpret_cast<void **>(&g_origTagBegin)) &&
		    PatchTrampoline(si.fnTagEnd, 5, expTEnd, reinterpret_cast<void *>(&hkTagEnd),
		                    reinterpret_cast<void **>(&g_origTagEnd)) &&
		    PatchTrampoline(si.fnTagDraw, si.tagDrawPatchLen, si.tagDrawPrologue,
		                    reinterpret_cast<void *>(&hkTagDraw),
		                    reinterpret_cast<void **>(&g_origTagDraw))) {
			g_hasNameTags = true;
		}
	}

	if (si.hasHealthBarHooks && si.hpBarPatchLen >= 5 && si.hpBarEndPatchLen >= 5) {
		if (PatchTrampoline(si.fnTagHealthBar, si.hpBarPatchLen, si.hpBarPrologue,
		                    reinterpret_cast<void *>(&hkHealthBarDraw),
		                    reinterpret_cast<void **>(&g_origHealthBarDraw)) &&
		    PatchTrampoline(si.fnTagHealthBarEnd, si.hpBarEndPatchLen, si.hpBarEndPrologue,
		                    reinterpret_cast<void *>(&hkHealthBarEnd),
		                    reinterpret_cast<void **>(&g_origHealthBarEnd))) {
			g_hasHealthBars = true;
		}
	}

	g_installed = true;
	SentinelPromoteToL5();
	LogInfo("WorldTextL5: active (3DLabels=1 NameTags=%d HealthBars=%d NativeLOS=1 FLA=%d)",
	        g_hasNameTags ? 1 : 0, g_hasHealthBars ? 1 : 0, SentinelEnv().hasFLA ? 1 : 0);
	return true;
}

void HandoffWorldTextExitCarry(gfx::ProxyD3D11Device9 *dev, int64_t evalQpc)
{
	if (!dev || !g_installed || g_wtFramePatchId != dev->CurrentFrameId() || g_wtFrameBatchCount == 0u)
		return;
	const uint32_t fseq = dev->CurrentFrameSeq();
	for (uint32_t bi = 0; bi < g_wtFrameBatchCount; ++bi) {
		const auto &b = g_wtFrameBatches[bi];
		uint32_t cnt = 0;
		gfx::WorldTextAnchor *anchors = dev->GetSubmittedWorldTextSlice(b.sliceIdx, cnt);
		if (!anchors) continue;
		const uint32_t n = (cnt < b.count) ? cnt : b.count;
		for (uint32_t i = 0; i < n; ++i) {
			auto &a = anchors[i];
			auto &m = g_wtFrameMetas[b.metaOff + i];
			float liveP[3]{};
			bool ok = false;
			if ((a.flags & gfx::kWorldTextFlagLocalVeh) != 0u) {
				ok = EvalLocalVehLiveDeltaForPoint(fseq, a.pos, evalQpc, liveP);
			} else if ((a.flags & gfx::kWorldTextFlagLocalPed) != 0u) {
				ok = EvalLocalPedLiveDeltaForPoint(fseq, a.liveBoneIdx, a.pos, evalQpc, liveP);
			}
			if (ok) {
				a.negDeltaPos[0] = liveP[0] - a.pos[0];
				a.negDeltaPos[1] = liveP[1] - a.pos[1];
				a.negDeltaPos[2] = liveP[2] - a.pos[2];
				a.flags &= static_cast<uint8_t>(~(gfx::kWorldTextFlagLocalVeh | gfx::kWorldTextFlagLocalPed));
				m.hasPrevDelta = 0u;
			}
		}
	}
}

void PatchWorldTextHandoffUPrev(gfx::ProxyD3D11Device9 *dev, float uPrev)
{
	if (!dev || !g_installed || g_wtFramePatchId != dev->CurrentFrameId() || g_wtFrameBatchCount == 0u)
		return;
	const bool spikeClear = (uPrev < 0.0f);
	const bool applyCarry = (!spikeClear && fabsf(uPrev) > 1e-4f);
	for (uint32_t bi = 0; bi < g_wtFrameBatchCount; ++bi) {
		const auto &b = g_wtFrameBatches[bi];
		uint32_t cnt = 0;
		gfx::WorldTextAnchor *anchors = dev->GetSubmittedWorldTextSlice(b.sliceIdx, cnt);
		if (!anchors) continue;
		const uint32_t n = (cnt < b.count) ? cnt : b.count;
		for (uint32_t i = 0; i < n; ++i) {
			auto &a = anchors[i];
			const auto &m = g_wtFrameMetas[b.metaOff + i];
			const float d2 = a.negDeltaPos[0] * a.negDeltaPos[0] +
			                 a.negDeltaPos[1] * a.negDeltaPos[1] +
			                 a.negDeltaPos[2] * a.negDeltaPos[2];
			const bool moved = (d2 > 1e-12f);
			if (moved && applyCarry && m.hasPrevDelta) {
				const float effU = (uPrev > 0.98f) ? 0.98f : uPrev;
				const float nx = a.negDeltaPos[0] + effU * m.prevNegDelta[0];
				const float ny = a.negDeltaPos[1] + effU * m.prevNegDelta[1];
				const float nz = a.negDeltaPos[2] + effU * m.prevNegDelta[2];
				const float frameMax = MotionTracker::Instance().FrameMaxDistSq();
				const float maxCarryD2 = (frameMax * 2.25f > 400.0f) ? (frameMax * 2.25f) : 400.0f;
				if (nx * nx + ny * ny + nz * nz <= maxCarryD2) {
					a.negDeltaPos[0] = nx; a.negDeltaPos[1] = ny; a.negDeltaPos[2] = nz;
				}
			}
			const bool keepPrev = moved && !spikeClear;
			if (m.currIdx != 0xFFFFu) {
				if (m.streamKind == 0u && m.currIdx < g_currLabelCount) {
					auto &dst = g_currLabels[m.currIdx];
					dst.prevNegDelta[0] = a.negDeltaPos[0]; dst.prevNegDelta[1] = a.negDeltaPos[1]; dst.prevNegDelta[2] = a.negDeltaPos[2];
					dst.hasPrevDelta = keepPrev;
				} else if (m.streamKind == 1u && m.currIdx < g_currTagCount) {
					auto &dst = g_currTags[m.currIdx];
					dst.prevNegDelta[0] = a.negDeltaPos[0]; dst.prevNegDelta[1] = a.negDeltaPos[1]; dst.prevNegDelta[2] = a.negDeltaPos[2];
					dst.hasPrevDelta = keepPrev;
				} else if (m.streamKind == 2u && m.currIdx < g_hpCurrCount) {
					auto &dst = g_hpCurr[m.currIdx];
					dst.prevNegDelta[0] = a.negDeltaPos[0]; dst.prevNegDelta[1] = a.negDeltaPos[1]; dst.prevNegDelta[2] = a.negDeltaPos[2];
					dst.hasPrevDelta = keepPrev;
				}
			}
		}
	}
	g_wtFrameBatchCount = 0u;
	g_wtFrameMetaCount  = 0u;
}

void ShutdownWorldTextL5()
{
	g_installed = false;
	g_hasNameTags = g_hasHealthBars = false;
	DetachWorldTextDevice();
}

void DetachWorldTextDevice()
{
	g_dev = nullptr;
	g_inLabelPass = g_inTagPass = false;
	g_labelCount = g_labelTextBytes = g_tagCount = 0u;
	g_hpStage.Reset();
	g_recentTagCount = g_hpPrevCount = g_hpCurrCount = 0u;
	g_prevLabelCount = g_currLabelCount = g_prevTagCount = g_currTagCount = 0u;
	g_recentTagFrame = g_hpPrevFrame = g_hpCurrFrame = UINT64_MAX;
	g_prevLabelFrame = g_currLabelFrame = g_prevTagFrame = g_currTagFrame = UINT64_MAX;
	g_wtFrameBatchCount = 0u;
	g_wtFrameMetaCount  = 0u;
	g_wtFramePatchId    = UINT64_MAX;
}

} // namespace mc::retained
