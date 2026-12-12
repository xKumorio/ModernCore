// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "overlay_renderer.h"
#include "../gfx/d3d11_shaders.h"
#include "../gfx/shader_cache.h"
#include "overlay_controller.h"
#include "../core/config.h"
#include "../core/debug_diag.h"
#include "../core/log.h"
#include "../core/telemetry.h"

#include <algorithm>
#include <d3dcompiler.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unordered_map>
#include <vector>

namespace mc::ui {

namespace {

constexpr uint32_t kAtlasW      = 1024u;
constexpr uint32_t kAtlasH      = 512u;
constexpr uint32_t kMaxVerts    = 24576u;
constexpr uint32_t kMaxHudVerts = 2048u;

// ModernDisplay GTA V / CS2 native monochrome graphite palette (packed ABGR: R in low byte, A in high byte).
constexpr uint32_t kColPanelBg       = 0xEC0D0C0Bu; // rgba(11, 12, 13, 236) deep neutral graphite
constexpr uint32_t kColPanelEdge     = 0x10FFFFFFu; // rgba(255, 255, 255, 16) crisp 1px left edge
constexpr uint32_t kColHairline      = 0x14FFFFFFu; // rgba(255, 255, 255, 20) subtle 1px hairline
constexpr uint32_t kColRowAlt        = 0x06FFFFFFu; // rgba(255, 255, 255, 6) subtle alternating band
constexpr uint32_t kColActiveFill    = 0xF6EAEEEEu; // rgba(238, 238, 234, 246) crisp off-white inverted active bar
constexpr uint32_t kColActiveText    = 0xFF0F0D0Cu; // rgba(12, 13, 15, 255) dark ink on active bar
constexpr uint32_t kColActiveMuted   = 0xFF46413Eu; // rgba(62, 65, 70, 255) muted dark ink on active bar
constexpr uint32_t kColTextPrimary   = 0xFFEAEEEEu; // #EEEEEA
constexpr uint32_t kColTextMuted     = 0xFF9E9996u; // #96999E
constexpr uint32_t kColTextDim       = 0xFF6E6966u; // #66696E
constexpr uint32_t kColAccent        = 0xFF44AEE2u; // #E2AE44 restrained GTA SA warm amber
constexpr uint32_t kColTgBg          = 0x1644AEE2u; // rgba(226, 174, 68, 22) Telegram button resting fill
constexpr uint32_t kColTgEdge        = 0x8044AEE2u; // rgba(226, 174, 68, 128) Telegram button border
constexpr uint32_t kColCursorFill    = 0xFFEAEEEEu;
constexpr uint32_t kColCursorEdge    = 0xE60B0D12u;

// ModernDisplay bottom-center HUD palette: bare outlined crisp typography, zero background box.
constexpr uint32_t kColHudOutline  = 0xE0000000u; // rgba(0, 0, 0, 0.88) 4-way 1px outline
constexpr uint32_t kColHudValue    = 0xFAFAF7F5u; // rgba(0.96, 0.97, 0.98, 0.98) bright values
constexpr uint32_t kColHudLabel    = 0xFAD6CCC2u; // rgba(0.76, 0.80, 0.84, 0.98) silver labels
constexpr uint32_t kColHudWarn     = 0xFA3BA9E5u; // warm amber for non-zero ERR counters in debug HUD

constexpr uint32_t kHudFontAtlasX  = 8u;
constexpr uint32_t kHudFontAtlasY  = 0u;

// Crisp 5x7 bitmap font (ASCII 32..126, upper + lowercase) baked into the top strip of the UI atlas.
static const uint8_t kFont5x7[95][5] = {
	{0x00,0x00,0x00,0x00,0x00}, // ' '
	{0x00,0x00,0x5F,0x00,0x00}, // '!'
	{0x00,0x07,0x00,0x07,0x00}, // '"'
	{0x14,0x7F,0x14,0x7F,0x14}, // '#'
	{0x24,0x2A,0x7F,0x2A,0x12}, // '$'
	{0x23,0x13,0x08,0x64,0x62}, // '%'
	{0x36,0x49,0x55,0x22,0x50}, // '&'
	{0x00,0x05,0x03,0x00,0x00}, // '\''
	{0x00,0x1C,0x22,0x41,0x00}, // '('
	{0x00,0x41,0x22,0x1C,0x00}, // ')'
	{0x14,0x08,0x3E,0x08,0x14}, // '*'
	{0x08,0x08,0x3E,0x08,0x08}, // '+'
	{0x00,0x50,0x30,0x00,0x00}, // ','
	{0x08,0x08,0x08,0x08,0x08}, // '-'
	{0x00,0x60,0x60,0x00,0x00}, // '.'
	{0x20,0x10,0x08,0x04,0x02}, // '/'
	{0x3E,0x51,0x49,0x45,0x3E}, // '0'
	{0x00,0x42,0x7F,0x40,0x00}, // '1'
	{0x42,0x61,0x51,0x49,0x46}, // '2'
	{0x21,0x41,0x45,0x4B,0x31}, // '3'
	{0x18,0x14,0x12,0x7F,0x10}, // '4'
	{0x27,0x45,0x45,0x45,0x39}, // '5'
	{0x3C,0x4A,0x49,0x49,0x30}, // '6'
	{0x01,0x71,0x09,0x05,0x03}, // '7'
	{0x36,0x49,0x49,0x49,0x36}, // '8'
	{0x06,0x49,0x49,0x29,0x1E}, // '9'
	{0x00,0x36,0x36,0x00,0x00}, // ':'
	{0x00,0x56,0x36,0x00,0x00}, // ';'
	{0x08,0x14,0x22,0x41,0x00}, // '<'
	{0x14,0x14,0x14,0x14,0x14}, // '='
	{0x00,0x41,0x22,0x14,0x08}, // '>'
	{0x02,0x01,0x51,0x09,0x06}, // '?'
	{0x3E,0x41,0x5D,0x55,0x1E}, // '@'
	{0x7E,0x11,0x11,0x11,0x7E}, // 'A'
	{0x7F,0x49,0x49,0x49,0x36}, // 'B'
	{0x3E,0x41,0x41,0x41,0x22}, // 'C'
	{0x7F,0x41,0x41,0x22,0x1C}, // 'D'
	{0x7F,0x49,0x49,0x49,0x41}, // 'E'
	{0x7F,0x09,0x09,0x09,0x01}, // 'F'
	{0x3E,0x41,0x49,0x49,0x7A}, // 'G'
	{0x7F,0x08,0x08,0x08,0x7F}, // 'H'
	{0x00,0x41,0x7F,0x41,0x00}, // 'I'
	{0x20,0x40,0x41,0x3F,0x01}, // 'J'
	{0x7F,0x08,0x14,0x22,0x41}, // 'K'
	{0x7F,0x40,0x40,0x40,0x40}, // 'L'
	{0x7F,0x02,0x0C,0x02,0x7F}, // 'M'
	{0x7F,0x04,0x08,0x10,0x7F}, // 'N'
	{0x3E,0x41,0x41,0x41,0x3E}, // 'O'
	{0x7F,0x09,0x09,0x09,0x06}, // 'P'
	{0x3E,0x41,0x51,0x21,0x5E}, // 'Q'
	{0x7F,0x09,0x19,0x29,0x46}, // 'R'
	{0x46,0x49,0x49,0x49,0x31}, // 'S'
	{0x01,0x01,0x7F,0x01,0x01}, // 'T'
	{0x3F,0x40,0x40,0x40,0x3F}, // 'U'
	{0x1F,0x20,0x40,0x20,0x1F}, // 'V'
	{0x3F,0x40,0x38,0x40,0x3F}, // 'W'
	{0x63,0x14,0x08,0x14,0x63}, // 'X'
	{0x07,0x08,0x70,0x08,0x07}, // 'Y'
	{0x61,0x51,0x49,0x45,0x43}, // 'Z'
	{0x00,0x7F,0x41,0x41,0x00}, // '['
	{0x02,0x04,0x08,0x10,0x20}, // '\'
	{0x00,0x41,0x41,0x7F,0x00}, // ']'
	{0x04,0x02,0x01,0x02,0x04}, // '^'
	{0x40,0x40,0x40,0x40,0x40}, // '_'
	{0x00,0x01,0x02,0x04,0x00}, // '`'
	{0x20,0x54,0x54,0x54,0x78}, // 'a'
	{0x7F,0x48,0x44,0x44,0x38}, // 'b'
	{0x38,0x44,0x44,0x44,0x20}, // 'c'
	{0x38,0x44,0x44,0x48,0x7F}, // 'd'
	{0x38,0x54,0x54,0x54,0x18}, // 'e'
	{0x08,0x7E,0x09,0x01,0x02}, // 'f'
	{0x0C,0x52,0x52,0x52,0x3E}, // 'g'
	{0x7F,0x08,0x04,0x04,0x78}, // 'h'
	{0x00,0x44,0x7D,0x40,0x00}, // 'i'
	{0x20,0x40,0x44,0x3D,0x00}, // 'j'
	{0x7F,0x10,0x28,0x44,0x00}, // 'k'
	{0x00,0x41,0x7F,0x40,0x00}, // 'l'
	{0x7C,0x04,0x18,0x04,0x78}, // 'm'
	{0x7C,0x08,0x04,0x04,0x78}, // 'n'
	{0x38,0x44,0x44,0x44,0x38}, // 'o'
	{0x7C,0x14,0x14,0x14,0x08}, // 'p'
	{0x08,0x14,0x14,0x18,0x7C}, // 'q'
	{0x7C,0x08,0x04,0x04,0x08}, // 'r'
	{0x48,0x54,0x54,0x54,0x20}, // 's'
	{0x04,0x3F,0x44,0x40,0x20}, // 't'
	{0x3C,0x40,0x40,0x20,0x7C}, // 'u'
	{0x1C,0x20,0x40,0x20,0x1C}, // 'v'
	{0x3C,0x40,0x30,0x40,0x3C}, // 'w'
	{0x44,0x28,0x10,0x28,0x44}, // 'x'
	{0x0C,0x50,0x50,0x50,0x3C}, // 'y'
	{0x44,0x64,0x54,0x4C,0x44}, // 'z'
	{0x00,0x08,0x36,0x41,0x00}, // '{'
	{0x00,0x00,0x7F,0x00,0x00}, // '|'
	{0x00,0x41,0x36,0x08,0x00}, // '}'
	{0x10,0x08,0x08,0x10,0x08}, // '~'
};

bool IsHudValueChar(const char *line, int len, int i, unsigned char c)
{
	if (c == '.')
		return i > 0 && line[i - 1] >= '0' && line[i - 1] <= '9' &&
		       !(line[i - 1] == '0' && (i + 2) < len && line[i + 1] == '1' && line[i + 2] == '%');
	if (!(c >= '0' && c <= '9'))
		return false;
	// Keep "1%" and "0.1%" percentile label prefixes in muted silver.
	if (c == '1' && (i + 1) < len && line[i + 1] == '%')
		return false;
	if (c == '0' && (i + 3) < len && line[i + 1] == '.' && line[i + 2] == '1' && line[i + 3] == '%')
		return false;
	if (c == '.' && i > 0 && line[i - 1] == '0' && (i + 2) < len && line[i + 1] == '1' && line[i + 2] == '%')
		return false;
	// Keep engine tier tag ("L1".."L5") in muted silver like ModernDisplay's mode tag.
	if (i > 0 && (line[i - 1] == 'L' || line[i - 1] == 'l') && (i == 1 || line[i - 2] == ' '))
		return false;
	return true;
}

struct UiVert {
	float    x, y;
	float    u, v;
	uint32_t col;
};

struct alignas(16) UiCb {
	float invViewport[2];
	float pad[2];
};

static const char kUiShaderSrc[] = R"(
cbuffer UiCb : register(b0) {
	float2 g_invViewport;
	float2 g_pad;
};
Texture2D<float4> g_atlas : register(t0);
SamplerState      g_samp  : register(s0);

struct VsIn {
	float2 pos : POSITION;
	float2 uv  : TEXCOORD0;
	float4 col : COLOR0;
};
struct VsOut {
	float4 pos : SV_POSITION;
	float2 uv  : TEXCOORD0;
	float4 col : COLOR0;
};

VsOut VSMain(VsIn i) {
	VsOut o;
	float2 ndc = float2(i.pos.x * g_invViewport.x * 2.0f - 1.0f,
	                    1.0f - i.pos.y * g_invViewport.y * 2.0f);
	o.pos = float4(ndc, 0.0f, 1.0f);
	o.uv  = i.uv;
	o.col = i.col;
	return o;
}

float4 PSMain(VsOut i) : SV_TARGET {
	float4 t = g_atlas.Sample(g_samp, i.uv);
	return float4(i.col.rgb, i.col.a * t.a);
}
)";

struct GlyphMetric {
	float u0, v0, u1, v1;
	float w, h;
	float bx, by;
	float adv;
	bool  hasBmp;
};

class NativeUiRenderer {
public:
	bool EnsureInit(ID3D11Device *dev)
	{
		if (m_initOk && m_dev == dev) return true;
		if (m_dev != dev) Shutdown();
		if (!dev) return false;
		m_dev = dev;

		std::vector<uint8_t> vsb, psb;
		if (!mc::gfx::CompileHlsl(kUiShaderSrc, sizeof(kUiShaderSrc) - 1, "VSMain", "vs_4_0", vsb) ||
		    !mc::gfx::CompileHlsl(kUiShaderSrc, sizeof(kUiShaderSrc) - 1, "PSMain", "ps_4_0", psb)) {
			return false;
		}
		mc::gfx::ShaderCacheFlush();

		static const D3D11_INPUT_ELEMENT_DESC kElems[3] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,   0, 8,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		};
		HRESULT hr = dev->CreateInputLayout(kElems, 3, vsb.data(), vsb.size(), &m_il);
		if (SUCCEEDED(hr)) hr = dev->CreateVertexShader(vsb.data(), vsb.size(), nullptr, &m_vs);
		if (SUCCEEDED(hr)) hr = dev->CreatePixelShader(psb.data(), psb.size(), nullptr, &m_ps);
		if (FAILED(hr)) { Shutdown(); return false; }

