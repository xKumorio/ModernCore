// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0.
#pragma comment(lib, "d3d11.lib")
#include <d3d9.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdio>
#include <memory>
#include <unordered_map>
#include <vector>

#define private public
#include "gfx/retained_gpu.h"
#undef private
#include "gfx/retained_motion_gpu.cpp"

namespace {

uint32_t g_attachId = 0;
bool g_vehicle = false;

} // namespace

namespace mc {
void LogWarn(const char *, ...) {}
}

namespace mc::input {
Camera1000Hz &Camera1000Hz::Instance()
{
	static Camera1000Hz camera;
	return camera;
}
}

namespace mc::retained {
bool HasLocalLivePose() { return true; }
bool HasLocalLivePoseForFrame(uint32_t) { return true; }

bool ReadLocalAttachLiveDeltas(uint32_t, LiveAttachBatch &batch, int64_t)
{
	if (g_attachId == 0u) return false;
	batch = {};
	batch.boneCount = batch.idCount = 1u;
	batch.ids[0] = g_attachId;
	batch.deltas[0].deltaPos[0] = 0.75f;
	batch.deltas[0].deltaQuat[3] = 1.0f;
	return true;
}

bool ReadLocalVehicleLiveDelta(uint32_t, uint32_t *ids, uint32_t &count, LiveRigidDelta &delta, int64_t)
{
	if (!g_vehicle) return false;
	delta = {};
	delta.deltaPos[0] = 1.5f;
	delta.deltaQuat[3] = 1.0f;
	ids[0] = 2u;
	count = 1u;
	return true;
}

bool ReadLocalTrailerLiveDelta(uint32_t, uint32_t *, uint32_t &count, LiveRigidDelta &, int64_t)
{
	count = 0u;
	return false;
}
}

namespace {

using Microsoft::WRL::ComPtr;
using mc::gfx::GpuMotionDelta;
using mc::gfx::RetainedGpuRenderer;

bool CheckMotion(RetainedGpuRenderer &renderer, ID3D11Buffer *readback, uint32_t id,
                 float expectedPivotW, float expectedX, const char *label)
{
	GpuMotionDelta cpu{};
	if (!renderer.GetMotionDelta(id, cpu)) return false;
	renderer.m_ctx->CopyResource(readback, renderer.m_motionBuf[renderer.m_ringIdx]);
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (FAILED(renderer.m_ctx->Map(readback, 0u, D3D11_MAP_READ, 0u, &mapped))) return false;
	const auto gpu = static_cast<const GpuMotionDelta *>(mapped.pData)[id];
	renderer.m_ctx->Unmap(readback, 0u);
	const bool ok = cpu.pivot[3] == expectedPivotW && cpu.negDeltaPos[0] == expectedX &&
	                gpu.pivot[3] == expectedPivotW && gpu.negDeltaPos[0] == expectedX;
	if (!ok) {
		std::fprintf(stderr, "[FAIL] %s expected (%g, %g), CPU (%g, %g), WARP (%g, %g)\n", label,
		             expectedPivotW, expectedX, cpu.pivot[3], cpu.negDeltaPos[0], gpu.pivot[3], gpu.negDeltaPos[0]);
	}
	return ok;
}

bool Run(ID3D11Device *device, ID3D11DeviceContext *ctx, bool defaultRing)
{
	auto renderer = std::make_unique<RetainedGpuRenderer>();
	renderer->m_dev = device;
	renderer->m_ctx = ctx;
	renderer->m_useDefaultSrvRing = defaultRing;
	renderer->m_ringCount = 1u;
	if (!renderer->InitMotionResources()) return false;

	D3D11_BUFFER_DESC staging{};
	renderer->m_motionBuf[0]->GetDesc(&staging);
	staging.Usage = D3D11_USAGE_STAGING;
	staging.BindFlags = 0u;
	staging.MiscFlags = 0u;
	staging.StructureByteStride = 0u;
	staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Buffer> readback;
	if (FAILED(device->CreateBuffer(&staging, nullptr, readback.GetAddressOf()))) {
		renderer->ShutdownMotionResources();
		return false;
	}

	GpuMotionDelta baseline[3]{};
	for (auto &delta : baseline) delta.backQuat[3] = 1.0f;
	baseline[1].pivot[3] = 0.125f;
	baseline[1].negDeltaPos[0] = -0.125f;
	baseline[2].pivot[3] = 0.25f;
	baseline[2].negDeltaPos[0] = -0.25f;
	renderer->UploadMotionDeltas(baseline, 3u);

	int failures = 0;
	auto expect = [&](uint32_t id, float pivotW, float x, const char *label) {
		if (!CheckMotion(*renderer, readback.Get(), id, pivotW, x, label)) ++failures;
	};
	g_attachId = 1u;
	g_vehicle = true;
	renderer->ApplyLiveLocalMotionOverrides(ctx, 7u);
	expect(1u, -1.0f, 0.75f, "fresh accessory pose");
	expect(2u, -1.0f, 1.50f, "fresh vehicle pose");

	g_attachId = 0u;
	renderer->ApplyLiveLocalMotionOverrides(ctx, 7u);
	expect(1u, 0.125f, -0.125f, "missing accessory with vehicle still live");
	expect(2u, -1.0f, 1.50f, "vehicle remains live after accessory expires");

	g_attachId = 1u;
	g_vehicle = false;
	renderer->ApplyLiveLocalMotionOverrides(ctx, 7u);
	expect(1u, -1.0f, 0.75f, "accessory pose returns");
	expect(2u, 0.25f, -0.25f, "missing vehicle with accessory still live");

	g_attachId = 0u;
	renderer->ApplyLiveLocalMotionOverrides(ctx, 7u);
	expect(1u, 0.125f, -0.125f, "missing all live poses restores the captured accessory");
	expect(2u, 0.25f, -0.25f, "missing all live poses keeps the captured vehicle");

	g_attachId = 1u;
	renderer->ApplyLiveLocalMotionOverrides(ctx, 7u);
	g_attachId = 3u;
	renderer->ApplyLiveLocalMotionOverrides(ctx, 7u);
	expect(1u, 0.125f, -0.125f, "out-of-range pose cannot leave a stale GPU override");
	g_attachId = 0u;

	renderer->ShutdownMotionResources();
	std::printf("Replay live motion (%s) %d failures\n", defaultRing ? "UpdateSubresource" : "Map", failures);
	return failures == 0;
}

} // namespace

int main()
{
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> ctx;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0u, nullptr, 0u, D3D11_SDK_VERSION,
	                             device.GetAddressOf(), nullptr, ctx.GetAddressOf()))) return 2;
	const bool dynamic = Run(device.Get(), ctx.Get(), false);
	const bool defaultRing = Run(device.Get(), ctx.Get(), true);
	return dynamic && defaultRing ? 0 : 1;
}
