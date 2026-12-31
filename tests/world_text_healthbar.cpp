// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test for Issue #19 (Arizona RP #66935):
// Vanilla samp.dll CPlayerTags::DrawHealthBar (0.3.7-R1 0x068ACD / 0.3.7-R3-1 0x06CA3D) only skips
// rendering when health < 0.0f (fcomp 0.0f; fnstsw ax; test ah, 5; jnp). When an alive remote player
// has actual HP in (0, 1) (truncated to uint8_t byteHealth = 0 in OnFootSync -> m_fReportedHealth == 0.0f),
// vanilla SA-MP still draws the empty HP bar (black frame + dark-red background) and any armor bar above it.
// WorldTextL5 previously rejected health <= 0.0f in both WorldTextBridge and WorldTextGpuRenderer,
// causing the entire HP bar (and armor bar) to vanish on alive players.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "gdi32.lib")

#include "core/log.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/font_atlas.h"
#include "gfx/shader_cache.h"
#include "gfx/world_text_gpu.h"

static unsigned g_discards, g_appends, g_boxBytes, g_drawnGlyphs;
static bool g_legacySrv, g_hideMapData;
static D3D11_FEATURE_DATA_D3D11_OPTIONS g_ignoredOptions{};
static D3D11_MAPPED_SUBRESOURCE g_hiddenMapping{};
static void *g_inaccessibleMapping;
static unsigned g_faultUnmaps;

static D3D11_MAPPED_SUBRESOURCE *MapOutput(D3D11_MAPPED_SUBRESOURCE *out)
{
	if (g_inaccessibleMapping) out->pData = g_inaccessibleMapping;
	return g_hideMapData || g_inaccessibleMapping ? &g_hiddenMapping : out;
}

static UINT ObserveUnmap(UINT sub)
{
	if (g_inaccessibleMapping) ++g_faultUnmaps;
	return sub;
}

static D3D11_MAP ObserveMap(ID3D11Buffer *buf, D3D11_MAP mode)
{
	D3D11_BUFFER_DESC desc{};
	buf->GetDesc(&desc);
	if (desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) {
		g_discards += mode == D3D11_MAP_WRITE_DISCARD;
		g_appends += mode == D3D11_MAP_WRITE_NO_OVERWRITE;
	}
	return mode;
}

static const D3D11_BOX *ObserveBox(ID3D11Resource *res, const D3D11_BOX *box)
{
	D3D11_RESOURCE_DIMENSION dim{};
	res->GetType(&dim);
	if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) g_boxBytes += box->right - box->left;
	return box;
}