		D3D11_BUFFER_DESC cbd{};
		cbd.ByteWidth = sizeof(UiCb); cbd.Usage = D3D11_USAGE_DYNAMIC;
		cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(dev->CreateBuffer(&cbd, nullptr, &m_cb))) { Shutdown(); return false; }

		D3D11_BUFFER_DESC vbd{};
		vbd.ByteWidth = kMaxVerts * sizeof(UiVert); vbd.Usage = D3D11_USAGE_DYNAMIC;
		vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER; vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (FAILED(dev->CreateBuffer(&vbd, nullptr, &m_vb))) { Shutdown(); return false; }
		vbd.ByteWidth = kMaxHudVerts * sizeof(UiVert);
		if (FAILED(dev->CreateBuffer(&vbd, nullptr, &m_hudVb))) { Shutdown(); return false; }

		D3D11_TEXTURE2D_DESC td{};
		td.Width = kAtlasW; td.Height = kAtlasH; td.MipLevels = 1; td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
		td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(dev->CreateTexture2D(&td, nullptr, &m_atlasTex)) ||
		    FAILED(dev->CreateShaderResourceView(m_atlasTex, nullptr, &m_atlasSrv))) {
			Shutdown();
			return false;
		}

		D3D11_SAMPLER_DESC sd{};
		sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
		sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		dev->CreateSamplerState(&sd, &m_smp);

		D3D11_BLEND_DESC bd{};
		bd.RenderTarget[0].BlendEnable           = TRUE;
		bd.RenderTarget[0].SrcBlend              = D3D11_BLEND_SRC_ALPHA;
		bd.RenderTarget[0].DestBlend             = D3D11_BLEND_INV_SRC_ALPHA;
		bd.RenderTarget[0].BlendOp               = D3D11_BLEND_OP_ADD;
		bd.RenderTarget[0].SrcBlendAlpha         = D3D11_BLEND_ONE;
		bd.RenderTarget[0].DestBlendAlpha        = D3D11_BLEND_INV_SRC_ALPHA;
		bd.RenderTarget[0].BlendOpAlpha          = D3D11_BLEND_OP_ADD;
		bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
		dev->CreateBlendState(&bd, &m_blend);

		D3D11_DEPTH_STENCIL_DESC dsd{};
		dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		dev->CreateDepthStencilState(&dsd, &m_ds);

		D3D11_RASTERIZER_DESC rd{};
		rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = FALSE;
		dev->CreateRasterizerState(&rd, &m_rs);

		m_hdc = CreateCompatibleDC(nullptr);
		// Font 0: Consolas 14px Semibold (tabular values & steppers)
		// Font 1: Segoe UI 13px Normal (descriptions, sections, footer)
		// Font 2: Segoe UI 15px Semibold (clean menu row labels)
		// Font 3: Segoe UI 20px Bold (drawer header title)
		m_fonts[0] = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
		m_fonts[1] = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
		m_fonts[2] = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
		m_fonts[3] = CreateFontW(-20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
		                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                         ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
		for (int i = 0; i < 4; ++i) {
			if (m_hdc && m_fonts[i]) {
				SelectObject(m_hdc, m_fonts[i]);
				TEXTMETRICW tm{};
				if (GetTextMetricsW(m_hdc, &tm)) m_ascent[i] = static_cast<float>(tm.tmAscent);
			}
		}

		// Reserve top-left 4x4 block of atlas as solid white texel for rectangles & hairlines,
		// and rows y=0..6, x=8..391 for the crisp 5x7 ModernDisplay-style HUD bitmap font.
		m_atlasCpu.assign(kAtlasW * kAtlasH * 4u, 0u);
		for (uint32_t y = 0; y < 4u; ++y) {
			for (uint32_t x = 0; x < 4u; ++x) {
				const size_t idx = (static_cast<size_t>(y) * kAtlasW + x) * 4u;
				m_atlasCpu[idx + 0] = 255u; m_atlasCpu[idx + 1] = 255u;
				m_atlasCpu[idx + 2] = 255u; m_atlasCpu[idx + 3] = 255u;
			}
		}
		for (uint32_t g = 0; g < 95u; ++g) {
			for (uint32_t col = 0; col < 5u; ++col) {
				const uint8_t bits = kFont5x7[g][col];
				for (uint32_t row = 0; row < 7u; ++row) {
					if ((bits & (1u << row)) == 0u) continue;
					const uint32_t ax = kHudFontAtlasX + g * 6u + col;
					const uint32_t ay = kHudFontAtlasY + row;
					const size_t idx = (static_cast<size_t>(ay) * kAtlasW + ax) * 4u;
					m_atlasCpu[idx + 0] = 255u; m_atlasCpu[idx + 1] = 255u;
					m_atlasCpu[idx + 2] = 255u; m_atlasCpu[idx + 3] = 255u;
				}
			}
		}
		m_shelfX = 1u; m_shelfY = 10u; m_shelfH = 0u;
		m_atlasDirty = true;
		m_verts.reserve(4096);
		m_scratch.reserve(2048);
		m_hudLine[0] = '\0';
		m_hudDbgLine1[0] = '\0';
		m_hudDbgLine2[0] = '\0';
		m_lastHudTick = 0u;
		m_lastDebugHud = false;
		m_vbCachedCount = 0u;
		m_vbCacheSw = 0u;
		m_vbCacheSh = 0u;
		m_vbCacheValid = false;
		D3D11_FEATURE_DATA_THREADING tdFeat{};
		if (SUCCEEDED(dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &tdFeat, sizeof(tdFeat))) &&
		    tdFeat.DriverCommandLists) {
			dev->CreateDeferredContext(0, &m_defCtx);
		}
		m_initOk = true;
		return true;
	}

	void InvalidateHudCl()
	{
		if (m_hudCl) {
			m_hudCl->Release();
			m_hudCl = nullptr;
		}
		m_hudClRtv   = nullptr;
		m_hudClSw    = 0u;
		m_hudClSh    = 0u;
		m_hudClVerts = 0u;
	}

	void Shutdown()
	{
		InvalidateHudCl();
		if (m_hdc) { DeleteDC(m_hdc); m_hdc = nullptr; }
		for (int i = 0; i < 4; ++i) {
			if (m_fonts[i]) { DeleteObject(m_fonts[i]); m_fonts[i] = nullptr; }
		}
		auto rel = [](auto *&p) { if (p) { p->Release(); p = nullptr; } };
		rel(m_defCtx);
		rel(m_rs); rel(m_ds); rel(m_blend); rel(m_smp);
		rel(m_atlasSrv); rel(m_atlasTex); rel(m_hudVb); rel(m_vb); rel(m_cb);
		rel(m_ps); rel(m_vs); rel(m_il);
		m_glyphs.clear();
		m_atlasCpu.clear();
		m_verts.clear();
		m_hudLine[0] = '\0';
		m_hudDbgLine1[0] = '\0';
		m_hudDbgLine2[0] = '\0';
		m_lastHudTick = 0u;
		m_lastDebugHud = false;
		m_vbCachedCount = 0u;
		m_vbCacheSw = 0u;
		m_vbCacheSh = 0u;
		m_vbCacheValid = false;
		m_initOk = false;
		m_dev = nullptr;
	}

	void PushQuad(float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t col)
	{
		if (m_verts.size() + 6u > kMaxVerts) return;
		const float x1 = x + w, y1 = y + h;
		m_verts.push_back({ x,  y,  u0, v0, col });
		m_verts.push_back({ x1, y,  u1, v0, col });
		m_verts.push_back({ x,  y1, u0, v1, col });
		m_verts.push_back({ x1, y,  u1, v0, col });
		m_verts.push_back({ x1, y1, u1, v1, col });
		m_verts.push_back({ x,  y1, u0, v1, col });
	}

	void PushRect(float x, float y, float w, float h, uint32_t col)
	{
		constexpr float kU = 1.5f / static_cast<float>(kAtlasW);
		constexpr float kV = 1.5f / static_cast<float>(kAtlasH);
		PushQuad(x, y, w, h, kU, kV, kU, kV, col);
	}

	const GlyphMetric &GetGlyph(int fontIdx, wchar_t ch)
	{
		const uint32_t key = (static_cast<uint32_t>(fontIdx) << 20) | static_cast<uint32_t>(ch);
		auto it = m_glyphs.find(key);
		if (it != m_glyphs.end()) return it->second;

		GlyphMetric g{};
		if (!m_hdc || !m_fonts[fontIdx]) {
			g.adv = 7.0f;
			return m_glyphs.emplace(key, g).first->second;
		}
		SelectObject(m_hdc, m_fonts[fontIdx]);
		static const MAT2 kId = { {0, 1}, {0, 0}, {0, 0}, {0, 1} };
		GLYPHMETRICS gm{};
		const DWORD bytes = GetGlyphOutlineW(m_hdc, ch, GGO_GRAY8_BITMAP, &gm, 0, nullptr, &kId);
		if (bytes == GDI_ERROR) {
			g.adv = 7.0f;
			return m_glyphs.emplace(key, g).first->second;
		}
		g.adv = static_cast<float>(gm.gmCellIncX);
		if (bytes == 0 || gm.gmBlackBoxX == 0 || gm.gmBlackBoxY == 0)
			return m_glyphs.emplace(key, g).first->second;

		m_scratch.resize(bytes);
		if (GetGlyphOutlineW(m_hdc, ch, GGO_GRAY8_BITMAP, &gm, bytes, m_scratch.data(), &kId) == GDI_ERROR)
			return m_glyphs.emplace(key, g).first->second;

		const uint32_t gw = gm.gmBlackBoxX, gh = gm.gmBlackBoxY;
		const uint32_t stride = (gw + 3u) & ~3u;
		if (m_shelfX + gw + 2u >= kAtlasW) {
			m_shelfX = 1u;
			m_shelfY += m_shelfH + 2u;
			m_shelfH = 0u;
		}
		if (m_shelfY + gh + 2u >= kAtlasH)
			return m_glyphs.emplace(key, g).first->second;

		const uint32_t ax = m_shelfX, ay = m_shelfY;
		m_shelfX += gw + 2u;
		if (gh > m_shelfH) m_shelfH = gh;

		for (uint32_t py = 0; py < gh; ++py) {
			for (uint32_t px = 0; px < gw; ++px) {
				const uint32_t v = m_scratch[static_cast<size_t>(py) * stride + px];
				const uint8_t a = static_cast<uint8_t>((std::min)(255u, (v * 255u + 32u) / 64u));
				const size_t dst = (static_cast<size_t>(ay + py) * kAtlasW + (ax + px)) * 4u;
				m_atlasCpu[dst + 0] = 255u; m_atlasCpu[dst + 1] = 255u;
				m_atlasCpu[dst + 2] = 255u; m_atlasCpu[dst + 3] = a;
			}
		}
		g.u0 = static_cast<float>(ax) / static_cast<float>(kAtlasW);
		g.v0 = static_cast<float>(ay) / static_cast<float>(kAtlasH);
		g.u1 = static_cast<float>(ax + gw) / static_cast<float>(kAtlasW);
		g.v1 = static_cast<float>(ay + gh) / static_cast<float>(kAtlasH);
		g.w  = static_cast<float>(gw);
		g.h  = static_cast<float>(gh);
		g.bx = static_cast<float>(gm.gmptGlyphOrigin.x);
		g.by = m_ascent[fontIdx] - static_cast<float>(gm.gmptGlyphOrigin.y);
		g.hasBmp = true;
		m_atlasDirty = true;
		return m_glyphs.emplace(key, g).first->second;
	}

	float MeasureText(int fontIdx, const char *text)
	{
		if (!text || !text[0]) return 0.0f;
		wchar_t wbuf[256]{};
		const int wn = MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, 255);
		float w = 0.0f;
		for (int i = 0; i < wn - 1; ++i)
			w += GetGlyph(fontIdx, wbuf[i]).adv;
		return w;
	}

	float PushText(int fontIdx, float x, float y, const char *text, uint32_t col)
	{
		if (!text || !text[0]) return x;
		wchar_t wbuf[256]{};
		const int wn = MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, 255);
		float penX = floorf(x + 0.5f);
		const float penY = floorf(y + 0.5f);
		for (int i = 0; i < wn - 1; ++i) {
			const GlyphMetric &g = GetGlyph(fontIdx, wbuf[i]);
			if (g.hasBmp)
				PushQuad(penX + g.bx, penY + g.by, g.w, g.h, g.u0, g.v0, g.u1, g.v1, col);
			penX += g.adv;
		}
		return penX;
	}

	float PushBitmapHudLine(UINT sw, UINT sh, float bottomY, const char *line, uint32_t labelOverrideCol = 0u,
	                        int tgLinkStart = -1, int tgLinkLen = 0, bool tgHovered = false)
	{
		int len = static_cast<int>(strlen(line));
		if (len <= 0) return 0.0f;
		if (len > 140) len = 140;

		const float scale  = (static_cast<float>(len) * 12.0f > static_cast<float>(sw) - 16.0f) ? 1.0f : 2.0f;
		const float cellW  = 6.0f * scale;
		const float glyphW = 5.0f * scale;
		const float glyphH = 7.0f * scale;
		const float totalW = static_cast<float>(len) * cellW - scale;
		const float startX = floorf((static_cast<float>(sw) - totalW) * 0.5f);
		const float startY = floorf(bottomY - glyphH);

		if (tgLinkStart >= 0 && tgLinkLen > 0 && tgLinkStart + tgLinkLen <= len) {
			const float lx0 = startX + static_cast<float>(tgLinkStart) * cellW;
			const float lx1 = lx0 + static_cast<float>(tgLinkLen) * cellW - scale;
			SetHudTgLinkRect(static_cast<int32_t>(lx0), static_cast<int32_t>(startY),
			                 static_cast<int32_t>(lx1), static_cast<int32_t>(startY + glyphH),
			                 static_cast<int32_t>(sw), static_cast<int32_t>(sh));
			if (tgHovered) {
				const float uy = startY + glyphH + 2.0f;
				const float uh = scale;
				PushRect(lx0 - 1.0f, uy - 1.0f, (lx1 - lx0) + 2.0f, uh + 2.0f, kColHudOutline);
				PushRect(lx0, uy, lx1 - lx0, uh, kColHudValue);
			}
		}

		constexpr float kInvW = 1.0f / static_cast<float>(kAtlasW);
		constexpr float kInvH = 1.0f / static_cast<float>(kAtlasH);
		constexpr float kV0   = static_cast<float>(kHudFontAtlasY) * kInvH;
		constexpr float kV1   = static_cast<float>(kHudFontAtlasY + 7u) * kInvH;

		auto emitGlyph = [&](float x, float y, int glyphIdx, uint32_t col) {
			const float u0 = static_cast<float>(kHudFontAtlasX + static_cast<uint32_t>(glyphIdx) * 6u) * kInvW;
			const float u1 = static_cast<float>(kHudFontAtlasX + static_cast<uint32_t>(glyphIdx) * 6u + 5u) * kInvW;
			PushQuad(x, y, glyphW, glyphH, u0, kV0, u1, kV1, col);
		};

		static constexpr float kOutOff[4][2] = {
			{ -1.0f, 0.0f }, { 1.0f, 0.0f }, { 0.0f, -1.0f }, { 0.0f, 1.0f }
		};
		for (int o = 0; o < 4; ++o) {
			for (int i = 0; i < len; ++i) {
				const unsigned char c = static_cast<unsigned char>(line[i]);
				if (c <= 32 || c > 126) continue;
				emitGlyph(startX + static_cast<float>(i) * cellW + kOutOff[o][0],
				          startY + kOutOff[o][1], c - 32, kColHudOutline);
			}
		}

		const uint32_t lblCol = (labelOverrideCol != 0u) ? labelOverrideCol : kColHudLabel;
		for (int i = 0; i < len; ++i) {
			const unsigned char c = static_cast<unsigned char>(line[i]);
			if (c <= 32 || c > 126) continue;
			const bool inHoverTg = tgHovered && tgLinkStart >= 0 && i >= tgLinkStart && i < (tgLinkStart + tgLinkLen);
			const uint32_t col = (inHoverTg || IsHudValueChar(line, len, i, c)) ? kColHudValue : lblCol;
			emitGlyph(startX + static_cast<float>(i) * cellW, startY, c - 32, col);
		}
		return glyphH;
	}

	void RenderHud(UINT sw, UINT sh, const TelemetrySnapshot &t, bool debugHud)
	{
		// ModernDisplay-style bare bottom-center telemetry strip (4 Hz refresh, 1px outline, zero box).
		const ULONGLONG now = GetTickCount64();
		if (!m_hudLine[0] || debugHud != m_lastDebugHud || (now - m_lastHudTick) >= 250u) {
			m_lastHudTick  = now;
			m_lastDebugHud = debugHud;

			const float fps     = (t.renderFps > 0.0f) ? t.renderFps : 0.0f;
			const float frameMs = (fps > 0.1f) ? (1000.0f / fps) : 0.0f;

			int pos = _snprintf_s(m_hudLine, sizeof(m_hudLine), _TRUNCATE,
			                      "%.0f FPS  %.1fMS  SIM %.0fHZ",
			                      fps, frameMs, t.simHz);
			if (pos < 0) pos = static_cast<int>(strlen(m_hudLine));
			if (t.simMs > 0.005f && pos < static_cast<int>(sizeof(m_hudLine) - 1)) {
				const int n = _snprintf_s(m_hudLine + pos, sizeof(m_hudLine) - static_cast<size_t>(pos), _TRUNCATE,
				                          "  CPU %.1fMS", t.simMs);
				if (n > 0) pos += n;
			}
			if (t.gpuMs > 0.005f && pos < static_cast<int>(sizeof(m_hudLine) - 1)) {
				const int n = _snprintf_s(m_hudLine + pos, sizeof(m_hudLine) - static_cast<size_t>(pos), _TRUNCATE,
				                          "  GPU %.1fMS", t.gpuMs);
				if (n > 0) pos += n;
			}
			if (t.freeVaMB > 0u && pos < static_cast<int>(sizeof(m_hudLine) - 1)) {
				const int n = _snprintf_s(m_hudLine + pos, sizeof(m_hudLine) - static_cast<size_t>(pos), _TRUNCATE,
				                          "  VA %uMB", t.freeVaMB);
				if (n > 0) pos += n;
			}
			if (pos < static_cast<int>(sizeof(m_hudLine) - 1)) {
				if (g_cfg.hudToggleVk != 0u) {
					_snprintf_s(m_hudLine + pos, sizeof(m_hudLine) - static_cast<size_t>(pos), _TRUNCATE,
					            "  L%u  TG: @SOFTIK_INQUISITOR | %s", t.level, g_cfg.hudToggleKeyName);
				} else {
					_snprintf_s(m_hudLine + pos, sizeof(m_hudLine) - static_cast<size_t>(pos), _TRUNCATE,
					            "  L%u  TG: @SOFTIK_INQUISITOR", t.level);
				}
			}

			if (debugHud) {
				float low1 = (t.fps1PctLow > 0.0f) ? t.fps1PctLow : fps;
				if (low1 > fps && fps > 0.0f) low1 = fps;
				float low01 = (t.fps01PctLow > 0.0f) ? t.fps01PctLow : low1;
				if (low01 > low1 && low1 > 0.0f) low01 = low1;
				_snprintf_s(m_hudDbgLine1, sizeof(m_hudDbgLine1), _TRUNCATE,
				            "0.1%% LOW %.0f  SIM %.1fMS  RT %.1fMS  HIZ %.0f%%  DRW R:%u S:%u I:%u P:%u T:%u",
				            low01, t.simMs, t.renderMs, t.hiZCullPct,
				            t.drawsRigid, t.drawsSkin, t.drawsIm3D, t.drawsPass, t.drawsWorldText);

				const auto &d = Diag();
				const uint32_t il   = d.ilFail.load(std::memory_order_relaxed);
				const uint32_t shd  = d.shaderFail.load(std::memory_order_relaxed);
				const uint32_t tex  = d.texCreateFail.load(std::memory_order_relaxed);
				const uint32_t haz  = d.rtvSrvHazard.load(std::memory_order_relaxed);
				const uint32_t rb   = d.readbackCnt.load(std::memory_order_relaxed);
				const uint32_t oom  = d.arenaFail.load(std::memory_order_relaxed);
				const uint32_t dxgi = d.dxgiErr.load(std::memory_order_relaxed);
				m_hudDbgHasErr = (il | shd | tex | haz | oom | dxgi) != 0u;
				_snprintf_s(m_hudDbgLine2, sizeof(m_hudDbgLine2), _TRUNCATE,
				            "ERR IL:%u SHD:%u TEX:%u HAZ:%u RB:%u OOM:%u DXGI:%u  CAM %u/%u/%u",
				            il, shd, tex, haz, rb, oom, dxgi,
				            d.camApplied.load(std::memory_order_relaxed),
				            d.camSnaps.load(std::memory_order_relaxed),
				            d.camMismatch.load(std::memory_order_relaxed));
			} else {
				m_hudDbgLine1[0] = '\0';
				m_hudDbgLine2[0] = '\0';
				m_hudDbgHasErr   = false;
			}
		}

		float curBottomY = static_cast<float>(sh) - 10.0f;
		static constexpr const char kTgTag[] = "TG: @SOFTIK_INQUISITOR";
		const char *tgPtr = strstr(m_hudLine, kTgTag);
		const int tgStart = tgPtr ? static_cast<int>(tgPtr - m_hudLine) : -1;
		const int tgLen   = static_cast<int>(sizeof(kTgTag) - 1u);
		const bool tgHov  = IsHudTgLinkHovered();
		m_lastTgHovered   = tgHov;
		const float mainH = PushBitmapHudLine(sw, sh, curBottomY, m_hudLine, 0u, tgStart, tgLen, tgHov);
		if (debugHud && mainH > 0.0f) {
			curBottomY -= (mainH + 6.0f);
			const float dbg1H = PushBitmapHudLine(sw, sh, curBottomY, m_hudDbgLine1);
			if (dbg1H > 0.0f) {
				curBottomY -= (dbg1H + 6.0f);
				PushBitmapHudLine(sw, sh, curBottomY, m_hudDbgLine2, m_hudDbgHasErr ? kColHudWarn : 0u);
			}
		}
	}

	void RenderSettingsPanel(UINT sw, UINT sh, const TelemetrySnapshot &t, const UiOverlayState &ui)
	{
		const float pw   = static_cast<float>(kPanelWidth);
		const float ph   = static_cast<float>(sh);
		const float px   = static_cast<float>(sw) - pw;
		const float py   = 0.0f;
		const float padX = static_cast<float>(kPanelPadX);

		// ModernDisplay right-docked full-height monochrome graphite drawer + crisp 1px left edge.
		PushRect(px, py, pw, ph, kColPanelBg);
		PushRect(px, py, 1.0f, ph, kColPanelEdge);

		// Header
		PushText(3, px + padX, 14.0f, "ModernCore", kColTextPrimary);
		PushText(1, px + padX, 38.0f, "1.0 BETA  /  D3D11 ENGINE  /  @softik_inquisitor", kColTextDim);

		char fpsStr[32]{};
		char subStr[48]{};
		_snprintf_s(fpsStr, sizeof(fpsStr), _TRUNCATE, "%.0f FPS", t.renderFps);
		_snprintf_s(subStr, sizeof(subStr), _TRUNCATE, "SIM %.0fHZ  L%u", t.simHz, t.level);
		const float fpsW = MeasureText(0, fpsStr);
		const float subW = MeasureText(1, subStr);
		PushText(0, px + pw - padX - fpsW, 18.0f, fpsStr, kColAccent);
		PushText(1, px + pw - padX - subW, 38.0f, subStr, kColTextMuted);
		PushRect(px + 1.0f, static_cast<float>(kHeaderHeight), pw - 1.0f, 1.0f, kColHairline);

		// Sectioned settings rows (GTA V / CS2 inverted off-white active bar)
		const int32_t activeRow = (ui.hoverRow >= 0 && ui.hoverRow < kMenuRowCount) ? ui.hoverRow : ui.selectedRow;
		for (int32_t i = 0; i < kMenuRowCount; ++i) {
			const float ry = static_cast<float>(GetMenuRowTopY(i));
			if (const char *sec = GetMenuSectionBeforeRow(i)) {
				PushText(1, px + padX, ry - static_cast<float>(kSectionHeight) + 7.0f, sec, kColTextDim);
			}
			const bool active = (i == activeRow && ui.hoverRow != kTgBtnHitId);
			if (active) {
				PushRect(px + 12.0f, ry, pw - 24.0f, static_cast<float>(kRowHeight), kColActiveFill);
			} else if ((i & 1) == 0) {
				PushRect(px + 12.0f, ry, pw - 24.0f, static_cast<float>(kRowHeight), kColRowAlt);
			}

			const char *label = GetMenuRowLabel(i);
			PushText(2, px + padX, ry + 10.0f, label, active ? kColActiveText : kColTextPrimary);

			char rawVal[32]{};
			char dispVal[44]{};
			bool isAccent = false;
			bool isStepper = false;
			FormatMenuRowValue(i, rawVal, sizeof(rawVal), isAccent, isStepper);
			if (isStepper)
				_snprintf_s(dispVal, sizeof(dispVal), _TRUNCATE, "<  %s  >", rawVal);
			else
				_snprintf_s(dispVal, sizeof(dispVal), _TRUNCATE, "%s", rawVal);
			const float vw = MeasureText(0, dispVal);
			const uint32_t vCol = active
				? kColActiveText
				: (isAccent ? kColAccent : kColTextMuted);
			PushText(0, px + pw - padX - vw, ry + 11.0f, dispVal, vCol);
		}

		// Bottom Description Zone (fixed height above footer, zero layout jump)
		const float footTopY = ph - static_cast<float>(kFooterHeight);
		const float descTopY = footTopY - static_cast<float>(kDescHeight);
		PushRect(px + 1.0f, descTopY, pw - 1.0f, 1.0f, kColHairline);
		if (ui.hoverRow == kTgBtnHitId) {
			PushText(2, px + padX, descTopY + 16.0f,
			         g_cfg.english ? "Telegram Channel (@softik_inquisitor)" : "Telegram-канал автора (@softik_inquisitor)",
			         kColTextPrimary);
			PushText(1, px + padX, descTopY + 40.0f,
			         g_cfg.english ? "Updates, changelogs and new releases for ModernCore 1.0 beta:" : "Обновления, новости и новые версии ModernCore 1.0 beta:",
			         kColTextMuted);
			PushText(1, px + padX, descTopY + 58.0f,
			         g_cfg.english ? "t.me/softik_inquisitor  (click to open in browser)" : "t.me/softik_inquisitor  (нажмите, чтобы открыть)",
			         kColAccent);
		} else if (activeRow >= 0 && activeRow < kMenuRowCount) {
			PushText(2, px + padX, descTopY + 16.0f, GetMenuRowLabel(activeRow), kColTextPrimary);
			PushText(1, px + padX, descTopY + 40.0f, GetMenuRowDesc1(activeRow), kColTextMuted);
			PushText(1, px + padX, descTopY + 58.0f, GetMenuRowDesc2(activeRow), kColTextMuted);
		}

		// Footer: clickable warm-amber TELEGRAM button left, F11 / ESC hint right
		PushRect(px + 1.0f, footTopY, pw - 1.0f, 1.0f, kColHairline);
		const float btnH = 34.0f;
		const float btnY = footTopY + floorf((static_cast<float>(kFooterHeight) - btnH) * 0.5f);
		const float btnX = px + padX;
		const float btnW = 224.0f;
		const bool tgHot = (ui.hoverRow == kTgBtnHitId);
		PushRect(btnX, btnY, btnW, btnH, tgHot ? kColActiveFill : kColTgBg);
		if (!tgHot) {
			PushRect(btnX, btnY, btnW, 1.0f, kColTgEdge);
			PushRect(btnX, btnY + btnH - 1.0f, btnW, 1.0f, kColTgEdge);
			PushRect(btnX, btnY, 1.0f, btnH, kColTgEdge);
			PushRect(btnX + btnW - 1.0f, btnY, 1.0f, btnH, kColTgEdge);
		}
		const char *tgLbl = "TELEGRAM  @softik_inquisitor";
		const float tgW = MeasureText(1, tgLbl);
		PushText(1, btnX + floorf((btnW - tgW) * 0.5f), btnY + 10.0f, tgLbl, tgHot ? kColActiveText : kColAccent);

		const char *hint = g_cfg.english ? "F11 / ESC  Close" : "F11 / ESC  Закрыть";
		const float hW = MeasureText(1, hint);
		PushText(1, px + pw - padX - hW, footTopY + 21.0f, hint, kColTextDim);
	}

	void RecordDrawCommands(ID3D11DeviceContext *target, ID3D11RenderTargetView *bbRtv,
	                        ID3D11Buffer *vb, UINT sw, UINT sh, UINT drawVertCount) const
	{
		const UINT stride = sizeof(UiVert), offset = 0;
		const float bf[4] = {};
		D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(sw), static_cast<float>(sh), 0.0f, 1.0f };
		bool needSetRt = (target == m_defCtx);
		if (!needSetRt) {
			ID3D11RenderTargetView *curRtv = nullptr;
			ID3D11DepthStencilView *curDsv = nullptr;
			target->OMGetRenderTargets(1, &curRtv, &curDsv);
			needSetRt = (curRtv != bbRtv);
			if (curRtv) curRtv->Release();
			if (curDsv) curDsv->Release();
		}
		if (needSetRt) target->OMSetRenderTargets(1, &bbRtv, nullptr);
		target->RSSetViewports(1, &vp);
		target->IASetInputLayout(m_il);
		target->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		target->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
		target->VSSetShader(m_vs, nullptr, 0);
		target->PSSetShader(m_ps, nullptr, 0);
		target->VSSetConstantBuffers(0, 1, &m_cb);
		target->PSSetShaderResources(0, 1, &m_atlasSrv);
		target->PSSetSamplers(0, 1, &m_smp);
		target->OMSetBlendState(m_blend, bf, 0xFFFFFFFFu);
		target->OMSetDepthStencilState(m_ds, 0);
		target->RSSetState(m_rs);
		target->Draw(drawVertCount, 0u);
	}

	void Render(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11RenderTargetView *bbRtv, UINT sw, UINT sh)
	{
		// Safe release hook invoked by D3D11Presenter::ReleaseBackbuffer() before ResizeBuffers/SetFullscreenState.
		if (!bbRtv) {
			InvalidateHudCl();
			return;
		}
		if (!dev || !ctx || sw < 64u || sh < 64u) return;
		const bool menuOpen = UiIsMenuOpen();
		UiOverlayState ui{};
		if (menuOpen) {
			UiReadState(ui);
		} else {
			ui.hudVisible = UiIsHudVisible();
			ui.menuOpen   = false;
		}
		const bool debugHud = UiIsDebugHud();
		if (!ui.hudVisible && !ui.menuOpen && !debugHud) return;
		if (!EnsureInit(dev)) return;

		const bool tgHovNow = IsHudTgLinkHovered();
		const bool hudTextDue = !m_hudLine[0] || debugHud != m_lastDebugHud || tgHovNow != m_lastTgHovered ||
		                        (GetTickCount64() - m_lastHudTick) >= 250u;
		const bool canReuseVb = !ui.menuOpen && m_vbCacheValid && !hudTextDue &&
		                        m_vbCacheSw == sw && m_vbCacheSh == sh && !m_atlasDirty && m_vbCachedCount > 0u;

		if (canReuseVb && m_hudCl && m_hudClRtv == bbRtv &&
		    m_hudClSw == sw && m_hudClSh == sh && m_hudClVerts == m_vbCachedCount) {
			ctx->ExecuteCommandList(m_hudCl, FALSE);
			return;
		}

		UINT drawVertCount = m_vbCachedCount;
		ID3D11Buffer *activeVb = m_vbCachedUseHud ? m_hudVb : m_vb;
		if (!canReuseVb) {
			InvalidateHudCl();
			TelemetrySnapshot t{};
			TelemetryRead(t);

			m_verts.clear();
			if (ui.hudVisible || debugHud)
				RenderHud(sw, sh, t, debugHud);
			if (ui.menuOpen)
				RenderSettingsPanel(sw, sh, t, ui);
			if (m_verts.empty()) {
				m_vbCacheValid  = false;
				m_vbCachedCount = 0u;
				return;
			}

			if (m_atlasDirty) {
				ctx->UpdateSubresource(m_atlasTex, 0, nullptr, m_atlasCpu.data(), kAtlasW * 4u, 0);
				m_atlasDirty = false;
			}

			const bool useHudVb = !ui.menuOpen && m_hudVb && m_verts.size() <= kMaxHudVerts;
			activeVb = useHudVb ? m_hudVb : m_vb;
			D3D11_MAPPED_SUBRESOURCE mr{};
			if (SUCCEEDED(ctx->Map(activeVb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mr))) {
				memcpy(mr.pData, m_verts.data(), m_verts.size() * sizeof(UiVert));
				ctx->Unmap(activeVb, 0);
			} else {
				return;
			}
			drawVertCount = static_cast<UINT>(m_verts.size());
			if (m_vbCacheSw != sw || m_vbCacheSh != sh) {
				UiCb cb{ { 1.0f / static_cast<float>(sw), 1.0f / static_cast<float>(sh) }, { 0.0f, 0.0f } };
				if (SUCCEEDED(ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mr))) {
					memcpy(mr.pData, &cb, sizeof(cb));
					ctx->Unmap(m_cb, 0);
				} else {
					return;
				}
				m_vbCacheSw = sw;
				m_vbCacheSh = sh;
			}
			m_vbCachedCount  = drawVertCount;
			m_vbCachedUseHud = useHudVb;
			m_vbCacheValid   = !ui.menuOpen;
		}

		if (!ui.menuOpen && m_defCtx && !m_atlasDirty) {
			InvalidateHudCl();
			RecordDrawCommands(m_defCtx, bbRtv, activeVb, sw, sh, drawVertCount);
			if (SUCCEEDED(m_defCtx->FinishCommandList(FALSE, &m_hudCl)) && m_hudCl) {
				m_hudClRtv   = bbRtv;
				m_hudClSw    = sw;
				m_hudClSh    = sh;
				m_hudClVerts = drawVertCount;
				ctx->ExecuteCommandList(m_hudCl, FALSE);
				return;
			}
			m_defCtx->ClearState();
			InvalidateHudCl();
		}
		RecordDrawCommands(ctx, bbRtv, activeVb, sw, sh, drawVertCount);
	}

