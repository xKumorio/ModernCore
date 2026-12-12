// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "retained_gpu.h"
#include "../core/log.h"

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
	m_motionCpuCache.assign(1u, ident);

	for (uint32_t i = 0; i < m_ringCount; ++i) {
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
					memcpy(ms.pData, &ident, sizeof(ident));
					m_ctx->Unmap(m_motionBuf[i], 0);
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
	}
	m_motionCpuCache.clear();
}

void RetainedGpuRenderer::UploadMotionDeltas(const GpuMotionDelta *deltas, uint32_t count)
{
	if (!m_ctx || !deltas || count == 0) return;
	const uint32_t clamped = (std::min)(count, kMaxMotionEntities);
	m_motionCpuCache.assign(deltas, deltas + clamped);
	ID3D11Buffer *buf = m_motionBuf[m_ringIdx];
	if (!buf) return;
	if (m_useDefaultSrvRing) {
		const D3D11_BOX bx{ 0u, 0u, 0u, clamped * static_cast<UINT>(sizeof(GpuMotionDelta)), 1u, 1u };
		m_ctx->UpdateSubresource(buf, 0, &bx, deltas, 0, 0);
		m_motionBufDiscarded = true;
		return;
	}
	D3D11_MAPPED_SUBRESOURCE ms{};
	if (SUCCEEDED(m_ctx->Map(buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
		memcpy(ms.pData, deltas, static_cast<size_t>(clamped) * sizeof(GpuMotionDelta));
		m_ctx->Unmap(buf, 0);
		m_motionBufDiscarded = true;
	}
}

bool RetainedGpuRenderer::GetMotionDelta(uint32_t motionId, GpuMotionDelta &out) const
{
	if (motionId == 0u || motionId >= m_motionCpuCache.size())
		return false;
	out = m_motionCpuCache[motionId];
	return true;
}

} // namespace mc::gfx
