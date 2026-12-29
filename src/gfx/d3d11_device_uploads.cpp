// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_device9.h"
#include "d3d9_index_format.h"
#include "d3d9_rt_copy.h"
#include "d3d9_multisample.h"
#include "d3d9_decl_limit.h"
#include "d3d9_dim_limit.h"
#include "d3d11_formats.h"
#include "d3d11_shaders.h"
#include "front_buffer.h"
#include "../core/config.h"
#include "../core/debug_activity.h"
#include "../core/debug_diag.h"
#include "../core/full_log.h"
#include "../core/raster_read.h"
#include "../core/sentinel.h"
#include "../core/debug_session.h"
#include "../core/log.h"
#include "../core/slow_readback_log.h"

#include <algorithm>
#include <intrin.h>
#include <stdio.h>
#include <string.h>
#include <utility>

namespace mc::gfx {

void ProxyD3D11Device9::RecordGenerateMips(D11Texture9 *owner, ID3D11ShaderResourceView *srv)
{
	if (__readfsdword(0x24u) != m_simThreadId) {
		if (!owner || !srv) return;
		AsyncUploadOp op{};
		op.kind = AsyncUploadKind::GenMips; op.owner = owner; op.srv = srv;
		m_asyncUploads.PushRetainingOwner(std::move(op), *owner);
		return;
	}
	ApiLockGuard lock(&m_apiLock);
	auto &cmd = Cmd();
	cmd.Retain(owner);
	CmdGenerateMips c{ srv };
	cmd.Emit(CmdOp::GenerateMips, c);
}

void ProxyD3D11Device9::RecordGenerateMips(D11CubeTexture9 *owner, ID3D11ShaderResourceView *srv)
{
	if (!owner || !srv) return;
	ApiLockGuard lock(&m_apiLock);
	auto &cmd = Cmd();
	cmd.Retain(owner);
	CmdGenerateMips c{ srv };
	cmd.Emit(CmdOp::GenerateMips, c);
}

bool ProxyD3D11Device9::DrainAsyncUploads()
{
	if (!m_asyncUploads.HasPending())
		return true;
	bool retried;
	do {
		auto ops = m_asyncUploads.Take(&retried, !m_curCmd || m_curCmd->CanReplay());
		if (ops.empty()) return !retried;
		for (auto &op : ops) {
			if (!op.owner) continue;
			switch (op.kind) {
			case AsyncUploadKind::Vb: {
				auto *vb = static_cast<D11VertexBuffer9 *>(op.owner);
				if (!SubmitBufferUpload(vb, op.buf, op.a, op.bytes.data(), static_cast<uint32_t>(op.bytes.size()))) {
					m_asyncUploads.Retry(ops);
					return false;
				}
				vb->ReleasePrivate();
				break;
			}
			case AsyncUploadKind::Ib: {
				auto *ib = static_cast<D11IndexBuffer9 *>(op.owner);
				if (!SubmitBufferUpload(ib, op.buf, op.a, op.bytes.data(), static_cast<uint32_t>(op.bytes.size()))) {
					m_asyncUploads.Retry(ops);
					return false;
				}
				ib->ReleasePrivate();
				break;
			}
			case AsyncUploadKind::Tex2D: {
				auto *s = static_cast<D11Surface9 *>(op.owner);
				const bool bc = (op.f0 & 1u) != 0;
				const uint32_t h = op.d >> 16u;
				const uint32_t rows = bc ? (h + 3u) / 4u : h;
				if (static_cast<uint64_t>(rows) * op.e == op.bytes.size()) {
					if (!SubmitTextureUpload(s, op.tex, op.a, op.b, op.c, op.d & 0xFFFFu, h, op.bytes.data(),
					                    op.e, static_cast<uint32_t>(op.bytes.size()), op.f0, &op.bytes)) {
						m_asyncUploads.Retry(ops);
						return false;
					}
				} else
					LogWarn("Async texture upload size mismatch (%u rows, pitch %u, %zu bytes)", rows, op.e, op.bytes.size());
				s->ReleasePrivate();
				break;
			}
			case AsyncUploadKind::GenMips: {
				auto *t = static_cast<D11Texture9 *>(op.owner);
				RecordGenerateMips(t, op.srv);
				t->ReleasePrivate();
				break;
			}
			case AsyncUploadKind::TrimCpu: {
				auto *s = static_cast<D11Surface9 *>(op.owner);
				DeferTrimCpuBuf(s, op.e);
				s->ReleasePrivate();
				break;
			}
			}
			op.owner = nullptr;
		}
		m_asyncUploads.Recycle(ops, retried);
	} while (retried);
	return true;
}

void ProxyD3D11Device9::DiscardAsyncUploads()
{
	bool retried;
	do {
		auto ops = m_asyncUploads.Take(&retried);
		for (auto &op : ops) {
			if (!op.owner) continue;
			switch (op.kind) {
			case AsyncUploadKind::Vb:      static_cast<D11VertexBuffer9 *>(op.owner)->ReleasePrivate(); break;
			case AsyncUploadKind::Ib:      static_cast<D11IndexBuffer9 *>(op.owner)->ReleasePrivate(); break;
			case AsyncUploadKind::Tex2D:
			case AsyncUploadKind::TrimCpu: static_cast<D11Surface9 *>(op.owner)->ReleasePrivate(); break;
			case AsyncUploadKind::GenMips: static_cast<D11Texture9 *>(op.owner)->ReleasePrivate(); break;
			}
		}
		m_asyncUploads.Recycle(ops, retried);
	} while (retried);
}

} // namespace mc::gfx
