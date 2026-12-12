// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "d3d11_cmd_stream.h"
#include "../core/config.h"
#include "../core/debug_diag.h"

#include <algorithm>
#include <math.h>
#include <string.h>

namespace mc::gfx {

namespace {

bool IsPerspective3DProjLocal(const D3DMATRIX &p)
{
	return fabsf(p._34) > 0.5f && fabsf(p._44) < 0.5f;
}

void PatchEnvView(RetainedFrameEnv &env, const D3DMATRIX *liveViewOverride, float projScale)
{
	if (!liveViewOverride || !IsPerspective3DProjLocal(env.proj)) return;
	env.view = *liveViewOverride;
	if (fabsf(projScale - 1.0f) > 1e-4f) {
		env.proj._11 *= projScale;
		env.proj._22 *= projScale;
	}
	const D3DMATRIX &v = *liveViewOverride;
	env.camPos[0] = -(v._41 * v._11 + v._42 * v._12 + v._43 * v._13);
	env.camPos[1] = -(v._41 * v._21 + v._42 * v._22 + v._43 * v._23);
	env.camPos[2] = -(v._41 * v._31 + v._42 * v._32 + v._43 * v._33);
}

} // namespace

bool D3D11Executor::ExecuteRetainedOp(CmdOp op, const void *pay, const FrameCmdBuffer &buf,
                                      bool isReplay, bool skipOffscreen, bool dumping,
                                      const D3DMATRIX *liveViewOverride, uint32_t cmdOff)
{
	switch (op) {
	case CmdOp::RetainedUploadVerts: {
		if (isReplay) return true;
		const auto &c = *static_cast<const CmdRetainedUploadVerts *>(pay);
		if (m_retainedReady) {
			m_retained.UploadMeshVerts(c.baseVert,
				reinterpret_cast<const CanonicalRigidVertex *>(buf.ArenaPtr(c.arenaOff)), c.vertCount);
		}
		return true;
	}
	case CmdOp::RetainedUploadIndices: {
		if (isReplay) return true;
		const auto &c = *static_cast<const CmdRetainedUploadIndices *>(pay);
		if (m_retainedReady) {
			m_retained.UploadMeshIndices(c.startIdx,
				reinterpret_cast<const uint32_t *>(buf.ArenaPtr(c.arenaOff)), c.indexCount);
		}
		return true;
	}
	case CmdOp::RetainedUploadSkinnedVerts: {
		if (isReplay) return true;
		const auto &c = *static_cast<const CmdRetainedUploadVerts *>(pay);
		if (m_retainedReady) {
			m_retained.UploadSkinnedVerts(c.baseVert,
				reinterpret_cast<const CanonicalSkinnedVertex *>(buf.ArenaPtr(c.arenaOff)), c.vertCount);
		}
		return true;
	}
	case CmdOp::RetainedUploadSkinnedIndices: {
		if (isReplay) return true;
		const auto &c = *static_cast<const CmdRetainedUploadIndices *>(pay);
		if (m_retainedReady) {
			m_retained.UploadSkinnedIndices(c.startIdx,
				reinterpret_cast<const uint32_t *>(buf.ArenaPtr(c.arenaOff)), c.indexCount);
		}
		return true;
	}
	case CmdOp::RetainedUploadMotion: {
		if (isReplay || m_preserveReplayActive) return true;
		const auto &c = *static_cast<const CmdRetainedUploadMotion *>(pay);
		if (m_retainedReady && c.count > 0) {
			m_retained.UploadMotionDeltas(
				reinterpret_cast<const GpuMotionDelta *>(buf.ArenaPtr(c.deltaArenaOff)), c.count);
		}
		return true;
	}
	case CmdOp::SetPassthroughMotion: {
		const auto &c = *static_cast<const CmdSetPassthroughMotion *>(pay);
		if (m_curPassthroughMotionId != c.motionId) {
			m_curPassthroughMotionId = c.motionId;
			m_dirtyFlags |= 0x0002u;
		}
		return true;
	}
	case CmdOp::SetPassthroughBounds: {
		const auto &c = *static_cast<const CmdSetPassthroughBounds *>(pay);
		m_passBoundFlags = c.valid;
		if ((m_passBoundFlags & kPassBoundValid) != 0u)
			memcpy(m_passBoundSphere, c.sphere, sizeof(m_passBoundSphere));
		return true;
	}
	case CmdOp::RetainedBatch: {
		if (skipOffscreen) return true;
		const auto &c = *static_cast<const CmdRetainedBatch *>(pay);
		if (m_retainedReady && c.itemCount > 0) {
			if (m_preserveReplayActive) InvalidateReplayCl();
			if (!isReplay) Diag().retainedDraws.fetch_add(c.itemCount, std::memory_order_relaxed);
			if (dumping) DebugDumpLine("  RetainedBatch items=%u liveCam=%d", c.itemCount, liveViewOverride ? 1 : 0);
			RetainedFrameEnv env = c.env;
			m_retained.SetNextBatchRawEnv(c.env, liveViewOverride != nullptr);
			if (liveViewOverride) PatchEnvView(env, liveViewOverride, m_replayProjScale);
			m_retained.ExecuteBatch(env,
				reinterpret_cast<const RetainedDrawSubmit *>(buf.ArenaPtr(c.itemArenaOff)),
				c.itemCount, m_curRtv, m_curDsv, m_curDsSrv, isReplay, cmdOff);
			InvalidateAfterRetained();
		}
		return true;
	}
	case CmdOp::RetainedSkinnedBatch: {
		if (skipOffscreen) return true;
		const auto &c = *static_cast<const CmdRetainedSkinnedBatch *>(pay);
		if (m_retainedReady && c.itemCount > 0 && c.boneFloat4Count > 0) {
			if (m_preserveReplayActive) InvalidateReplayCl();
			if (!isReplay) Diag().retainedDraws.fetch_add(c.itemCount, std::memory_order_relaxed);
			if (dumping) DebugDumpLine("  RetainedSkinned items=%u bones4=%u liveCam=%d", c.itemCount, c.boneFloat4Count, liveViewOverride ? 1 : 0);
			RetainedFrameEnv env = c.env;
			m_retained.SetNextBatchRawEnv(c.env, liveViewOverride != nullptr);
			if (liveViewOverride) PatchEnvView(env, liveViewOverride, m_replayProjScale);
			m_retained.ExecuteSkinnedBatch(env,
				reinterpret_cast<const SkinnedDrawSubmit *>(buf.ArenaPtr(c.itemArenaOff)),
				c.itemCount,
				reinterpret_cast<const float *>(buf.ArenaPtr(c.boneArenaOff)),
				c.boneFloat4Count, isReplay, cmdOff);
			InvalidateAfterRetained();
		}
		return true;
	}
	case CmdOp::RetainedIm3DBatch: {
		if (skipOffscreen) return true;
		const auto &c = *static_cast<const CmdRetainedIm3DBatch *>(pay);
		if (m_retainedReady && c.drawCount > 0) {
			if (m_preserveReplayActive) InvalidateReplayCl();
			if (!isReplay) Diag().retainedDraws.fetch_add(c.drawCount, std::memory_order_relaxed);
			const auto *imVerts = reinterpret_cast<const WorldIm3DVertex *>(buf.ArenaPtr(c.vertArenaOff));
			const auto *imIdx   = reinterpret_cast<const uint32_t *>(buf.ArenaPtr(c.idxArenaOff));
			const auto *imDraws = reinterpret_cast<const Im3DDrawSubmit *>(buf.ArenaPtr(c.drawArenaOff));
			if (dumping) {
				DebugDumpLine("  RetainedIm3D draws=%u verts=%u idx=%u fog=(%.2f,%.2f,%.2f %.1f..%.1f)",
				              c.drawCount, c.vertCount, c.idxCount,
				              c.env.fogColor[0], c.env.fogColor[1], c.env.fogColor[2], c.env.fogStart, c.env.fogEnd);
				for (uint32_t di = 0; di < c.drawCount && di < 16u && imDraws; ++di) {
					const auto &d = imDraws[di];
					uint32_t col0 = 0;
					if (imVerts && imIdx && d.startIndex < c.idxCount && imIdx[d.startIndex] < c.vertCount)
						col0 = imVerts[imIdx[d.startIndex]].bgra;
					DebugDumpLine("    Im3D[%u] idx=%u+%u fl=0x%X AB=(%u:%u,%u) Z=(%u,%u,%u) cull=%u srv=%p col0=0x%08X",
					              di, d.startIndex, d.indexCount, d.flags, d.alphaBlend, d.srcBlend, d.dstBlend,
					              d.zEnable, d.zWrite, d.zFunc, d.cullMode, static_cast<void *>(d.srv), col0);
				}
			}
			RetainedFrameEnv env = c.env;
			m_retained.SetNextBatchRawEnv(c.env, liveViewOverride != nullptr);
			if (liveViewOverride) PatchEnvView(env, liveViewOverride, m_replayProjScale);
			m_retained.ExecuteIm3DBatch(env, imVerts, c.vertCount, imIdx, c.idxCount, imDraws, c.drawCount, isReplay, cmdOff);
			InvalidateAfterRetained();
		}
		return true;
	}
	case CmdOp::RetainedEvictTex: {
		if (isReplay) return true;
		const auto &c = *static_cast<const CmdRetainedEvictTex *>(pay);
		if (m_retainedReady) m_retained.EvictTexture(c.texKey);
		return true;
	}
	case CmdOp::RetainedTrimPools: {
		if (!isReplay) {
			if (m_retainedReady) m_retained.TrimPools();
			if (g_cfg.ambientOcclusion == 0u) m_hbao.ReleaseRuntimeTargets();
			ReleaseSimColorSnapshots();
			if (m_ctx) m_ctx->Flush();
		}
		return true;
	}
	case CmdOp::WorldTextBatch: {
		if (skipOffscreen) return true;
		const auto &c = *static_cast<const CmdWorldTextBatch *>(pay);
		if (c.anchorCount > 0 && m_curRtv && m_vp.Width > 0 && m_vp.Height > 0) {
			if (m_preserveReplayActive) InvalidateReplayCl();
			if (dumping) DebugDumpLine("  WorldTextBatch anchors=%u liveCam=%d", c.anchorCount, m_replayLiveView ? 1 : 0);
			const D3DMATRIX &useView = m_replayLiveView ? *m_replayLiveView : c.view;
			D3DMATRIX useProj = c.proj;
			if (m_replayLiveView && fabsf(m_replayProjScale - 1.0f) > 1e-4f) {
				useProj._11 *= m_replayProjScale;
				useProj._22 *= m_replayProjScale;
			}
			m_ctx->OMSetRenderTargets(1, &m_curRtv, m_curDsv);
			D3D11_VIEWPORT dvp{ static_cast<float>(m_vp.X), static_cast<float>(m_vp.Y),
			                    static_cast<float>(m_vp.Width), static_cast<float>(m_vp.Height), 0.0f, 1.0f };
			m_ctx->RSSetViewports(1, &dvp);
			bool wtUsed = false, wtAbort = false;
			m_worldText.Draw(m_ctx, useView, useProj, m_vp.Width, m_vp.Height,
				reinterpret_cast<const WorldTextAnchor *>(buf.ArenaPtr(c.anchorArenaOff)), c.anchorCount,
				m_subTickBackAlpha, static_cast<uint64_t>(buf.FrameSeq()),
				m_recordingReplayCl, m_recordingReplayCl ? &wtUsed : nullptr,
				m_recordingReplayCl ? &wtAbort : nullptr);
			if (m_recordingReplayCl) {
				if (wtAbort) {
					AbortReplayCl("wtAbort");
				} else if (wtUsed) {
					if (m_clUsesWorldText && (m_clWtVpW != m_vp.Width || m_clWtVpH != m_vp.Height ||
					    m_clWtLiveView != (m_replayLiveView != nullptr) ||
					    memcmp(&m_clWtProj, &c.proj, sizeof(D3DMATRIX)) != 0 ||
					    (!m_clWtLiveView && memcmp(&m_clWtFallbackView, &c.view, sizeof(D3DMATRIX)) != 0))) {
						AbortReplayCl("wtMulti");
					} else {
						m_clUsesWorldText  = true;
						m_clWtProj         = c.proj;
						m_clWtFallbackView = c.view;
						m_clWtVpW          = m_vp.Width;
						m_clWtVpH          = m_vp.Height;
						m_clWtLiveView     = (m_replayLiveView != nullptr);
					}
				}
			}
			D3D11_VIEWPORT rvp{ static_cast<float>(m_vp.X), static_cast<float>(m_vp.Y),
			                    static_cast<float>(m_vp.Width), static_cast<float>(m_vp.Height), 1.0f - m_vp.MaxZ, 1.0f - m_vp.MinZ };
			m_ctx->RSSetViewports(1, &rvp);
			InvalidateBindCache();
		}
		return true;
	}
	case CmdOp::SetRadarTransform: {
		const auto &c = *static_cast<const CmdSetRadarTransform *>(pay);
		m_radarCx   = c.cx;
		m_radarCy   = c.cy;
		m_radarRx   = (c.rx > 1.0f) ? c.rx : 1.0f;
		m_radarRy   = (c.ry > 1.0f) ? c.ry : 1.0f;
		m_radarMode = c.mode;
		if (m_recordingReplayCl && c.mode != 0u) {
			m_clHasRadar     = true;
			m_clRadarRotated = (m_replayLiveView != nullptr) && (fabsf(m_replayRadarDYaw) > 1e-4f);
		}
		m_dirtyFlags |= 0x0001u | 0x0400u; // 0x0001 = VS CB (radar transform), 0x0400 = RasterizerState (ScissorEnable)
		// Clip rotated map tiles (mode == 1) to exact radar bounds (always scissor during CL record so radar never invalidates CL).
		const bool wantScissor = (m_radarMode == 1u) && m_replayLiveView && (m_recordingReplayCl || fabsf(m_replayRadarDYaw) > 1e-4f);
		if (wantScissor) {
			LONG l = static_cast<LONG>(ceilf(m_radarCx - m_radarRx));
			LONG t = static_cast<LONG>(ceilf(m_radarCy - m_radarRy));
			LONG r = static_cast<LONG>(floorf(m_radarCx + m_radarRx));
			LONG b = static_cast<LONG>(floorf(m_radarCy + m_radarRy));
			const LONG vpL = static_cast<LONG>(m_vp.X);
			const LONG vpT = static_cast<LONG>(m_vp.Y);
			const LONG vpR = static_cast<LONG>(m_vp.X + m_vp.Width);
			const LONG vpB = static_cast<LONG>(m_vp.Y + m_vp.Height);
			if (l < vpL) l = vpL;
			if (t < vpT) t = vpT;
			if (r > vpR) r = vpR;
			if (b > vpB) b = vpB;
			if (m_rs[D3DRS_SCISSORTESTENABLE]) {
				if (l < m_scissor.left)   l = m_scissor.left;
				if (t < m_scissor.top)    t = m_scissor.top;
				if (r > m_scissor.right)  r = m_scissor.right;
				if (b > m_scissor.bottom) b = m_scissor.bottom;
			}
			D3D11_RECT rr{ l, t, (r > l) ? r : l, (b > t) ? b : t };
			m_ctx->RSSetScissorRects(1, &rr);
			m_radarScissorActive = true;
			m_boundScissorValid  = false;
		} else if (m_radarScissorActive) {
			D3D11_RECT dr{ m_scissor.left, m_scissor.top, m_scissor.right, m_scissor.bottom };
			m_ctx->RSSetScissorRects(1, &dr);
			m_radarScissorActive = false;
			m_boundScissorValid  = false;
		}
		return true;
	}
	default:
		return false;
	}
}

void D3D11Executor::FillRadarCb(float &outMode, float outCenter[4], float outTrig[4]) const
{
	if (m_radarMode != 0u && m_replayLiveView && fabsf(m_replayRadarDYaw) > 1e-4f) {
		outMode      = 1.0f;
		outCenter[0] = m_radarCx;
		outCenter[1] = m_radarCy;
		outCenter[2] = m_radarRx;
		outCenter[3] = m_radarRy;
		outTrig[0]   = cosf(m_replayRadarDYaw);
		outTrig[1]   = sinf(m_replayRadarDYaw);
		outTrig[2]   = 1.0f / m_radarRx;
		outTrig[3]   = 1.0f / m_radarRy;
	} else {
		outMode = 0.0f;
		outCenter[0] = outCenter[1] = outCenter[2] = outCenter[3] = 0.0f;
		outTrig[0]   = 1.0f; outTrig[1] = 0.0f; outTrig[2] = 1.0f; outTrig[3] = 1.0f;
	}
}

// Never Replay-cull passthrough draws using DFF morphTarget[0].boundingSphere / RwFrameGetLtm: custom CRMP/mod
// buildings & weapons routinely have offset/uncalibrated DFF spheres that disagree with .col / D3DTS_WORLD and
// trigger Sim-on/Replay-off strobing (GTA CRenderer already frustum-culls every entity on Sim via .col bounds).
bool D3D11Executor::IsPassthroughDrawCulled(bool)
{
	return false;
}

void D3D11Executor::InitGpuProfiler()
{
	if (!m_dev || m_isVirtualGpu) return;
	D3D11_QUERY_DESC dq{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
	D3D11_QUERY_DESC tq{ D3D11_QUERY_TIMESTAMP, 0 };
	for (uint32_t s = 0; s < kGpuProfSlots; ++s) {
		m_dev->CreateQuery(&dq, &m_gpuProf[s].disjoint);
		for (uint32_t k = 0; k <= kGpuProfMaxSpans; ++k)
			m_dev->CreateQuery(&tq, &m_gpuProf[s].ts[k]);
		m_gpuProf[s].spanCount = 0;
		m_gpuProf[s].pollAge   = 0;
		m_gpuProf[s].issued    = false;
	}
	for (int b = 0; b < 5; ++b)
		m_gpuProfMs[b].store(0.0f, std::memory_order_relaxed);
}

void D3D11Executor::ShutdownGpuProfiler()
{
	for (uint32_t s = 0; s < kGpuProfSlots; ++s) {
		if (m_gpuProf[s].disjoint) { m_gpuProf[s].disjoint->Release(); m_gpuProf[s].disjoint = nullptr; }
		for (uint32_t k = 0; k <= kGpuProfMaxSpans; ++k) {
			if (m_gpuProf[s].ts[k]) { m_gpuProf[s].ts[k]->Release(); m_gpuProf[s].ts[k] = nullptr; }
		}
		m_gpuProf[s].spanCount = 0;
		m_gpuProf[s].pollAge   = 0;
		m_gpuProf[s].issued    = false;
	}
}

void D3D11Executor::BeginGpuProfFrame(bool isReplay)
{
	m_gpuProfActive    = false;
	m_gpuProfCurBucket = static_cast<uint8_t>(GpuProfBucket::Count);
	if (isReplay || !m_ctx || m_isVirtualGpu) return;

	// Non-blocking poll of ALL issued slots oldest-first (retires 0-span / stale slots, retries S_FALSE).
	for (uint32_t off = 0; off < kGpuProfSlots; ++off) {
		auto &rs = m_gpuProf[(m_gpuProfWrite + off) % kGpuProfSlots];
		if (!rs.issued) continue;
		if (!rs.disjoint || rs.spanCount == 0u) {
			rs.issued  = false;
			rs.pollAge = 0;
			continue;
		}
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disj{};
		const HRESULT hrD = m_ctx->GetData(rs.disjoint, &disj, sizeof(disj), D3D11_ASYNC_GETDATA_DONOTFLUSH);
		if (hrD == S_FALSE) {
			if (++rs.pollAge > 60u) { rs.issued = false; rs.pollAge = 0; }
			continue;
		}
		if (FAILED(hrD) || disj.Disjoint || disj.Frequency == 0) {
			rs.issued  = false;
			rs.pollAge = 0;
			continue;
		}
		uint64_t tsVal[kGpuProfMaxSpans + 1u] = {};
		bool stillPending = false;
		bool failed = false;
		for (uint32_t k = 0; k <= rs.spanCount; ++k) {
			if (!rs.ts[k]) { failed = true; break; }
			const HRESULT hrT = m_ctx->GetData(rs.ts[k], &tsVal[k], sizeof(uint64_t), D3D11_ASYNC_GETDATA_DONOTFLUSH);
			if (hrT == S_FALSE) { stillPending = true; break; }
			if (FAILED(hrT))    { failed = true; break; }
		}
		if (stillPending) {
			if (++rs.pollAge > 60u) { rs.issued = false; rs.pollAge = 0; }
			continue;
		}
		if (!failed) {
			double sum[5] = {};
			const double scale = 1000.0 / static_cast<double>(disj.Frequency);
			for (uint32_t i = 0; i < rs.spanCount; ++i) {
				const uint8_t b = rs.bucket[i];
				if (b < 5u && tsVal[i + 1u] >= tsVal[i])
					sum[b] += static_cast<double>(tsVal[i + 1u] - tsVal[i]) * scale;
			}
			for (int b = 0; b < 5; ++b) {
				const float prev = m_gpuProfMs[b].load(std::memory_order_relaxed);
				const float cur  = static_cast<float>(sum[b]);
				m_gpuProfMs[b].store((prev <= 0.0f) ? cur : (prev * 0.8f + cur * 0.2f), std::memory_order_relaxed);
			}
		}
		rs.issued  = false;
		rs.pollAge = 0;
	}

	if ((++m_gpuProfTick % 20u) != 0u) return;
	auto &ws = m_gpuProf[m_gpuProfWrite];
	if (ws.issued || !ws.disjoint || !ws.ts[0]) return;
	ws.spanCount    = 0;
	ws.pollAge      = 0;
	m_gpuProfActive = true;
	m_ctx->Begin(ws.disjoint);
}

void D3D11Executor::SwitchGpuProfBucket(GpuProfBucket next)
{
	if (!m_gpuProfActive) return;
	const uint8_t nb = static_cast<uint8_t>(next);
	if (nb == m_gpuProfCurBucket) return;
	auto &ws = m_gpuProf[m_gpuProfWrite];
	if (m_gpuProfCurBucket < 5u && ws.spanCount < kGpuProfMaxSpans && ws.ts[ws.spanCount + 1u]) {
		ws.bucket[ws.spanCount] = m_gpuProfCurBucket;
		++ws.spanCount;
		m_ctx->End(ws.ts[ws.spanCount]);
	} else if (m_gpuProfCurBucket >= 5u && ws.spanCount == 0u && ws.ts[0]) {
		m_ctx->End(ws.ts[0]);
	}
	m_gpuProfCurBucket = nb;
}

void D3D11Executor::EndGpuProfFrame()
{
	if (!m_gpuProfActive) return;
	auto &ws = m_gpuProf[m_gpuProfWrite];
	if (m_gpuProfCurBucket < 5u && ws.spanCount < kGpuProfMaxSpans && ws.ts[ws.spanCount + 1u]) {
		ws.bucket[ws.spanCount] = m_gpuProfCurBucket;
		++ws.spanCount;
		m_ctx->End(ws.ts[ws.spanCount]);
	}
	m_ctx->End(ws.disjoint);
	ws.issued          = (ws.spanCount > 0u);
	ws.pollAge         = 0;
	if (ws.issued)
		m_gpuProfWrite = (m_gpuProfWrite + 1u) % kGpuProfSlots;
	m_gpuProfActive    = false;
	m_gpuProfCurBucket = static_cast<uint8_t>(GpuProfBucket::Count);
}

void D3D11Executor::GetGpuBreakdownMs(float outMs[5]) const
{
	for (int b = 0; b < 5; ++b)
		outMs[b] = m_gpuProfMs[b].load(std::memory_order_relaxed);
}

void D3D11Executor::FlushShadowCbRing()
{
	if (!m_cbRingCpuShadow || !m_cbReplayValid || !m_cbRing || m_cbRingOff == 0u || !m_ctx)
		return;
	if (m_cbRingOff > m_cbRingGpuConsts) {
		uint32_t newConsts = m_cbRingGpuConsts ? m_cbRingGpuConsts : 16384u;
		while (newConsts < m_cbRingOff && newConsts < m_cbRingMaxConsts) newConsts <<= 1u;
		if (newConsts > m_cbRingMaxConsts) newConsts = m_cbRingMaxConsts;
		if (m_cbRingOff > newConsts || !m_dev) { m_cbReplayValid = false; return; }
		D3D11_BUFFER_DESC bd{ newConsts * 16u, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
		ID3D11Buffer *nb = nullptr;
		if (FAILED(m_dev->CreateBuffer(&bd, nullptr, &nb)) || !nb) { m_cbReplayValid = false; return; }
		m_cbRing->Release();
		m_cbRing = nb;
		m_cbRingGpuConsts = newConsts;
		InvalidateReplayCl();
	}
	D3D11_MAPPED_SUBRESOURCE ms{};
	if (SUCCEEDED(m_ctx->Map(m_cbRing, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
		memcpy(ms.pData, m_cbRingCpu.data(), static_cast<size_t>(m_cbRingOff) * 16u);
		m_ctx->Unmap(m_cbRing, 0);
	} else {
		m_cbReplayValid = false;
	}
}

} // namespace mc::gfx