namespace mc {

void LogInfo(const char *, ...) {}
void LogWarn(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "  [LogWarn] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
	va_end(ap);
}
void LogError(const char *fmt, ...)
{
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "  [LogError] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
	va_end(ap);
}

namespace gfx {

void ShaderCacheFlush() {}
bool GetSampWorldFontSpec(SampWorldFontSpec &) { return false; }

bool CompileHlsl(const char *src, size_t len, const char *entry, const char *profile,
                 std::vector<uint8_t> &outDxbc, bool)
{
	ID3DBlob *blob = nullptr;
	ID3DBlob *err  = nullptr;
	const HRESULT hr = D3DCompile(src, len, nullptr, nullptr, nullptr, entry, profile,
	                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
	if (err) {
		if (FAILED(hr))
			fprintf(stderr, "HLSL error (%s): %.*s\n", entry,
			        static_cast<int>(err->GetBufferSize()), static_cast<const char *>(err->GetBufferPointer()));
		err->Release();
	}
	if (FAILED(hr) || !blob) {
		if (blob) blob->Release();
		return false;
	}
	outDxbc.resize(blob->GetBufferSize());
	memcpy(outDxbc.data(), blob->GetBufferPointer(), outDxbc.size());
	blob->Release();
	return true;
}

} // namespace gfx
} // namespace mc

namespace {

// Hold one diagnostic reference per resource so Release reports any surviving renderer references.
bool g_failSampler = false;
bool g_failDib = false;
ID3D11Texture2D *g_atlas = nullptr;
std::vector<ID3D11Buffer *> g_instances;

template <size_t N>
const D3D11_SAMPLER_DESC *ProbeSampler(const D3D11_SAMPLER_DESC *desc, ID3D11Texture2D *atlas,
                                      ID3D11Buffer *const (&buffers)[N])
{
	if (!g_failSampler) return desc;
	g_atlas = atlas;
	g_atlas->AddRef();
	for (auto *buffer : buffers) {
		if (!buffer) continue;
		buffer->AddRef();
		g_instances.push_back(buffer);
	}
	static const D3D11_SAMPLER_DESC invalid{}; // AddressU = 0 is invalid on WARP.
	return &invalid;
}

} // namespace

#define CreateSamplerState(desc, out) CreateSamplerState(ProbeSampler(desc, m_atlasTex, m_instBuf), out)
#define CreateDIBSection(...) (g_failDib ? nullptr : CreateDIBSection(__VA_ARGS__))
#define CheckFeatureSupport(f, out, size) CheckFeatureSupport(f, g_legacySrv ? &g_ignoredOptions : (out), size)
#define Map(buf, sub, mode, flags, out) Map(buf, sub, ObserveMap(buf, mode), flags, MapOutput(out))
#define Unmap(buf, sub) Unmap(buf, ObserveUnmap(sub))
#define UpdateSubresource(res, sub, box, data, row, depth) UpdateSubresource(res, sub, ObserveBox(res, box), data, row, depth)
#define DrawInstanced(verts, instances, firstVert, firstInst) DrawInstanced(verts, (g_drawnGlyphs = (instances)), firstVert, firstInst)
#include "../src/gfx/world_text_gpu.cpp"
#undef Unmap
#undef DrawInstanced

static bool DrawWithMappedFault(mc::gfx::WorldTextGpuRenderer &renderer, ID3D11DeviceContext *ctx,
                               const D3DMATRIX &view, const D3DMATRIX &proj, UINT w, UINT h,
                               const mc::gfx::WorldTextAnchor &anchor, uint64_t seq)
{
	__try {
		renderer.Draw(ctx, view, proj, w, h, &anchor, 1u, 0.0f, seq);
		return true;
	} __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		return false;
	}
}
#undef UpdateSubresource
#undef Map
#undef CheckFeatureSupport
#undef CreateDIBSection
#undef CreateSamplerState

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (cond) return;
	++g_fails;
	va_list ap; va_start(ap, fmt);
	fprintf(stderr, "[FAIL] ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
}

struct Rgba8 { uint8_t r, g, b, a; };

bool NearCol(Rgba8 p, int r, int g, int b, int tol = 3)
{
	return std::abs(static_cast<int>(p.r) - r) <= tol &&
	       std::abs(static_cast<int>(p.g) - g) <= tol &&
	       std::abs(static_cast<int>(p.b) - b) <= tol;
}

D3DMATRIX IdentityMat()
{
	D3DMATRIX m{};
	m._11 = 1.0f; m._22 = 1.0f; m._33 = 1.0f; m._44 = 1.0f;
	return m;
}

void ReadbackTex2D(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *tex,
                   uint32_t w, uint32_t h, std::vector<Rgba8> &out)
{
	D3D11_TEXTURE2D_DESC sd{};
	sd.Width            = w;
	sd.Height           = h;
	sd.MipLevels        = 1;
	sd.ArraySize        = 1;
	sd.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.Usage            = D3D11_USAGE_STAGING;
	sd.CPUAccessFlags   = D3D11_CPU_ACCESS_READ;
	ID3D11Texture2D *stg = nullptr;
	Check(SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &stg)) && stg, "CreateTexture2D staging");
	ctx->CopyResource(stg, tex);
	D3D11_MAPPED_SUBRESOURCE mr{};
	Check(SUCCEEDED(ctx->Map(stg, 0, D3D11_MAP_READ, 0, &mr)) && mr.pData, "Map staging");
	out.resize(static_cast<size_t>(w) * h);
	const auto *src = static_cast<const uint8_t *>(mr.pData);
	for (uint32_t y = 0; y < h; ++y)
		memcpy(&out[static_cast<size_t>(y) * w], src + static_cast<size_t>(y) * mr.RowPitch, w * 4u);
	ctx->Unmap(stg, 0);
	stg->Release();
}

} // namespace