private:
	ID3D11Device             *m_dev      = nullptr;
	bool                      m_initOk   = false;
	ID3D11DeviceContext      *m_defCtx   = nullptr;
	ID3D11CommandList        *m_hudCl    = nullptr;
	ID3D11RenderTargetView   *m_hudClRtv = nullptr;
	UINT                      m_hudClSw  = 0u;
	UINT                      m_hudClSh  = 0u;
	UINT                      m_hudClVerts = 0u;
	ID3D11InputLayout        *m_il       = nullptr;
	ID3D11VertexShader       *m_vs       = nullptr;
	ID3D11PixelShader        *m_ps       = nullptr;
	ID3D11Buffer             *m_cb       = nullptr;
	ID3D11Buffer             *m_vb       = nullptr;
	ID3D11Buffer             *m_hudVb    = nullptr;
	ID3D11Texture2D          *m_atlasTex = nullptr;
	ID3D11ShaderResourceView *m_atlasSrv = nullptr;
	ID3D11SamplerState       *m_smp      = nullptr;
	ID3D11BlendState         *m_blend    = nullptr;
	ID3D11DepthStencilState  *m_ds       = nullptr;
	ID3D11RasterizerState    *m_rs       = nullptr;

	HDC                       m_hdc      = nullptr;
	HFONT                     m_fonts[4] = {};
	float                     m_ascent[4]= { 11.0f, 10.0f, 12.0f, 16.0f };
	uint32_t                  m_shelfX   = 1u;
	uint32_t                  m_shelfY   = 1u;
	uint32_t                  m_shelfH   = 0u;
	bool                      m_atlasDirty = false;
	std::vector<uint8_t>      m_atlasCpu;
	std::vector<uint8_t>      m_scratch;
	std::unordered_map<uint32_t, GlyphMetric> m_glyphs;
	std::vector<UiVert>       m_verts;
	char                      m_hudLine[128]     = {};
	char                      m_hudDbgLine1[128] = {};
	char                      m_hudDbgLine2[128] = {};
	ULONGLONG                 m_lastHudTick      = 0u;
	bool                      m_lastDebugHud     = false;
	bool                      m_lastTgHovered    = false;
	bool                      m_hudDbgHasErr     = false;
	UINT                      m_vbCachedCount    = 0u;
	UINT                      m_vbCacheSw        = 0u;
	UINT                      m_vbCacheSh        = 0u;
	bool                      m_vbCacheValid     = false;
	bool                      m_vbCachedUseHud   = false;
};

NativeUiRenderer g_renderer;

} // namespace

void RenderOverlayOnRenderThread(ID3D11Device *dev, ID3D11DeviceContext *ctx,
                                 ID3D11RenderTargetView *bbRtv, UINT w, UINT h)
{
	g_renderer.Render(dev, ctx, bbRtv, w, h);
}

void ShutdownOverlayOnRenderThread()
{
	g_renderer.Shutdown();
}

} // namespace mc::ui
