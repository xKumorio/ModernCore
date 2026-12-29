// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "d3d11_device9.h"
#include "../core/log.h"
#include <utility>

namespace mc::gfx {

void ProxyD3D11Device9::PrewarmSkinShaders()
{
	// A ped that walks under one more lamp needs another shader at once, and the world waits for the compiler.
	// Ask RW for those shaders in advance and compile up to PrewarmLimit() in parallel across workers (#390502),
	// leaving dedicated headroom inside VertexCompileJob::kMaxActive for urgent live-draw compilations.
	if (GetCurrentThreadId() != m_simThreadId || m_presenter.MeasuredRenderFps() <= 0.0f || m_presenter.IsDeviceRemoved())
		return;
	const auto *cache = GetRwSkinShaderCache();
	if (!cache) return;
	const unsigned limit = VertexCompileJob::PrewarmLimit();
	for (unsigned launched = 0u; launched < limit && VertexCompileJob::ActiveCount() < limit; ++launched) {
		if (!m_skinPrewarm.Step(*cache, m_vsReceived, [this, limit](RwVertexShaderCache::GetFn get, uint32_t key) {
			// Once RW asks for a shader, failing to start a worker would otherwise compile it inline.
			m_skinPrewarmJob = VertexCompileJob::Reserve(m_presenter.Device(), limit);
			if (!m_skinPrewarmJob) return false;
			uint8_t constants[8]{};
			get(&key, constants);
			if (auto *unused = std::exchange(m_skinPrewarmJob, nullptr)) unused->Cancel();
			return true;
		})) break;
		const uint32_t built = m_skinPrewarm.Built();
		if (m_skinPrewarm.Stopped()) {
			LogWarn("Skin shader prewarm: stopped after %u, the shader did not reach this device", built);
			break;
		}
		if (built == 1u || built % (_countof(kPedSkinKeys) * kSkinMaxLights) == 0u)
			LogInfo("Skin shader prewarm: %u requested", built);
	}
}

} // namespace mc::gfx
