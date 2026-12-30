// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include "../src/core/rw_types.h"
#include "../src/retained/ped_skin_pack.h"

#include <limits>
#include <stdio.h>
#include <stdlib.h>

using namespace mc::rw;
using namespace mc::retained;

static int g_fails = 0;
#define CHECK(expr) do { if (!(expr)) { printf("[FAIL] line %d: %s\n", __LINE__, #expr); ++g_fails; } } while (0)

int main()
{
	// 1. Child RwFrame dirty check must observe root->privateFlags bit 0 (RwFrameGetLTM 0x007F0990).
	RwFrame root{};
	RwFrame child{};
	root.root  = &root;
	child.root = &root;

	root.object.privateFlags  = 0x00u;
	child.object.privateFlags = 0x00u;
	CHECK(IsFrameLtmClean(&root));
	CHECK(IsFrameLtmClean(&child));

	// RwFrameUpdateObjects(root) sets bits 0..3 on root only, leaving child->privateFlags == 0.
	root.object.privateFlags = 0x0Fu;
	CHECK(!IsFrameLtmClean(&root));
	CHECK(!IsFrameLtmClean(&child));

	// Root bit 0 only (hierarchy dirty) must also force LTM sync on child.
	root.object.privateFlags = 0x01u;
	CHECK(!IsFrameLtmClean(&child));

	// Clean root with locally dirty child (bit 2) must force LTM sync on child.
	root.object.privateFlags  = 0x00u;
	child.object.privateFlags = 0x04u;
	CHECK(IsFrameLtmClean(&root));
	CHECK(!IsFrameLtmClean(&child));

	// Null root pointer falls back to inspecting the frame itself.
	child.root = nullptr;
	child.object.privateFlags = 0x00u;
	CHECK(IsFrameLtmClean(&child));
	child.object.privateFlags = 0x01u;
	CHECK(!IsFrameLtmClean(&child));

	// 2. Single used-bone rigid skinning (maxWeights==1, numUsedBones==1) must use usedBoneList[0].
	{
		const float rawW[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		const uint8_t used[1] = { 17u };
		uint32_t pw = 0u, pb = 0u;
		PackSkinVertexWeights(rawW, 0u, 1u, 32u, 1u, used, pw, pb);
		CHECK(pw == 255u);
		CHECK(pb == 17u);
	}

	// 3. maxWeights==2 must ignore uninitialized huge/NaN tail weights in slots 2..3.
	{
		const float rawW[4] = { 0.6f, 0.4f, 1e20f, std::numeric_limits<float>::quiet_NaN() };
		const uint32_t rawIdx = 5u | (8u << 8u) | (0u << 16u) | (1u << 24u);
		uint32_t pw = 0u, pb = 0u;
		PackSkinVertexWeights(rawW, rawIdx, 2u, 32u, 20u, nullptr, pw, pb);
		CHECK((pw & 0xFFu) == 153u);
		CHECK(((pw >> 8u) & 0xFFu) == 102u);
		CHECK(((pw >> 16u) & 0xFFu) == 0u);
		CHECK(((pw >> 24u) & 0xFFu) == 0u);
		CHECK((pb & 0xFFu) == 5u);
		CHECK(((pb >> 8u) & 0xFFu) == 8u);
		CHECK(((pb >> 16u) & 0xFFu) == 0u);
		CHECK(((pb >> 24u) & 0xFFu) == 0u);
	}

	// 4. Out-of-range bone indices & NaN weights are stripped before renormalization.
	{
		const float rawW[4] = { 0.25f, 0.5f, 0.25f, std::numeric_limits<float>::infinity() };
		const uint32_t rawIdx = 3u | (99u << 8u) | (7u << 16u) | (2u << 24u);
		uint32_t pw = 0u, pb = 0u;
		PackSkinVertexWeights(rawW, rawIdx, 4u, 32u, 20u, nullptr, pw, pb);
		CHECK((pw & 0xFFu) == 128u);
		CHECK(((pw >> 8u) & 0xFFu) == 0u);
		CHECK(((pw >> 16u) & 0xFFu) == 128u);
		CHECK(((pw >> 24u) & 0xFFu) == 0u);
		CHECK((pb & 0xFFu) == 3u);
		CHECK(((pb >> 16u) & 0xFFu) == 7u);
	}

	// 5. Stock vs foreign RpSkinD3D9AtomicAllInOneNode privateData callbacks.
	{
		const uintptr_t stock[7] = { 0x00756DF0u, 0x007C8600u, 0x007C8060u, 0x007C8100u, 0x007C8200u, 0u, 0u };
		CHECK(AreSkinPipelineCallbacksStock(stock));
		uintptr_t foreign[7] = { 0x00756DF0u, 0x007C8600u, 0x51CA1234u, 0u, 0u, 0u, 0u };
		CHECK(!AreSkinPipelineCallbacksStock(foreign));
		CHECK(AreSkinPipelineCallbacksStock(nullptr));
		// The log line that names the replaced entries walks the same predicate, so it has to agree with
		// the check on both edges of the image.
		CHECK(IsStockSkinCallback(0u));
		CHECK(IsStockSkinCallback(0x00401000u));
		CHECK(IsStockSkinCallback(0x00856FFFu));
		CHECK(!IsStockSkinCallback(0x00400FFFu));
		CHECK(!IsStockSkinCallback(0x00857000u));
	}

	// 6. Shaders left bound by the previous RW draw do not push the ped to the native path; foreign ones do.
	{
		int vs = 0, ps = 0, other = 0;
		const uintptr_t v = reinterpret_cast<uintptr_t>(&vs), p = reinterpret_cast<uintptr_t>(&ps);
		CHECK(AreBoundShadersRwLeftovers(nullptr, nullptr, 0u, 0u));
		CHECK(AreBoundShadersRwLeftovers(nullptr, nullptr, v, p));
		CHECK(AreBoundShadersRwLeftovers(&vs, &ps, v, p));
		CHECK(AreBoundShadersRwLeftovers(&vs, nullptr, v, 0u));
		CHECK(!AreBoundShadersRwLeftovers(&vs, &other, v, p));
		CHECK(!AreBoundShadersRwLeftovers(&other, &ps, v, p));
		CHECK(!AreBoundShadersRwLeftovers(nullptr, &ps, 0u, 0u));                   // set past the RW cache
		CHECK(!AreBoundShadersRwLeftovers(&vs, &ps, 0xFFFFFFFFu, 0xFFFFFFFFu));      // cache invalidated
	}

	// 7. The second SkyGFX ped pass (ALPHAFUNC LESS, ZWrite off) is captured with the inverted alpha test.
	int ped = 0, otherPed = 0;
	const SkinHardPass first{ &ped, 100u, 128u };
	CHECK(!IsSkinSoftPass({}, &ped, 100u, 128u, true, false, true));
	CHECK(IsSkinSoftPass(first, &ped, 100u, 128u, true, false, true));
	CHECK(!IsSkinSoftPass(first, &otherPed, 100u, 128u, true, false, true));
	CHECK(!IsSkinSoftPass(first, &ped, 101u, 128u, true, false, true));
	CHECK(!IsSkinSoftPass(first, &ped, 100u, 127u, true, false, true));
	CHECK(!IsSkinSoftPass(first, &ped, 100u, 128u, true, false, false));
	CHECK(!IsSkinSoftPass(first, &ped, 100u, 128u, true, true, true));
	CHECK(!IsSkinSoftPass(first, &ped, 100u, 128u, false, false, true));
	CHECK(SkinAlphaTestFlags(true, true, false) == 8u);
	CHECK(SkinAlphaTestFlags(true, true, true) == 524288u);
	CHECK(SkinAlphaTestFlags(false, true, true) == 0u);
	CHECK(SkinAlphaTestFlags(false, true, false) == 0u);
	CHECK(SkinAlphaTestFlags(true, false, false) == 0u);

	// 8. Skinned ped lighting parity with GTA:SA _rpD3D9VertexShaderAtomicLighting (0x00761170, #513):
	//    rpGEOMETRYLIGHT enables ambient lighting even when the skin lacks rpGEOMETRYNORMALS,
	//    while directional diffuse lighting is zeroed without normals.
	{
		// Custom Blender/public skin with rpGEOMETRYLIGHT but no normals: ambient works, diffuse=0.
		const auto noNorm = ComputeSkinLightingProps(kRpGeomLight | kRpGeomTextured, false, true, 0.8f, 1.0f);
		CHECK(noNorm.useLighting);
		CHECK(noNorm.ambientScale == 0.8f);
		CHECK(noNorm.diffuseScale == 0.0f);

		// Same with rpGEOMETRYPRELIT + rpGEOMETRYLIGHT but no normals: ambient + prelit both active.
		const auto prelitNoNorm = ComputeSkinLightingProps(kRpGeomLight | kRpGeomPrelit, false, true, 1.0f, 1.0f);
		CHECK(prelitNoNorm.useLighting);
		CHECK(prelitNoNorm.ambientScale == 1.0f);
		CHECK(prelitNoNorm.diffuseScale == 0.0f);

		// Normals flag set in geometry flags, but extracted geometry has no normals buffer: diffuse=0.
		const auto nullNormBuf = ComputeSkinLightingProps(kRpGeomLight | kRpGeomNormals, false, true, 1.0f, 0.9f);
		CHECK(nullNormBuf.useLighting);
		CHECK(nullNormBuf.ambientScale == 1.0f);
		CHECK(nullNormBuf.diffuseScale == 0.0f);

		// Normal lit ped with normals: both ambient and diffuse active, including explicit 0.0f surfaceProps.
		const auto fullLit = ComputeSkinLightingProps(kRpGeomLight | kRpGeomNormals, true, true, 0.75f, 0.5f);
		CHECK(fullLit.useLighting && fullLit.ambientScale == 0.75f && fullLit.diffuseScale == 0.5f);

		const auto zeroProps = ComputeSkinLightingProps(kRpGeomLight | kRpGeomNormals, true, true, 0.0f, 0.0f);
		CHECK(zeroProps.useLighting && zeroProps.ambientScale == 0.0f && zeroProps.diffuseScale == 0.0f);

		// Null material defaults to 1.0f scales when lit.
		const auto nullMat = ComputeSkinLightingProps(kRpGeomLight | kRpGeomNormals, true, false, 0.0f, 0.0f);
		CHECK(nullMat.useLighting && nullMat.ambientScale == 1.0f && nullMat.diffuseScale == 1.0f);

		// Unlit prelit-only skin: lighting disabled.
		const auto unlit = ComputeSkinLightingProps(kRpGeomPrelit | kRpGeomNormals, true, true, 1.0f, 1.0f);
		CHECK(!unlit.useLighting && unlit.ambientScale == 0.0f && unlit.diffuseScale == 0.0f);
	}

	if (g_fails == 0) printf("[PASS] ped_skin_capture\n");
	return g_fails ? 1 : 0;
}
