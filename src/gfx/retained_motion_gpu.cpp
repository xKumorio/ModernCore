// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "retained_gpu.h"
#include "mapped_upload.h"
#include "../core/log.h"
#include "../core/debug_drive.h"
#include "../input/camera_1000hz.h"
#include "../core/local_live_pose_iface.h"

#include <algorithm>
#include <string.h>

namespace mc::gfx {

bool RetainedGpuRenderer::InitMotionResources()
{
	if (!m_dev) return false;
	D3D11_BUFFER_DESC bd{};
	bd.ByteWidth           = kMaxMotionEntities * sizeof(GpuMotionDelta);
	bd.Usage               = m_useDefaultSrvRing ? D3D11_USAGE_DEFAULT : D3D11_USAGE_DYNAMIC;
	bd.BindFlags           = D3D11_BIND_SHADER_RESOURCE;
	bd.CPUAccessFlags      = m_useDefaultSrvRing ? 0u : D3D11_CPU_ACCESS_WRITE;
	bd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	bd.StructureByteStride = sizeof(GpuMotionDelta);

	D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
	sd.Format              = DXGI_FORMAT_UNKNOWN;
	sd.ViewDimension       = D3D11_SRV_DIMENSION_BUFFER;
	sd.Buffer.FirstElement = 0;
	sd.Buffer.NumElements  = kMaxMotionEntities;

	GpuMotionDelta ident{};
	ident.backQuat[3] = 1.0f;
	ResetMotionDeltas();

	for (uint32_t i = 0; i < m_ringCount; ++i) {
		m_motionUseDefault[i] = m_useDefaultSrvRing;
		if (FAILED(m_dev->CreateBuffer(&bd, nullptr, &m_motionBuf[i])) || !m_motionBuf[i] ||
		    FAILED(m_dev->CreateShaderResourceView(m_motionBuf[i], &sd, &m_motionSrv[i])) || !m_motionSrv[i]) {
			LogWarn("RetainedGpu: MotionDelta buffer creation failed (slot=%u)", i);
			ShutdownMotionResources();
			return false;
		}
		if (m_ctx) {
			if (m_useDefaultSrvRing) {
				const D3D11_BOX bx{ 0u, 0u, 0u, static_cast<UINT>(sizeof(ident)), 1u, 1u };
				m_ctx->UpdateSubresource(m_motionBuf[i], 0, &bx, &ident, 0, 0);
			} else {
				D3D11_MAPPED_SUBRESOURCE ms{};
				if (SUCCEEDED(m_ctx->Map(m_motionBuf[i], 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
					const bool initialized = TryWriteMappedUpload(ms.pData, &ident, sizeof(ident));
					m_ctx->Unmap(m_motionBuf[i], 0);
					if (!initialized) {
						LogWarn("RetainedGpu: cannot initialize motion slot %u", i);
						ShutdownMotionResources();
						return false;
					}
				}
			}
		}
	}
	return true;
}

void RetainedGpuRenderer::ShutdownMotionResources()
{
	for (uint32_t i = 0; i < kRingCount; ++i) {
		if (m_motionSrv[i]) { m_motionSrv[i]->Release(); m_motionSrv[i] = nullptr; }
		if (m_motionBuf[i]) { m_motionBuf[i]->Release(); m_motionBuf[i] = nullptr; }
		m_motionUseDefault[i] = false;
		m_motionInvalid[i] = false;
	}
	m_motionCpuBase.clear();
	m_motionCpuCache.clear();
	m_motionHasLiveOverrides = false;
}

void RetainedGpuRenderer::ResetMotionDeltas()
{
	GpuMotionDelta ident{};
	ident.backQuat[3] = 1.0f;
	m_motionCpuBase.assign(1u, ident);
	m_motionCpuCache.assign(1u, ident);
	m_motionHasLiveOverrides = false;
	m_motionBindingChanged = false;
}

bool RetainedGpuRenderer::WriteMotionDeltas(ID3D11DeviceContext *ctx, const GpuMotionDelta *deltas, uint32_t count)
{
	auto *&buf = m_motionBuf[m_ringIdx];
	auto *&srv = m_motionSrv[m_ringIdx];
	if (!buf) return false;
	const UINT bytes = count * static_cast<UINT>(sizeof(GpuMotionDelta));
	if (!m_motionUseDefault[m_ringIdx]) {
		D3D11_MAPPED_SUBRESOURCE ms{};
		if (FAILED(ctx->Map(buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
		const bool copied = TryWriteMappedUpload(ms.pData, deltas, bytes);
		ctx->Unmap(buf, 0);
		if (copied) {
			m_motionInvalid[m_ringIdx] = false;
			return true;
		}
		if (!m_motionInvalid[m_ringIdx])
			LogWarn("RetainedGpu: motion slot %u write failed, recreating it for UpdateSubresource", m_ringIdx);
		m_motionInvalid[m_ringIdx] = true;
		m_motionBindingChanged = true;
		D3D11_BUFFER_DESC desc{};
		buf->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_DEFAULT;
		desc.CPUAccessFlags = 0;
		D3D11_SHADER_RESOURCE_VIEW_DESC view{};
		srv->GetDesc(&view);
		ID3D11Buffer *replacement = nullptr;
		if (FAILED(m_dev->CreateBuffer(&desc, nullptr, &replacement))) return false;
		ID3D11ShaderResourceView *replacementView = nullptr;
		if (FAILED(m_dev->CreateShaderResourceView(replacement, &view, &replacementView))) {
			replacement->Release();
			return false;
		}
		srv->Release();
		buf->Release();
		srv = replacementView;
		buf = replacement;
		m_motionUseDefault[m_ringIdx] = true;
	}
	const D3D11_BOX box{ 0u, 0u, 0u, bytes, 1u, 1u };
	ctx->UpdateSubresource(buf, 0, &box, deltas, 0, 0);
	m_motionInvalid[m_ringIdx] = false;
	return true;
}

void RetainedGpuRenderer::UploadMotionDeltas(const GpuMotionDelta *deltas, uint32_t count)
{
	if (!m_ctx || !deltas || count == 0) return;
	const uint32_t clamped = (std::min)(count, kMaxMotionEntities);
	m_motionCpuBase.assign(deltas, deltas + clamped);
	m_motionCpuCache = m_motionCpuBase;
	if (!WriteMotionDeltas(m_ctx, deltas, clamped)) return;
	m_motionBufDiscarded = true;
	m_motionHasLiveOverrides = false;
	// On origIdle() (isReplay==false), patch local weapon/vehicle slots ONLY when Camera is also on the live timeline!
	// When liveViewOverride==nullptr (e.g. MaxFps <= SimHz / downsample), camera+world+ped+weapon are already 1:1 synced.
	if (!m_prepSkipDraw && m_curHasLiveView && mc::retained::HasLocalLivePoseForFrame(m_curFrameSeq))
		ApplyLiveLocalMotionOverrides();
}

bool RetainedGpuRenderer::GetMotionDelta(uint32_t motionId, GpuMotionDelta &out) const
{
	if (m_motionInvalid[m_ringIdx] || motionId == 0u || motionId >= m_motionCpuCache.size())
		return false;
	out = m_motionCpuCache[motionId];
	return true;
}

void RetainedGpuRenderer::ApplyLiveLocalMotionOverrides(ID3D11DeviceContext *ctxOverride, uint32_t frameSeqOverride)
{
	ID3D11DeviceContext *ctx = ctxOverride ? ctxOverride : m_ctx;
	const uint32_t fSeq = (frameSeqOverride != 0u) ? frameSeqOverride : m_curFrameSeq;
	if (!ctx || m_motionCpuBase.size() <= 1u)
		return;
	ID3D11Buffer *buf = m_motionBuf[m_ringIdx];
	if (!buf) return;
	if (!mc::retained::HasLocalLivePoseForFrame(fSeq)) {
		if (!m_motionHasLiveOverrides) return;
		m_motionCpuCache = m_motionCpuBase;
		D3D11_MAPPED_SUBRESOURCE ms{};
		if (SUCCEEDED(ctx->Map(buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms)) && ms.pData) {
			memcpy(ms.pData, m_motionCpuCache.data(), m_motionCpuCache.size() * sizeof(GpuMotionDelta));
			ctx->Unmap(buf, 0);
		}
		m_motionHasLiveOverrides = false;
		return;
	}

	int64_t evalQpc = mc::input::Camera1000Hz::Instance().LastRtEvalQpc();
	if (evalQpc <= 0) {
		LARGE_INTEGER nowLi{};
		QueryPerformanceCounter(&nowLi);
		evalQpc = nowLi.QuadPart;
	}

	mc::retained::LiveAttachBatch att{};
	const bool hasA = mc::retained::ReadLocalAttachLiveDeltas(fSeq, att, evalQpc);

	uint32_t vehIds[mc::retained::kMaxLocalMotionSlots]{};
	uint32_t vehCnt = 0u;
	mc::retained::LiveRigidDelta vehD{};
	const bool hasV = mc::retained::ReadLocalVehicleLiveDelta(fSeq, vehIds, vehCnt, vehD, evalQpc);
	uint32_t trIds[mc::retained::kMaxLocalTrailerSlots]{};
	uint32_t trCnt = 0u;
	mc::retained::LiveRigidDelta trD{};
	const bool hasT = mc::retained::ReadLocalTrailerLiveDelta(fSeq, trIds, trCnt, trD, evalQpc);
	auto *diag = hasV && g_driveExec && g_driveExec->seq == fSeq ? g_driveExec : nullptr;

	// Replay reuses the motion buffer, so expiry must overwrite the last live pose.
	if (!hasA && !hasV && !hasT && !m_motionHasLiveOverrides) return;

	m_motionCpuCache = m_motionCpuBase;
	bool patched = false;
	auto patchOne = [&](uint32_t mid, const mc::retained::LiveRigidDelta &d, bool isAttach) {
		if (mid == 0u || mid >= m_motionCpuCache.size()) return;
		GpuMotionDelta &dst = m_motionCpuCache[mid];
		dst.pivot[0]       = d.pivot[0];
		dst.pivot[1]       = d.pivot[1];
		dst.pivot[2]       = d.pivot[2];
		dst.pivot[3]       = -1.0f; // sentinel: shader applies exact effU = 1.0f live rigid override
		dst.negDeltaPos[0] = d.deltaPos[0];
		dst.negDeltaPos[1] = d.deltaPos[1];
		dst.negDeltaPos[2] = d.deltaPos[2];
		dst.negDeltaPos[3] = isAttach ? 1.0f : 0.0f; // Weapons & accessories track 0ms localAimRot in lockstep with ped skeleton
		dst.backQuat[0]    = d.deltaQuat[0];
		dst.backQuat[1]    = d.deltaQuat[1];
		dst.backQuat[2]    = d.deltaQuat[2];
		dst.backQuat[3]    = d.deltaQuat[3];
		patched = true;
	};
	if (hasA) {
		for (uint32_t i = 0; i < att.idCount; ++i) {
			const uint32_t g = att.groupOfId[i];
			if (g < att.boneCount) patchOne(att.ids[i], att.deltas[g], true);
		}
	}
	if (hasV) {
		for (uint32_t i = 0; i < vehCnt; ++i) patchOne(vehIds[i], vehD, false);
		if (diag) {
			for (uint32_t i = 0; i < vehCnt; ++i) {
				if (!vehIds[i] || vehIds[i] >= m_motionCpuCache.size()) diag->reasons |= DebugDriveExec::InvalidSlot;
				else ++diag->applied;
			}
		}
	}
	if (hasT) {
		for (uint32_t i = 0; i < trCnt; ++i) patchOne(trIds[i], trD, false);
	}
	if (!patched && !m_motionHasLiveOverrides) return;

	const uint32_t count = static_cast<uint32_t>(m_motionCpuCache.size());
	if (WriteMotionDeltas(ctx, m_motionCpuCache.data(), count)) {
		m_motionHasLiveOverrides = patched;
		return;
	}
	if (diag) {
		diag->applied = 0;
		diag->reasons |= DebugDriveExec::UploadFailed;
	}
}

} // namespace mc::gfx