int main()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	const D3D_FEATURE_LEVEL reqFl = D3D_FEATURE_LEVEL_11_0;
	D3D_FEATURE_LEVEL gotFl = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                                     &reqFl, 1, D3D11_SDK_VERSION, &dev, &gotFl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "Create D3D11 WARP device (hr=0x%08X)", static_cast<unsigned>(hr));
	if (!dev) return 1;

	constexpr uint32_t kW = 128u;
	constexpr uint32_t kH = 128u;
	D3D11_TEXTURE2D_DESC td{};
	td.Width            = kW;
	td.Height           = kH;
	td.MipLevels        = 1;
	td.ArraySize        = 1;
	td.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
	td.SampleDesc.Count = 1;
	td.Usage            = D3D11_USAGE_DEFAULT;
	td.BindFlags        = D3D11_BIND_RENDER_TARGET;
	ID3D11Texture2D *rtTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr;
	Check(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rtTex)) && rtTex, "Create RT tex");
	Check(SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)) && rtv, "Create RTV");

	mc::gfx::WorldTextGpuRenderer wt{};

	const D3DMATRIX view = IdentityMat();
	const D3DMATRIX proj = IdentityMat();
	const D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(kW), static_cast<float>(kH), 0.0f, 1.0f };
	uint64_t frameSeq = 1u;

	auto renderBar = [&](float health, float armor, std::vector<Rgba8> &px) {
		const float kClear[4] = { 0.0f, 0.5f, 1.0f, 1.0f }; // distinct cyan background (0, 128, 255)
		ctx->ClearRenderTargetView(rtv, kClear);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->RSSetViewports(1, &vp);

		mc::gfx::WorldTextAnchor a{};
		a.pos[0] = 0.0f; a.pos[1] = 0.0f; a.pos[2] = 0.5f; // projects to screen (64, 64)
		a.color  = 0xFFFFFFFFu;
		a.flags  = mc::gfx::kWorldTextFlagHealthBar;
		a.health = health;
		a.armor  = armor;

		wt.Draw(ctx, view, proj, kW, kH, &a, 1u, 0.0f, frameSeq++, false);
		ReadbackTex2D(dev, ctx, rtTex, kW, kH, px);
	};

	auto at = [&](const std::vector<Rgba8> &px, uint32_t x, uint32_t y) -> Rgba8 {
		return px[static_cast<size_t>(y) * kW + x];
	};

	// Fail after allocating the atlas and instance buffers, then retry on the same device.
	for (bool virt : { false, true }) {
		Check(wt.Init(dev, virt), "World text init, virtual=%d", virt);
		std::vector<Rgba8> px;
		g_failSampler = true;
		for (int i = 0; i < 2; ++i) {
			renderBar(50.0f, 0.0f, px);
			Check(g_atlas && g_instances.size() == (virt ? 4u : 1u), "Did not reach sampler creation");
			Check(NearCol(at(px, 50, 84), 0, 128, 255), "Failed init must skip the draw");
			if (g_atlas) Check(g_atlas->Release() == 0, "Leaked glyph atlas on failed init");
			g_atlas = nullptr;
			for (auto *buffer : g_instances)
				Check(buffer->Release() == 0, "Leaked glyph instance buffer on failed init");
			g_instances.clear();
		}
		g_failSampler = false;
		g_failDib = true;
		renderBar(50.0f, 0.0f, px);
		Check(NearCol(at(px, 50, 84), 0, 128, 255), "Incomplete glyph surface was marked ready");
		g_failDib = false;
		renderBar(50.0f, 0.0f, px);
		Check(NearCol(at(px, 50, 84), 0xB9, 0x22, 0x28), "Retry failed, virtual=%d", virt);
		mc::gfx::WorldTextAnchor text{};
		text.pos[2] = 0.5f;
		text.color = 0xFFFFFFFFu;
		text.text[0] = 'A';
		const float clear[4]{};
		ctx->ClearRenderTargetView(rtv, clear);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->RSSetViewports(1, &vp);
		wt.Draw(ctx, view, proj, kW, kH, &text, 1u, 0.0f, frameSeq++, false);
		ReadbackTex2D(dev, ctx, rtTex, kW, kH, px);
		bool visible = false;
		for (const auto &p : px) if (p.r > 0u) visible = true;
		Check(visible, "Glyph rasterization did not recover after DIB failure, virtual=%d", virt);
		wt.Shutdown();
	}
	Check(wt.Init(dev, false), "WorldTextGpuRenderer::Init");
	{
		mc::gfx::WorldTextAnchor name{};
		name.pos[2] = 0.5f;
		name.color = 0xFFFFFFFFu;
		strcpy_s(name.text, "ABC");
		void *page = VirtualAlloc(nullptr, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
		if (!page) return 2;
		const uint64_t seq = frameSeq++;
		g_faultUnmaps = g_drawnGlyphs = 0;
		g_inaccessibleMapping = page;
		if (!DrawWithMappedFault(wt, ctx, view, proj, kW, kH, name, seq)) {
			puts("FAIL: a fault from the mapped glyph buffer escaped Draw");
			return 3;
		}
		g_inaccessibleMapping = nullptr;
		VirtualFree(page, 0u, MEM_RELEASE);
		Check(g_faultUnmaps == 1u && g_drawnGlyphs == 0u, "Failed glyph batch must unmap once and skip draw");
		bool clUsed = false, clAbort = false;
		wt.Draw(ctx, view, proj, kW, kH, &name, 1u, 0.0f, seq, true, &clUsed, &clAbort);
		Check(clAbort && !clUsed, "Replay must reject the failed glyph batch");
		wt.Draw(ctx, view, proj, kW, kH, &name, 1u, 0.0f, seq);
		Check(g_drawnGlyphs == 3u, "A healthy glyph upload must recover without restarting");
	}
	{
		mc::gfx::WorldTextAnchor label{};
		label.pos[2] = 0.5f;
		label.color = 0xFFFFFFFFu;
		strcpy_s(label.text, "A\r\nA\nA\nA\nA\nA\nA\nA\nA\nA\nA\nA\n{FF0000}A");
		g_drawnGlyphs = 0;
		wt.Draw(ctx, view, proj, kW, kH, &label, 1u, 0.0f, frameSeq++);
		Check(g_drawnGlyphs == 13u, "Expected all 13 label lines, got %u glyphs", g_drawnGlyphs);

		static char labelText[4098];
		labelText[0] = 'X';
		memset(labelText + 2, 'A', 4095u);
		label.labelTextOffset = 2u;
		g_drawnGlyphs = 0;
		wt.Draw(ctx, view, proj, kW, kH, &label, 1u, 0.0f, frameSeq++, false, nullptr, nullptr, labelText);
		Check(g_drawnGlyphs == 4095u, "Expected a full-length label, got %u glyphs", g_drawnGlyphs);
		g_drawnGlyphs = 0;
		wt.Draw(ctx, view, proj, kW, kH, &label, 1u, 0.0f, frameSeq - 1u, false, nullptr, nullptr, labelText);
		Check(g_drawnGlyphs == 4095u, "Replay lost the cached label, got %u glyphs", g_drawnGlyphs);
		const int encoded = WideCharToMultiByte(CP_ACP, 0, L"Привет\r\n{FF0000}Мир", -1, label.text,
		                                        static_cast<int>(sizeof(label.text)), nullptr, nullptr);
		Check(encoded > 0, "Failed to encode test label");
		g_drawnGlyphs = 0;
		wt.Draw(ctx, view, proj, kW, kH, &label, 1u, 0.0f, frameSeq++);
		Check(g_drawnGlyphs == 9u, "Expected 9 text glyphs without CRLF or color tags, got %u", g_drawnGlyphs);
	}

	for (bool virt : { false, true }) {
		wt.Shutdown();
		Check(wt.Init(dev, virt), "World text overflow init");
		static char longText[4096];
		memset(longText, 'A', sizeof(longText) - 1);
		mc::gfx::WorldTextAnchor labels[8]{};
		for (auto &label : labels) { label.pos[2] = 0.5f; label.color = 0xFFFFFFFFu; }
		const uint32_t labelCount = virt ? 2u : 8u;
		const auto crowdedFrame = frameSeq++;
		wt.Draw(ctx, view, proj, kW, kH, labels, labelCount, 0.0f, crowdedFrame, false, nullptr, nullptr, longText);
		Check(g_drawnGlyphs == labelCount * 4095u, "Long labels should nearly fill the original buffer");
		mc::gfx::WorldTextAnchor name = labels[0];
		name.flags = mc::gfx::kWorldTextFlagNameTag;
		strcpy_s(name.text, "FULL_PLAYER_NICK");
		wt.Draw(ctx, view, proj, kW, kH, &name, 1u, 0.0f, crowdedFrame);
		Check(g_drawnGlyphs == 16u, "Expected all 16 name glyphs after overflow, got %u (virtual=%d)", g_drawnGlyphs, virt);
		const float clear[4]{};
		ctx->ClearRenderTargetView(rtv, clear);
		ctx->OMSetRenderTargets(1, &rtv, nullptr);
		ctx->RSSetViewports(1, &vp);
		wt.Draw(ctx, view, proj, kW, kH, labels, labelCount, 0.0f, crowdedFrame, false, nullptr, nullptr, longText);
		Check(g_drawnGlyphs == labelCount * 4095u, "Earlier label batch must survive overflow (virtual=%d)", virt);
		std::vector<Rgba8> px;
		ReadbackTex2D(dev, ctx, rtTex, kW, kH, px);
		Check(std::any_of(px.begin(), px.end(), [](const auto &p) { return p.r > 0u; }),
		      "Earlier glyph pixels must survive buffer growth (virtual=%d)", virt);
		bool clUsed = false, clAbort = false;
		wt.Draw(ctx, view, proj, kW, kH, &name, 1u, 0.0f, crowdedFrame, true, &clUsed, &clAbort);
		Check(clUsed && !clAbort && g_drawnGlyphs == 16u, "Command-list replay must retain the full nickname (virtual=%d)", virt);
	}
	wt.Shutdown();
	Check(wt.Init(dev, false), "Restore default world text path");
	{
		mc::gfx::WorldTextAnchor name{};
		name.pos[2] = 0.5f;
		name.color = 0xFFFFFFFFu;
		name.flags = mc::gfx::kWorldTextFlagNameTag;
		strcpy_s(name.text, "A\xD0\xAF" "B");
		const int expectedWlen = MultiByteToWideChar(CP_ACP, 0, name.text, -1, nullptr, 0);
		Check(expectedWlen > 1, "CP_ACP length query failed");
		g_drawnGlyphs = 0;
		wt.Draw(ctx, view, proj, kW, kH, &name, 1u, 0.0f, frameSeq++);
		Check(g_drawnGlyphs == static_cast<uint32_t>(expectedWlen - 1),
		      "WorldText nickname should decode via CP_ACP (%d glyphs), got %u glyphs", expectedWlen - 1, g_drawnGlyphs);
	}

	// Case 1: Alive player with truncated byteHealth == 0 (health == 0.0f, armor == 0.0f) MUST render empty HP bar!
	{
		std::vector<Rgba8> px;
		renderBar(0.0f, 0.0f, px);
		const Rgba8 border = at(px, 44, 82); // x=64-20, y=64+18
		const Rgba8 leftBg = at(px, 46, 84); // x=64-18, y=64+20
		const Rgba8 midBg  = at(px, 64, 84); // x=64,    y=64+20
		Check(NearCol(border, 0, 0, 0),
		      "Case1(hp=0,ar=0): expected black frame at (44,82), got (%u,%u,%u)", border.r, border.g, border.b);
		Check(NearCol(leftBg, 0x4B, 0x0B, 0x14),
		      "Case1(hp=0,ar=0): expected dark-red empty HP bg (75,11,20) at (46,84), got (%u,%u,%u)", leftBg.r, leftBg.g, leftBg.b);
		Check(NearCol(midBg, 0x4B, 0x0B, 0x14),
		      "Case1(hp=0,ar=0): expected dark-red empty HP bg (75,11,20) at (64,84), got (%u,%u,%u)", midBg.r, midBg.g, midBg.b);
	}

	// Case 2: Alive player with health == 0.0f and armor == 75.0f MUST render BOTH armor bar AND empty HP bar!
	{
		std::vector<Rgba8> px;
		renderBar(0.0f, 75.0f, px);
		const Rgba8 arFill = at(px, 50, 84); // armor bar at yTop=18 (y=82..88)
		const Rgba8 arBg   = at(px, 78, 84);
		const Rgba8 hpBrd  = at(px, 44, 90); // HP bar shifted down to yTop=26 (y=90..96)
		const Rgba8 hpBg   = at(px, 50, 92);
		Check(NearCol(arFill, 0xC8, 0xC8, 0xC8),
		      "Case2(hp=0,ar=75): expected silver armor fill (200,200,200) at (50,84), got (%u,%u,%u)", arFill.r, arFill.g, arFill.b);
		Check(NearCol(arBg, 0x28, 0x28, 0x28),
		      "Case2(hp=0,ar=75): expected dark-gray armor bg (40,40,40) at (78,84), got (%u,%u,%u)", arBg.r, arBg.g, arBg.b);
		Check(NearCol(hpBrd, 0, 0, 0),
		      "Case2(hp=0,ar=75): expected black HP frame at (44,90), got (%u,%u,%u)", hpBrd.r, hpBrd.g, hpBrd.b);
		Check(NearCol(hpBg, 0x4B, 0x0B, 0x14),
		      "Case2(hp=0,ar=75): expected dark-red HP bg (75,11,20) at (50,92), got (%u,%u,%u)", hpBg.r, hpBg.g, hpBg.b);
	}

	// Case 3: Alive player with health == 50.0f, armor == 0.0f renders red fill on left half and dark-red bg on right half.
	{
		std::vector<Rgba8> px;
		renderBar(50.0f, 0.0f, px);
		const Rgba8 fill = at(px, 50, 84);
		const Rgba8 bg   = at(px, 75, 84);
		Check(NearCol(fill, 0xB9, 0x22, 0x28),
		      "Case3(hp=50,ar=0): expected bright-red fill (185,34,40) at (50,84), got (%u,%u,%u)", fill.r, fill.g, fill.b);
		Check(NearCol(bg, 0x4B, 0x0B, 0x14),
		      "Case3(hp=50,ar=0): expected dark-red bg (75,11,20) at (75,84), got (%u,%u,%u)", bg.r, bg.g, bg.b);
	}

	// Case 4: Negative, NaN, and +Inf health MUST be rejected (background stays untouched cyan).
	{
		const float badVals[3] = {
			-1.0f,
			std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::infinity()
		};
		for (int i = 0; i < 3; ++i) {
			std::vector<Rgba8> px;
			renderBar(badVals[i], 50.0f, px);
			const Rgba8 p = at(px, 64, 84);
			Check(NearCol(p, 0, 128, 255),
			      "Case4(bad health[%d]): expected untouched cyan (0,128,255), got (%u,%u,%u)", i, p.r, p.g, p.b);
		}
	}

	// Case 5: health == 0.0f with negative or NaN armor still draws HP bar at yTop=18 without armor bar.
	{
		const float badArmors[2] = { -10.0f, std::numeric_limits<float>::quiet_NaN() };
		for (int i = 0; i < 2; ++i) {
			std::vector<Rgba8> px;
			renderBar(0.0f, badArmors[i], px);
			const Rgba8 hpBg  = at(px, 64, 84);
			const Rgba8 below = at(px, 64, 92);
			Check(NearCol(hpBg, 0x4B, 0x0B, 0x14),
			      "Case5(bad armor[%d]): expected HP bg at yTop=18 (64,84), got (%u,%u,%u)", i, hpBg.r, hpBg.g, hpBg.b);
			Check(NearCol(below, 0, 128, 255),
			      "Case5(bad armor[%d]): expected no shifted bar at (64,92), got (%u,%u,%u)", i, below.r, below.g, below.b);
		}
	}

	// Case 6: Shared IsValidHealthBarValue helper contract (behavioral bridge staging tested in world_text_label_capture.cpp).
	{
		Check(mc::gfx::IsValidHealthBarValue(0.0f), "Case6: 0.0f must be valid");
		Check(mc::gfx::IsValidHealthBarValue(-0.0f), "Case6: -0.0f must be valid");
		Check(mc::gfx::IsValidHealthBarValue(0.5f), "Case6: 0.5f must be valid");
		Check(mc::gfx::IsValidHealthBarValue(100.0f), "Case6: 100.0f must be valid");
		Check(!mc::gfx::IsValidHealthBarValue(-0.001f), "Case6: -0.001f must be invalid");
		Check(!mc::gfx::IsValidHealthBarValue(-1.0f), "Case6: -1.0f must be invalid");
		Check(!mc::gfx::IsValidHealthBarValue(std::numeric_limits<float>::quiet_NaN()), "Case6: NaN must be invalid");
		Check(!mc::gfx::IsValidHealthBarValue(std::numeric_limits<float>::infinity()), "Case6: +Inf must be invalid");
		Check(!mc::gfx::IsValidHealthBarValue(-std::numeric_limits<float>::infinity()), "Case6: -Inf must be invalid");
	}

	// Case 7: AFK hourglass icon (Issue #487) - policy check + real WARP render left of HP bar.
	{
		Check(mc::gfx::ShouldDrawNameTagAfkIcon(1, 2), "Case7: bDrawStatus=1, status=2 must draw AFK icon");
		Check(!mc::gfx::ShouldDrawNameTagAfkIcon(0, 2), "Case7: bDrawStatus=0 must not draw AFK icon");
		Check(!mc::gfx::ShouldDrawNameTagAfkIcon(1, 0), "Case7: status=0 must not draw AFK icon");
		Check(!mc::gfx::ShouldDrawNameTagAfkIcon(1, 1), "Case7: status=1 must not draw AFK icon");
		Check(!mc::gfx::ShouldDrawNameTagAfkIcon(1, 3), "Case7: status=3 must not draw AFK icon");

		const float bgCol[4] = { 0.0f, 0.0f, 0.5f, 1.0f };
		mc::gfx::WorldTextAnchor tag{};
		tag.pos[2] = 0.5f;
		tag.color  = 0xFFFFFFFFu;
		tag.flags  = mc::gfx::kWorldTextFlagShadow | mc::gfx::kWorldTextFlagNameTag;
		strcpy_s(tag.text, "Player (1)");

		auto scanIconBox = [&](uint8_t flags, int &outBlack, int &outLight) {
			tag.flags = flags;
			ctx->ClearRenderTargetView(rtv, bgCol);
			ctx->OMSetRenderTargets(1, &rtv, nullptr);
			ctx->RSSetViewports(1, &vp);
			wt.Draw(ctx, view, proj, kW, kH, &tag, 1u, 0.0f, ++frameSeq, false);
			std::vector<Rgba8> px;
			ReadbackTex2D(dev, ctx, rtTex, kW, kH, px);
			outBlack = 0; outLight = 0;
			for (int y = 80; y <= 104 && y < static_cast<int>(kH); ++y) {
				for (int x = 18; x <= 43; ++x) {
					const Rgba8 p = at(px, x, y);
					if (p.r < 30 && p.g < 30 && p.b < 30) ++outBlack;
					if (p.r > 180 && p.g > 180 && p.b > 180) ++outLight;
				}
			}
		};

		int noAfkBlack = 0, noAfkLight = 0;
		scanIconBox(mc::gfx::kWorldTextFlagShadow | mc::gfx::kWorldTextFlagNameTag, noAfkBlack, noAfkLight);
		Check(noAfkBlack == 0 && noAfkLight == 0,
		      "Case7: non-AFK nametag drew unexpected pixels in AFK icon box (black=%d light=%d)", noAfkBlack, noAfkLight);

		int afkBlack = 0, afkLight = 0;
		scanIconBox(mc::gfx::kWorldTextFlagShadow | mc::gfx::kWorldTextFlagNameTag | mc::gfx::kWorldTextFlagAfkIcon,
		            afkBlack, afkLight);
		Check(afkBlack >= 10 && afkLight >= 10,
		      "Case7: AFK hourglass icon did not render outer+inner pixels (black=%d light=%d)", afkBlack, afkLight);
	}

	D3D11_FEATURE_DATA_D3D11_OPTIONS opts{};
	const bool append = SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &opts, sizeof(opts))) &&
	                    opts.MapNoOverwriteOnDynamicBufferSRV;
	for (int path : { 0, 1, 2 }) {
		const bool virt = path == 2;
		g_legacySrv = path == 1;
		const bool useAppend = append && !g_legacySrv;
		wt.Shutdown();
		Check(wt.Init(dev, virt), "Init for multi-batch draw");
		mc::gfx::WorldTextAnchor bars[4]{};
		g_discards = g_appends = g_boxBytes = 0;
		auto checkBar = [&](int i) {
			auto &bar = bars[i];
			bar.pos[2] = 0.5f;
			bar.flags = mc::gfx::kWorldTextFlagHealthBar;
			bar.color = 0xFFFFFFFFu;
			bar.health = i >= 2 ? 100.0f : i * 50.0f;
			const float clear[4]{};
			ctx->ClearRenderTargetView(rtv, clear);
			ctx->OMSetRenderTargets(1, &rtv, nullptr);
			ctx->RSSetViewports(1, &vp);
			wt.Draw(ctx, view, proj, kW, kH, &bar, 1u, 0.0f, frameSeq, false);
			std::vector<Rgba8> px;
			ReadbackTex2D(dev, ctx, rtTex, kW, kH, px);
			for (int x : { 50, 75 }) {
				const Rgba8 p = at(px, x, 84);
				if (g_hideMapData) {
					Check(NearCol(p, 0, 0, 0), "An incomplete upload reached the draw");
					continue;
				}
				const bool filled = i >= 2 || (i == 1 && x == 50);
				Check(filled ? NearCol(p, 185, 34, 40) : NearCol(p, 75, 11, 20),
				      "Wrong HP pixels for batch %d at x=%d (virtual=%d)", i, x, virt);
			}
		};
		for (int i : { 0, 1, 2, 0 }) checkBar(i);
		if (virt) {
			Check(g_boxBytes == (2u + 3u + 3u) * 64u, "Expected 8 instances, uploaded %u bytes", g_boxBytes);
		} else {
			Check(g_discards == (useAppend ? 1u : 3u) && g_appends == (useAppend ? 2u : 0u),
			      "Unexpected uploads: %u discards, %u appends", g_discards, g_appends);
			// Let WARP actually discard the storage, then hide pData from the renderer.
			g_hideMapData = true;
			checkBar(3);
			g_hideMapData = false;
			const unsigned before = g_discards + g_appends;
			checkBar(0);
			Check(g_discards + g_appends == before + (useAppend ? 0u : 1u),
			      "Only a discarded buffer must reupload the earlier batch");
			const unsigned beforeRetry = g_discards + g_appends;
			checkBar(3);
			Check(g_discards + g_appends == beforeRetry + 1u,
			      "Failed batch was cached instead of retried");
		}
	}
	wt.Shutdown();
	rtv->Release();
	rtTex->Release();
	ctx->Release();
	dev->Release();

	if (g_fails != 0) {
		fprintf(stderr, "world_text_healthbar: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("world_text_healthbar: PASS (hp=0 empty bar + hp=0/ar=75 dual bar + hp=50 fill + negative/NaN/Inf guards)\n");
	return 0;
}
