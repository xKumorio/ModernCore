// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "core/patch.h"
#include "sim/renderer_opt.h"
#include "sim/replay_frustum.h"
#include <cstdio>
#include <initializer_list>

int main()
{
	int failures = 0;
	for (unsigned mask = 0; mask < 32; ++mask) {
		const bool nearOrFacing = (mask & 1) != 0;
		const bool loaded = (mask & 2) != 0;
		const bool occluded = (mask & 4) != 0;
		const bool priority = (mask & 8) != 0;
		const int pending = (mask & 16) ? 1 : 0;
		// GTA 1.0 US ScanSectorList, 0x554987..0x5549B9. Occlusion jumps to the queue check.
		const bool urgent = nearOrFacing && !loaded && !occluded;
		const bool expected = urgent || (nearOrFacing && loaded) || !priority || !pending;
		uint8_t flag = priority;
		const bool request = mc::sim::ShouldRequestSectorModel(nearOrFacing, loaded, occluded, flag, pending);
		if (request != expected || flag != (priority || urgent)) {
			printf("FAIL near=%d loaded=%d occluded=%d priority=%d pending=%d request=%d flag=%d\n",
			       nearOrFacing, loaded, occluded, priority, pending, request, flag);
			++failures;
		}
	}
	// Extra sectors run before the native scan. An unloaded model must not consume its scan code.
	// A resident RenderWare object can have a zero low address byte.
	alignas(256) uint8_t entity[64]{};
	alignas(void *) uint8_t model[64]{};
	auto &modelObject = *reinterpret_cast<void **>(model + 0x1C);
	void *models[] = {nullptr, model};
	int marked = 0, requests = 0, draws = 0;
	auto scan = [&](int frame, bool extra) {
		if (marked == frame || (extra && !mc::sim::ReplayEntityResident(entity, 1, models, 2, models))) return;
		marked = frame;
		if (modelObject) ++draws;
		else ++requests;
	};
	scan(1, true);
	if (marked || requests) ++failures;
	scan(1, false);
	scan(1, false);
	if (requests != 1 || marked != 1) ++failures;
	modelObject = entity;
	scan(2, true);
	scan(2, false);
	if (draws != 1 || requests != 1) ++failures;
	void *relocated[] = {nullptr, nullptr};
	if (mc::sim::ReplayEntityResident(entity, 1, models, 2, relocated)) ++failures;
	for (int id : {-1, 0, 2, 65535})
		if (mc::sim::ReplayEntityResident(entity, id, models, 2, models)) ++failures;
	*reinterpret_cast<void **>(entity + 0x18) = model;
	if (!mc::sim::ReplayEntityResident(entity, 0, models, 2, models)) ++failures;
	// At 20 Hz the replay shell includes a model 20 m behind the camera.
	mc::sim::ReplayFrustum frustum;
	frustum.Update(20, true, true, 0.0f, 1.0f);
	for (unsigned mode = 0; mode < 4; ++mode) {
		bool wideScan = (mode & 1) != 0;
		bool widePhase = (mode & 2) != 0;
		float forward = -20.0f;
		int calls = 0;
		auto onScreen = [&] {
			++calls;
			return forward > 0.0f || ((wideScan || widePhase) && -forward < frustum.nearShellR);
		};
		const bool before = onScreen();
		if (mc::sim::InStreamingView(wideScan, widePhase, onScreen)) {
			printf("FAIL replay-only model entered the streaming queue (mode=%u)\n", mode);
			++failures;
		}
		if (onScreen() != before || before != (mode != 0))
			++failures;
		forward = 20.0f;
		if (!mc::sim::InStreamingView(wideScan, widePhase, onScreen) || calls != 4 ||
		    wideScan != bool(mode & 1) || widePhase != bool(mode & 2))
			++failures;
	}
	// Model info table capacity & negative-ID rules (stock 20000, SA-MP 0.3.DL center-biased int16 [-32768..32767], FLA uint16).
	if (mc::ComputeModelInfoCount(0x00A9B0C8u, false, true, 20000, true, 20000) != 20000) ++failures;
	if (mc::ComputeModelInfoCount(0x12340000u, false, true, 20000, true, 20000) != 32768) ++failures;
	if (mc::ComputeModelInfoCount(0x12340000u, true,  true, 20000, true, 20000) != 65535) ++failures;
	if (mc::ComputeModelInfoCount(0x12340000u, true,  true, 100000, true, 20000) != 100000) ++failures;
	if (mc::ComputeModelInfoCount(0x12340000u, false, false, 0, false, 0) != 32768) ++failures;
	if (mc::ComputeModelInfoCount(0x12340000u, true,  false, 0, false, 0) != 65535) ++failures;
	if (mc::ComputeModelInfoMinId(0x00A9B0C8u, false, 32768u * sizeof(void *)) != 0) ++failures;
	if (mc::ComputeModelInfoMinId(0x12340000u, true,  32768u * sizeof(void *)) != 0) ++failures;
	if (mc::ComputeModelInfoMinId(0x12340000u, false, 0u) != 0) ++failures;
	if (mc::ComputeModelInfoMinId(0x12340000u, false, 30000u * sizeof(void *)) != -30000) ++failures;
	if (mc::ComputeModelInfoMinId(0x12340000u, false, 50000u * sizeof(void *)) != -32768) ++failures;
	if (!mc::IsValidModelInfoId(-12133, -32768, 32768, false)) ++failures;
	if (mc::IsValidModelInfoId(-12133, 0, 32768, false)) ++failures;
	if (mc::IsValidModelInfoId(-1, -32768, 32768, false)) ++failures;
	if (mc::IsValidModelInfoId(0xFFFF, 0, 65535, true)) ++failures;
	if (!mc::IsValidModelInfoId(25000, -32768, 32768, false)) ++failures;
	// Center-biased table ReplayEntityResident with negative 0.3.DL custom object IDs.
	alignas(256) uint8_t negEntity[64]{};
	void *centerBuf[8] = {nullptr, model, nullptr, nullptr, nullptr, model, nullptr, nullptr};
	void **centerModels = centerBuf + 4; // index -3 -> centerBuf[1] == model, index -1 -> centerBuf[3] == nullptr
	if (!mc::sim::ReplayEntityResident(negEntity, -3, centerModels, 4, centerModels, -4)) ++failures;
	if (mc::sim::ReplayEntityResident(negEntity, -1, centerModels, 4, centerModels, -4)) ++failures;
	if (mc::sim::ReplayEntityResident(negEntity, -3, centerModels, 4, centerModels, 0)) ++failures;
	printf("sector_streaming: 32 queue cases + 4 view modes + 19 model table cases, failures=%d\n", failures);
	return failures != 0;
}
