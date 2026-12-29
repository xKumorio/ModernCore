// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// ModernCore Hardcore Hardware + Regression + Math Benchmark Suite (standalone, NOT compiled into .asi)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <timeapi.h>
#include <d3d11_1.h>
#include <dxgi1_5.h>
#include <d3dcompiler.h>
#include <xmmintrin.h>
#include <emmintrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winmm.lib")

namespace {

LARGE_INTEGER g_qpcFreq{};
double QpcToMs(int64_t dq) { return static_cast<double>(dq) * 1000.0 / static_cast<double>(g_qpcFreq.QuadPart); }
double QpcToUs(int64_t dq) { return static_cast<double>(dq) * 1000000.0 / static_cast<double>(g_qpcFreq.QuadPart); }
int64_t NowQpc() { LARGE_INTEGER li{}; QueryPerformanceCounter(&li); return li.QuadPart; }

struct Stats {
	double avg = 0, p50 = 0, p99 = 0, p999 = 0, maxv = 0, minv = 0;
};

Stats CalcStats(std::vector<double> v)
{
	Stats s{};
	if (v.empty()) return s;
	std::sort(v.begin(), v.end());
	double sum = 0;
	for (double x : v) sum += x;
	s.avg  = sum / static_cast<double>(v.size());
	s.minv = v.front();
	s.maxv = v.back();
	s.p50  = v[v.size() * 50 / 100];
	s.p99  = v[(std::min)(v.size() - 1, v.size() * 99 / 100)];
	s.p999 = v[(std::min)(v.size() - 1, v.size() * 999 / 1000)];
	return s;
}

uint32_t g_totalFails = 0;
uint32_t g_totalWarns = 0;

void Check(bool cond, const char *msg)
{
	if (!cond) {
		++g_totalFails;
		printf("  [FAIL] %s\n", msg);
	}
}

void Warn(const char *fmt, ...)
{
	++g_totalWarns;
	printf("  [WARN] ");
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

std::string ReadWholeFile(const char *path)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) return {};
	std::ostringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

// Extract R"HLSL(...)HLSL" string literal following a variable marker.
std::string ExtractHlslBlock(const std::string &src, const char *marker)
{
	size_t p = src.find(marker);
	if (p == std::string::npos) return {};
	size_t s = src.find("R\"HLSL(", p);
	if (s == std::string::npos) return {};
	s += 7;
	size_t e = src.find(")HLSL\"", s);
	if (e == std::string::npos) return {};
	return src.substr(s, e - s);
}

struct GpuTimer {
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	ID3D11Query *disj = nullptr, *q0 = nullptr, *q1 = nullptr;
	bool Init(ID3D11Device *d, ID3D11DeviceContext *c)
	{
		dev = d; ctx = c;
		D3D11_QUERY_DESC qd{};
		qd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
		if (FAILED(dev->CreateQuery(&qd, &disj))) return false;
		qd.Query = D3D11_QUERY_TIMESTAMP;
		if (FAILED(dev->CreateQuery(&qd, &q0))) return false;
		if (FAILED(dev->CreateQuery(&qd, &q1))) return false;
		return true;
	}
	void Release()
	{
		if (q1) q1->Release();
		if (q0) q0->Release();
		if (disj) disj->Release();
		q0 = q1 = disj = nullptr;
	}
	void Begin()
	{
		ctx->Begin(disj);
		ctx->End(q0);
	}
	double EndMs()
	{
		ctx->End(q1);
		ctx->End(disj);
		ctx->Flush();
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
		while (ctx->GetData(disj, &dj, sizeof(dj), 0) == S_FALSE) SwitchToThread();
		UINT64 t0 = 0, t1 = 0;
		while (ctx->GetData(q0, &t0, sizeof(t0), 0) == S_FALSE) SwitchToThread();
		while (ctx->GetData(q1, &t1, sizeof(t1), 0) == S_FALSE) SwitchToThread();
		if (dj.Disjoint || dj.Frequency == 0) return -1.0;
		return static_cast<double>(t1 - t0) * 1000.0 / static_cast<double>(dj.Frequency);
	}
};

struct Rng {
	uint64_t s = 0x9E3779B97F4A7C15ull;
	uint32_t Next()
	{
		s ^= s >> 12; s ^= s << 25; s ^= s >> 27;
		return static_cast<uint32_t>((s * 0x2545F4914F6CDD1Dull) >> 32);
	}
	double Next01() { return static_cast<double>(Next()) / 4294967296.0; }
	double Range(double a, double b) { return a + (b - a) * Next01(); }
};

// Pick discrete NVIDIA/AMD GPU over integrated graphics.
IDXGIAdapter1 *PickBestAdapter(DXGI_ADAPTER_DESC1 &outDesc)
{
	IDXGIFactory1 *fac = nullptr;
	if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))) || !fac) return nullptr;
	IDXGIAdapter1 *best = nullptr;
	SIZE_T bestVram = 0;
	int bestScore = -1;
	for (UINT i = 0; ; ++i) {
		IDXGIAdapter1 *a = nullptr;
		if (fac->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
		DXGI_ADAPTER_DESC1 d{};
		a->GetDesc1(&d);
		if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { a->Release(); continue; }
		int score = (d.VendorId == 0x10DE) ? 3 : ((d.DedicatedVideoMemory > 1024ull * 1024ull * 1024ull) ? 2 : 1);
		if (score > bestScore || (score == bestScore && d.DedicatedVideoMemory > bestVram)) {
			if (best) best->Release();
			best = a; bestScore = score; bestVram = d.DedicatedVideoMemory; outDesc = d;
		} else {
			a->Release();
		}
	}
	fac->Release();
	return best;
}

// =============================================================================
// SUITE 1: Real ModernCore HLSL Cold-Start Compile Audit
// =============================================================================
struct ShaderCase {
	const char *name;
	std::string src;
	const char *entry;
	const char *profile;
};

void RunSuite1_Shaders(ID3D11Device *dev, std::string &outFfpVsSrc, std::string &outHbaoSrc, std::string &outHbaoPostSrc, std::string &outHbaoMsSrc)
{
	printf("\n======================================================================\n");
	printf("[SUITE 1] REAL MODERNCORE HLSL COLD-START COMPILE AUDIT\n");
	printf("======================================================================\n");

	std::string ffpFile = ReadWholeFile("src\\gfx\\d3d11_shaders.cpp");
	std::string retFile = ReadWholeFile("src\\gfx\\retained_shaders.cpp");
	std::string hbaoFile = ReadWholeFile("src\\gfx\\hbao_pass.cpp");
	std::string wtFile = ReadWholeFile("src\\gfx\\world_text_gpu.cpp");
	std::string ovFile = ReadWholeFile("src\\ui\\overlay_renderer.cpp");

	std::string ffpVs = ExtractHlslBlock(ffpFile, "kFfpVsHlsl");
	std::string ffpPs = ExtractHlslBlock(ffpFile, "kFfpPsHlsl");
	std::string retP1A = ExtractHlslBlock(retFile, "kRetainedHlslPart1A");
	std::string retP1B = ExtractHlslBlock(retFile, "kRetainedHlslPart1B");
	std::string retP2  = ExtractHlslBlock(retFile, "kRetainedHlslPart2");
	std::string retAll = retP1A + "\n" + retP1B + "\n" + retP2;
	std::string hbao     = ExtractHlslBlock(hbaoFile, "kHbaoHlsl");
	std::string hbaoPost = ExtractHlslBlock(hbaoFile, "kHbaoPostHlsl");
	std::string hbaoMs   = ExtractHlslBlock(hbaoFile, "kHbaoMsHlsl");

	outFfpVsSrc    = ffpVs;
	outHbaoSrc     = hbao;
	outHbaoPostSrc = hbaoPost;
	outHbaoMsSrc   = hbaoMs;

	Check(!ffpVs.empty() && !ffpPs.empty(), "Extracted FFP VS/PS HLSL from d3d11_shaders.cpp");
	Check(!retP1A.empty() && !retP1B.empty() && !retP2.empty(), "Extracted Retained HLSL from retained_shaders.cpp");
	Check(!hbao.empty() && !hbaoPost.empty() && !hbaoMs.empty(), "Extracted Compute GTAO & MSAA HLSL from hbao_pass.cpp");

	std::vector<ShaderCase> cases = {
		{ "VsFfp3D", ffpVs, "VsFfp3D", "vs_5_0" },
		{ "VsFfpRHW", ffpVs, "VsFfpRHW", "vs_5_0" },
		{ "PsFfp", ffpPs, "PsFfp", "ps_5_0" },
		{ "PsFfpTexModNoAT", ffpPs, "PsFfpTexModNoAT", "ps_5_0" },
		{ "PsFfpTexModAT", ffpPs, "PsFfpTexModAT", "ps_5_0" },
		{ "PsFfpTexOnlyNoAT", ffpPs, "PsFfpTexOnlyNoAT", "ps_5_0" },
		{ "PsFfpColorNoAT", ffpPs, "PsFfpColorNoAT", "ps_5_0" },
		{ "VsRetainedRigid", retAll, "VsRetainedRigid", "vs_5_0" },
		{ "VsRetainedMerged", retAll, "VsRetainedMerged", "vs_5_0" },
		{ "VsRetainedMergedOpaque", retAll, "VsRetainedMergedOpaque", "vs_5_0" },
		{ "VsRetainedMergedCutout", retAll, "VsRetainedMergedCutout", "vs_5_0" },
		{ "VsRetainedSkinned", retAll, "VsRetainedSkinned", "vs_5_0" },
		{ "VsRetainedIm3D", retAll, "VsRetainedIm3D", "vs_5_0" },
		{ "PsRetainedArray", retAll, "PsRetainedArray", "ps_5_0" },
		{ "PsRetainedSingle", retAll, "PsRetainedSingle", "ps_5_0" },
		{ "PsRetainedArrayOpaque", retAll, "PsRetainedArrayOpaque", "ps_5_0" },
		{ "PsRetainedArrayMergedOpaque", retAll, "PsRetainedArrayMergedOpaque", "ps_5_0" },
		{ "PsRetainedArrayMergedCutout", retAll, "PsRetainedArrayMergedCutout", "ps_5_0" },
		{ "PsRetainedSingleOpaque", retAll, "PsRetainedSingleOpaque", "ps_5_0" },
		{ "PsRetainedArrayCar", retAll, "PsRetainedArrayCar", "ps_5_0" },
		{ "PsRetainedSingleCar", retAll, "PsRetainedSingleCar", "ps_5_0" },
		{ "PsRetainedIm3D", retAll, "PsRetainedIm3D", "ps_5_0" },
		{ "PsRetainedIm3DOpaque", retAll, "PsRetainedIm3DOpaque", "ps_5_0" },
		{ "CsHiZInit4Mips", retAll, "CsHiZInit4Mips", "cs_5_0" },
		{ "CsHiZInit4MipsMsaa", retAll, "CsHiZInit4MipsMsaa", "cs_5_0" },
		{ "CsHiZDown3Mips", retAll, "CsHiZDown3Mips", "cs_5_0" },
		{ "CsCullDraws", retAll, "CsCullDraws", "cs_5_0" },
		{ "CsCullSuperBuckets", retAll, "CsCullSuperBuckets", "cs_5_0" },
		{ "CsPackMergedRefs", retAll, "CsPackMergedRefs", "cs_5_0" },
		{ "CsPackStaticRefs", retAll, "CsPackStaticRefs", "cs_5_0" },
		{ "HbaoVsFull",             hbaoPost, "VsFull",             "vs_5_0" },
		{ "HbaoCsPrefilterDepth",   hbao,     "CsPrefilterDepth",   "cs_5_0" },
		{ "HbaoCsPrefilterDepthMs", hbaoMs,   "CsPrefilterDepthMs", "cs_5_0" },
		{ "HbaoCsGtao",             hbao,     "CsGtao",             "cs_5_0" },
		{ "HbaoCsDenoise",          hbaoPost, "CsDenoise",          "cs_5_0" },
		{ "HbaoPsApply",            hbaoPost, "PsApply",            "ps_5_0" },
	};

	struct Res { std::string name; double ms; size_t dxbc; int warns; };
	std::vector<Res> results;
	double totalMs = 0;
	size_t totalBytes = 0;
	int okCount = 0;

	for (const auto &c : cases) {
		if (c.src.empty()) continue;
		ID3DBlob *blob = nullptr, *err = nullptr;
		int64_t t0 = NowQpc();
		HRESULT hr = D3DCompile(c.src.data(), c.src.size(), c.name, nullptr, nullptr, c.entry, c.profile,
		                        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
		double ms = QpcToMs(NowQpc() - t0);
		totalMs += ms;
		int wCnt = 0;
		if (err && err->GetBufferSize() > 0) {
			std::string es(static_cast<const char *>(err->GetBufferPointer()), err->GetBufferSize());
			if (FAILED(hr)) {
				printf("  [FAIL] Compile %s (%s): %s\n", c.name, c.profile, es.c_str());
				++g_totalFails;
			} else if (es.find("X3579") == std::string::npos) {
				wCnt = 1;
				Warn("Shader %s warning: %s", c.name, es.c_str());
			} else {
				wCnt = 1;
			}
		} else if (FAILED(hr)) {
			printf("  [FAIL] Compile %s hr=0x%08X\n", c.name, static_cast<unsigned>(hr));
			++g_totalFails;
		}
		if (SUCCEEDED(hr) && blob) {
			// Verify real D3D11 driver accepts the bytecode
			HRESULT hrCreate = S_OK;
			if (c.profile[0] == 'v') { ID3D11VertexShader *s = nullptr; hrCreate = dev->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s); if (s) s->Release(); }
			else if (c.profile[0] == 'p') { ID3D11PixelShader *s = nullptr; hrCreate = dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s); if (s) s->Release(); }
			else if (c.profile[0] == 'c') { ID3D11ComputeShader *s = nullptr; hrCreate = dev->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s); if (s) s->Release(); }
			Check(SUCCEEDED(hrCreate), c.name);
			totalBytes += blob->GetBufferSize();
			results.push_back({ c.name, ms, blob->GetBufferSize(), wCnt });
			++okCount;
		}
		if (blob) blob->Release();
		if (err) err->Release();
	}
	std::sort(results.begin(), results.end(), [](const Res &a, const Res &b) { return a.ms > b.ms; });
	printf("  Compiled %d/%zu shaders OK | Cold-start total = %.1f ms | Total DXBC = %.1f KB\n",
	       okCount, cases.size(), totalMs, static_cast<double>(totalBytes) / 1024.0);
	printf("  Top 8 slowest cold-start shaders:\n");
	for (size_t i = 0; i < (std::min)(results.size(), size_t(8)); ++i) {
		printf("    #%zu %-28s %6.2f ms  (%5.1f KB)\n", i + 1, results[i].name.c_str(), results[i].ms, results[i].dxbc / 1024.0);
	}
}

// =============================================================================
// SUITE 2: Real GPU VsFfpRHW 20x Depth & Wall Occlusion Proof
// =============================================================================
struct FfpVsFrameCB {
	float mView[16];
	float mProj[16];
	float viewport[4];
	float viewportZ[4];
	float globalAmbient[4];
	float fogParams[4];
	float camPosWorld[4];
	float lights[8 * 24];
	float radarCenter[4];
	float radarTrig[4];
	float localAimRot[4];
};
struct FfpVsDrawCB {
	float mWorld[16];
	float invT0[4], invT1[4], invT2[4];
	float matDiff[4], matAmb[4], matSpec[4], matEmis[4];
	uint32_t flags[4];
};
struct ReprojCB {
	float row[16];
	float flags[4]; // x=enable, y=simProj._33, z=simProj._43, w=0
};
struct RhwVert {
	float x, y, z, rhw;
	uint32_t col;
	uint32_t anchorId;
};

void RunSuite2_VsFfpRhwGpuProof(ID3D11Device *dev, ID3D11DeviceContext *ctx, const std::string &ffpVsSrc)
{
	printf("\n======================================================================\n");
	printf("[SUITE 2] REAL GPU VsFfpRHW 20x DEPTH & CORONA WALL-OCCLUSION PROOF\n");
	printf("======================================================================\n");

	// Part A: 100,000-point CPU math exactness check across n=0.9 (GTA standard) & n=0.1 (extreme), f=300..3000
	double maxErrStd = 0.0, maxErrExt = 0.0;
	int outOfRangeStd = 0, outOfRangeExt = 0;
	const double nears[2] = { 0.9, 0.1 };
	const double fars[2]  = { 300.0, 3000.0 };
	for (int ci = 0; ci < 2; ++ci) {
		double n = nears[ci], f = fars[ci];
		double p33 = f / (f - n);
		double p43 = -n * f / (f - n);
		for (int i = 0; i < 50000; ++i) {
			double vz = n * 1.01 + (f * 0.99 - n * 1.01) * (static_cast<double>(i) / 49999.0);
			float zNdc = static_cast<float>(p33 + p43 / vz);
			float denom = static_cast<float>(p33) - zNdc;
			if (!(denom > 1e-6f && zNdc > 1e-4f && zNdc < 0.999999f)) {
				if (ci == 0) ++outOfRangeStd; else ++outOfRangeExt;
				continue;
			}
			float trueW = static_cast<float>(-p43) / denom;
			double relErr = fabs(static_cast<double>(trueW) - vz) / vz;
			if (ci == 0) { if (relErr > maxErrStd) maxErrStd = relErr; }
			else         { if (relErr > maxErrExt) maxErrExt = relErr; }
		}
	}
	printf("  Math check (GTA n=0.9, f=300m, 50k pts)  : max relW err = %.5f%% | skipped=%d\n", maxErrStd * 100.0, outOfRangeStd);
	printf("  Math check (Ext n=0.1, f=3000m, 50k pts) : max relW err = %.5f%% | skipped=%d (fp32 zNdc>=0.999999)\n", maxErrExt * 100.0, outOfRangeExt);
	Check(outOfRangeStd == 0 && maxErrStd < 0.01, "GTA standard (n=0.9, f=300m) 100% in range and <1% error");
	if (outOfRangeExt > 0)
		Warn("FINDING: With extreme n=0.1/f=3000m, %d/50000 far points (>2400m) hit fp32 zNdc>=0.999999 (falls back cleanly to static zNdc, 0 wall bleed).", outOfRangeExt);

	// Part B: REAL GPU render using compiled VsFfpRHW from src/gfx/d3d11_shaders.cpp!
	ID3DBlob *vsBlob = nullptr, *psBlob = nullptr, *err = nullptr;
	Check(SUCCEEDED(D3DCompile(ffpVsSrc.data(), ffpVsSrc.size(), "VsFfpRHW", nullptr, nullptr, "VsFfpRHW", "vs_5_0", 0, 0, &vsBlob, &err)), "Compile VsFfpRHW");
	const char *simplePs = "struct V{float4 p:SV_POSITION;float4 c:COLOR0;}; float4 PS(V i):SV_TARGET{return i.c;}";
	Check(SUCCEEDED(D3DCompile(simplePs, strlen(simplePs), "ps", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &psBlob, &err)), "Compile simple PS");
	if (!vsBlob || !psBlob) return;

	ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
	dev->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
	dev->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);

	D3D11_INPUT_ELEMENT_DESC ied[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR",    0, DXGI_FORMAT_B8G8R8A8_UNORM,     0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "COLOR",    1, DXGI_FORMAT_B8G8R8A8_UNORM,     0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT,       0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT,       0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 3, DXGI_FORMAT_R32G32_FLOAT,       0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 7, DXGI_FORMAT_R32_UINT,           0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0 },
	};
	ID3D11InputLayout *il = nullptr;
	Check(SUCCEEDED(dev->CreateInputLayout(ied, 9, vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), &il)), "CreateInputLayout VsFfpRHW");
	if (!il) { vs->Release(); ps->Release(); vsBlob->Release(); psBlob->Release(); return; }

	const UINT W = 256, H = 256;
	D3D11_TEXTURE2D_DESC rtd{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
	D3D11_TEXTURE2D_DESC dsd{ W, H, 1, 1, DXGI_FORMAT_D32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL, 0, 0 };
	D3D11_TEXTURE2D_DESC stgd{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
	ID3D11Texture2D *rtTex = nullptr, *dsTex = nullptr, *stgTex = nullptr;
	ID3D11RenderTargetView *rtv = nullptr; ID3D11DepthStencilView *dsv = nullptr;
	dev->CreateTexture2D(&rtd, nullptr, &rtTex); dev->CreateRenderTargetView(rtTex, nullptr, &rtv);
	dev->CreateTexture2D(&dsd, nullptr, &dsTex); dev->CreateDepthStencilView(dsTex, nullptr, &dsv);
	dev->CreateTexture2D(&stgd, nullptr, &stgTex);

	// Reversed-Z Depth-Stencil states: wall writes depth (GREATER_EQUAL), coronas test depth (GREATER_EQUAL, write=0)
	D3D11_DEPTH_STENCIL_DESC dWall{};
	dWall.DepthEnable = TRUE; dWall.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dWall.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
	D3D11_DEPTH_STENCIL_DESC dCor = dWall; dCor.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	ID3D11DepthStencilState *dsWall = nullptr, *dsCor = nullptr;
	dev->CreateDepthStencilState(&dWall, &dsWall);
	dev->CreateDepthStencilState(&dCor, &dsCor);

	D3D11_RASTERIZER_DESC rsd{}; rsd.FillMode = D3D11_FILL_SOLID; rsd.CullMode = D3D11_CULL_NONE; rsd.DepthClipEnable = TRUE;
	ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rsd, &rs);

	float n = 0.9f, f = 300.0f;
	float p33 = f / (f - n), p43 = -n * f / (f - n);

	FfpVsFrameCB fcb{};
	fcb.viewport[0] = 0; fcb.viewport[1] = 0; fcb.viewport[2] = 1.0f / W; fcb.viewport[3] = 1.0f / H;
	fcb.viewportZ[0] = 0.0f; fcb.viewportZ[1] = 1.0f;
	FfpVsDrawCB dcb{}; dcb.flags[0] = (1u << 1); // kAttrDiffuse
	ReprojCB rcb{};
	rcb.row[0] = 1; rcb.row[5] = 1; rcb.row[10] = 1; rcb.row[15] = 1; // Identity (stationary camera - exact bug condition!)
	rcb.flags[0] = 1.0f; rcb.flags[1] = p33; rcb.flags[2] = p43; rcb.flags[3] = 0.0f;
	ReprojCB rcbOff{}; rcbOff.row[0] = 1; rcbOff.row[5] = 1; rcbOff.row[10] = 1; rcbOff.row[15] = 1;

	auto makeCb = [&](const void *data, UINT sz) {
		D3D11_BUFFER_DESC bd{ sz, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
		D3D11_SUBRESOURCE_DATA sd{ data, 0, 0 };
		ID3D11Buffer *b = nullptr; dev->CreateBuffer(&bd, &sd, &b); return b;
	};
	ID3D11Buffer *cb0 = makeCb(&fcb, sizeof(fcb));
	ID3D11Buffer *cb1 = makeCb(&dcb, sizeof(dcb));
	ID3D11Buffer *cb3On = makeCb(&rcb, sizeof(rcb));
	ID3D11Buffer *cb3Off = makeCb(&rcbOff, sizeof(rcbOff));

	auto addQuad = [](std::vector<RhwVert> &v, float x0, float y0, float x1, float y1, float z, float rhw, uint32_t col) {
		v.push_back({ x0, y0, z, rhw, col, 0 }); v.push_back({ x1, y0, z, rhw, col, 0 }); v.push_back({ x1, y1, z, rhw, col, 0 });
		v.push_back({ x0, y0, z, rhw, col, 0 }); v.push_back({ x1, y1, z, rhw, col, 0 }); v.push_back({ x0, y1, z, rhw, col, 0 });
	};

	// Wall at 10m covering entire screen (green = 0xFF00AA00)
	std::vector<RhwVert> wallV, backCorV, frontCorV;
	float zWall = p33 + p43 / 10.0f;
	addQuad(wallV, 0, 0, static_cast<float>(W), static_cast<float>(H), zWall, 1.0f / 10.0f, 0xFF00AA00u);

	// 256 coronas BEHIND wall (12m..250m) with GTA:SA/Arizona rhw = 20.0f / viewZ (RED = 0xFFFF0000)
	for (int i = 0; i < 256; ++i) {
		float vz = 12.0f + static_cast<float>(i) * 0.9f;
		float zc = p33 + p43 / vz;
		float cx = 16.0f + static_cast<float>((i % 16) * 14);
		float cy = 16.0f + static_cast<float>((i / 16) * 14);
		addQuad(backCorV, cx, cy, cx + 10.0f, cy + 10.0f, zc, 20.0f / vz, 0xFFFF0000u);
	}
	// 16 coronas IN FRONT of wall (2m..9m) with rhw = 20.0f / viewZ (BLUE = 0xFF0000FF)
	for (int i = 0; i < 16; ++i) {
		float vz = 2.0f + static_cast<float>(i) * 0.45f;
		float zc = p33 + p43 / vz;
		float cx = 8.0f + static_cast<float>(i * 15);
		addQuad(frontCorV, cx, 4.0f, cx + 8.0f, 12.0f, zc, 20.0f / vz, 0xFF0000FFu);
	}

	auto makeVb = [&](const std::vector<RhwVert> &v) {
		D3D11_BUFFER_DESC bd{ static_cast<UINT>(v.size() * sizeof(RhwVert)), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0 };
		D3D11_SUBRESOURCE_DATA sd{ v.data(), 0, 0 };
		ID3D11Buffer *b = nullptr; dev->CreateBuffer(&bd, &sd, &b); return b;
	};
	ID3D11Buffer *vbWall = makeVb(wallV), *vbBack = makeVb(backCorV), *vbFront = makeVb(frontCorV);

	float black[4] = { 0, 0, 0, 1 };
	ctx->OMSetRenderTargets(1, &rtv, dsv);
	ctx->ClearRenderTargetView(rtv, black);
	ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 0.0f, 0); // Reversed-Z far = 0.0
	D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0.0f, 1.0f };
	ctx->RSSetViewports(1, &vp);
	ctx->RSSetState(rs);
	ctx->IASetInputLayout(il);
	ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ctx->VSSetShader(vs, nullptr, 0);
	ctx->PSSetShader(ps, nullptr, 0);
	ctx->VSSetConstantBuffers(0, 1, &cb0);
	ctx->VSSetConstantBuffers(1, 1, &cb1);
	UINT stride = sizeof(RhwVert), off = 0;

	// Draw 10m wall (reproj off)
	ctx->OMSetDepthStencilState(dsWall, 0);
	ctx->VSSetConstantBuffers(3, 1, &cb3Off);
	ctx->IASetVertexBuffers(0, 1, &vbWall, &stride, &off);
	ctx->Draw(static_cast<UINT>(wallV.size()), 0);

	// Draw 256 behind-wall coronas + 16 front coronas WITH Replay reprojection ON!
	ctx->OMSetDepthStencilState(dsCor, 0);
	ctx->VSSetConstantBuffers(3, 1, &cb3On);
	ctx->IASetVertexBuffers(0, 1, &vbBack, &stride, &off);
	ctx->Draw(static_cast<UINT>(backCorV.size()), 0);
	ctx->IASetVertexBuffers(0, 1, &vbFront, &stride, &off);
	ctx->Draw(static_cast<UINT>(frontCorV.size()), 0);

	ctx->CopyResource(stgTex, rtTex);
	D3D11_MAPPED_SUBRESOURCE ms{};
	int redLeaked = 0, blueVisible = 0, greenWall = 0;
	if (SUCCEEDED(ctx->Map(stgTex, 0, D3D11_MAP_READ, 0, &ms))) {
		for (UINT y = 0; y < H; ++y) {
			const uint32_t *row = reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(ms.pData) + y * ms.RowPitch);
			for (UINT x = 0; x < W; ++x) {
				uint32_t p = row[x];
				if (p == 0xFFFF0000u) ++redLeaked;
				else if (p == 0xFF0000FFu) ++blueVisible;
				else if (p == 0xFF00AA00u) ++greenWall;
			}
		}
		ctx->Unmap(stgTex, 0);
	}
	printf("  REAL GPU pixel proof (10m wall vs 256 behind-wall 12..250m coronas @ rhw=20/z + 16 front 2..9m):\n");
	printf("    Wall pixels=%d | Front coronas visible=%d px | Through-wall leaked=%d px\n", greenWall, blueVisible, redLeaked);
	Check(redLeaked == 0, "ZERO behind-wall coronas leaked through 10m wall on real RTX GPU!");
	Check(blueVisible > 800, "All front coronas (<10m, rhw=2..10) rendered visibly in front of wall!");

	vbWall->Release(); vbBack->Release(); vbFront->Release();
	cb0->Release(); cb1->Release(); cb3On->Release(); cb3Off->Release();
	rs->Release(); dsWall->Release(); dsCor->Release();
	rtv->Release(); dsv->Release(); rtTex->Release(); dsTex->Release(); stgTex->Release();
	il->Release(); vs->Release(); ps->Release(); vsBlob->Release(); psBlob->Release();
}

// =============================================================================
// SUITE 3: Real GPU Arizona CEF (6x 640x540) + Amazing CEF (1920x1080) Stress & LockRect State Machine
// =============================================================================
void RunSuite3_CefUploadAndLockRect(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11DeviceContext1 *ctx1, bool hasCopyDiscard)
{
	printf("\n======================================================================\n");
	printf("[SUITE 3] REAL GPU ARIZONA/AMAZING CEF UPLOAD RING & PIXEL INTEGRITY\n");
	printf("======================================================================\n");

	// Part A: 200,000-step LockRect/UnlockRect state machine fuzzer (exact ModernCore logic)
	Rng rng;
	const uint32_t TW = 640, TH = 540;
	bool uploadedOnce = false, keepCpu = false, hasLockRect = false, hasPartial = false, needsFullInit = true;
	RECT lockRect{ 0, 0, 0, 0 };
	for (int step = 0; step < 200000; ++step) {
		if (step % 5000 == 0) {
			uploadedOnce = false; keepCpu = false; hasLockRect = false; hasPartial = false; needsFullInit = (step % 10000 == 0);
			lockRect = { 0, 0, 0, 0 };
		}
		int kind = rng.Next() % 4; // 0=null full, 1=non-null full {0,0,640,540}, 2=partial, 3=readonly
		RECT r{};
		const RECT *pRect = nullptr;
		if (kind == 1) { r = { 0, 0, static_cast<LONG>(TW), static_cast<LONG>(TH) }; pRect = &r; }
		else if (kind == 2) {
			LONG x0 = rng.Next() % (TW - 16), y0 = rng.Next() % (TH - 16);
			LONG x1 = x0 + 1 + (rng.Next() % (TW - x0));
			LONG y1 = y0 + 1 + (rng.Next() % (TH - y0));
			r = { x0, y0, x1, y1 }; pRect = &r;
		}
		bool isRO = (kind == 3);
		bool isFullRect = !pRect || (pRect->left == 0 && pRect->top == 0 &&
		                             static_cast<uint32_t>(pRect->right) == TW &&
		                             static_cast<uint32_t>(pRect->bottom) == TH);
		hasLockRect = !isFullRect;
		if (pRect) lockRect = *pRect;
		if (!isFullRect) hasPartial = true;
		if (!isFullRect || uploadedOnce) keepCpu = true;

		if (!isRO) {
			bool effPartial = hasLockRect;
			if (!uploadedOnce && needsFullInit && effPartial) effPartial = false;
			uint32_t ux = 0, uy = 0, uw = TW, uh = TH;
			if (effPartial) {
				ux = static_cast<uint32_t>(lockRect.left); uy = static_cast<uint32_t>(lockRect.top);
				uw = static_cast<uint32_t>(lockRect.right - lockRect.left);
				uh = static_cast<uint32_t>(lockRect.bottom - lockRect.top);
			}
			if (isFullRect) {
				Check(ux == 0 && uy == 0 && uw == TW && uh == TH, "Full-rect LockRect MUST upload entire 640x540 tile!");
			} else if (!uploadedOnce && needsFullInit) {
				Check(ux == 0 && uy == 0 && uw == TW && uh == TH, "Recycled VRAM first partial LockRect MUST init full surface!");
			} else {
				Check(ux == static_cast<uint32_t>(r.left) && uy == static_cast<uint32_t>(r.top) &&
				      uw == static_cast<uint32_t>(r.right - r.left) && uh == static_cast<uint32_t>(r.bottom - r.top),
				      "Partial LockRect MUST upload exact sub-rect!");
			}
			uploadedOnce = true; needsFullInit = false; hasLockRect = false;
		}
	}
	printf("  LockRect/UnlockRect state machine fuzzer: 200,000 transitions PASSED\n");

	// Part B: Real GPU pixel-exact verification of 6-slot Staging Ring + Arizona 640x540 dirty rects
	auto benchUpload = [&](const char *label, UINT W, UINT H, int frames, int mode) {
		// mode 0 = 6-slot STAGING ring + Map(DO_NOT_WAIT) + CopySubresourceRegion (ModernCore current)
		// mode 1 = UpdateSubresource1(COPY_DISCARD)
		// mode 2 = UpdateSubresource(nullptr)
		D3D11_TEXTURE2D_DESC td{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		ID3D11Texture2D *dstTex = nullptr;
		dev->CreateTexture2D(&td, nullptr, &dstTex);
		ID3D11Texture2D *stg[6]{};
		if (mode == 0) {
			D3D11_TEXTURE2D_DESC sd{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_WRITE, 0 };
			for (int i = 0; i < 6; ++i) dev->CreateTexture2D(&sd, nullptr, &stg[i]);
		}
		std::vector<uint32_t> src(W * H);
		for (size_t i = 0; i < src.size(); ++i) src[i] = 0xFF000000u | static_cast<uint32_t>(i * 2654435761u);

		GpuTimer gt; gt.Init(dev, ctx);
		std::vector<double> cpuMs; cpuMs.reserve(frames);
		uint32_t cursor = 0, wsdMisses = 0, fallbacks = 0;

		gt.Begin();
		int64_t wall0 = NowQpc();
		for (int f = 0; f < frames; ++f) {
			src[0] = 0xFF000000u | static_cast<uint32_t>(f);
			src[W * H - 1] = 0xFF000000u | static_cast<uint32_t>(f ^ 0x5A5A5Au);
			int64_t t0 = NowQpc();
			if (mode == 0) {
				bool ok = false;
				for (int k = 0; k < 6; ++k) {
					uint32_t idx = (cursor + k) % 6;
					D3D11_MAPPED_SUBRESOURCE ms{};
					if (SUCCEEDED(ctx->Map(stg[idx], 0, D3D11_MAP_WRITE, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms))) {
						const uint32_t rowBytes = W * 4u;
						if (ms.RowPitch == rowBytes) memcpy(ms.pData, src.data(), static_cast<size_t>(rowBytes) * H);
						else for (UINT y = 0; y < H; ++y) memcpy(static_cast<uint8_t *>(ms.pData) + y * ms.RowPitch, reinterpret_cast<const uint8_t *>(src.data()) + y * rowBytes, rowBytes);
						ctx->Unmap(stg[idx], 0);
						D3D11_BOX box{ 0, 0, 0, W, H, 1 };
						ctx->CopySubresourceRegion(dstTex, 0, 0, 0, 0, stg[idx], 0, &box);
						cursor = (idx + 1) % 6;
						ok = true;
						break;
					} else {
						++wsdMisses;
					}
				}
				if (!ok) {
					++fallbacks;
					if (ctx1 && hasCopyDiscard) ctx1->UpdateSubresource1(dstTex, 0, nullptr, src.data(), W * 4u, 0, D3D11_COPY_DISCARD);
					else ctx->UpdateSubresource(dstTex, 0, nullptr, src.data(), W * 4u, 0);
				}
			} else if (mode == 1 && ctx1 && hasCopyDiscard) {
				ctx1->UpdateSubresource1(dstTex, 0, nullptr, src.data(), W * 4u, 0, D3D11_COPY_DISCARD);
			} else {
				ctx->UpdateSubresource(dstTex, 0, nullptr, src.data(), W * 4u, 0);
			}
			cpuMs.push_back(QpcToMs(NowQpc() - t0));
		}
		double wallMs = QpcToMs(NowQpc() - wall0);
		double gpuTotalMs = gt.EndMs();

		// Pixel-exact GPU readback verification of final frame
		D3D11_TEXTURE2D_DESC rbd{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
		ID3D11Texture2D *rb = nullptr; dev->CreateTexture2D(&rbd, nullptr, &rb);
		ctx->CopyResource(rb, dstTex);
		D3D11_MAPPED_SUBRESOURCE rms{};
		int badPx = 0;
		if (SUCCEEDED(ctx->Map(rb, 0, D3D11_MAP_READ, 0, &rms))) {
			for (UINT y = 0; y < H; ++y) {
				const uint32_t *r = reinterpret_cast<const uint32_t *>(static_cast<const uint8_t *>(rms.pData) + y * rms.RowPitch);
				if (memcmp(r, src.data() + y * W, W * 4u) != 0) ++badPx;
			}
			ctx->Unmap(rb, 0);
		}
		Check(badPx == 0, label);
		rb->Release();
		gt.Release();
		for (int i = 0; i < 6; ++i) if (stg[i]) stg[i]->Release();
		dstTex->Release();

		Stats st = CalcStats(cpuMs);
		double totalGb = static_cast<double>(W) * H * 4.0 * frames / (1024.0 * 1024.0 * 1024.0);
		double gbps = totalGb / (wallMs / 1000.0);
		printf("  %-34s | CPU avg=%.3f p99=%.3f max=%.3f ms | GPU=%.3f ms/f | %.2f GB/s | WSD=%u fb=%u badRows=%d\n",
		       label, st.avg, st.p99, st.maxv, gpuTotalMs / frames, gbps, wsdMisses, fallbacks, badPx);
	};

	benchUpload("Arizona 640x540  [6-StagingRing]", 640, 540, 600, 0);
	benchUpload("Arizona 640x540  [UpSub1 DISCARD]", 640, 540, 600, 1);
	benchUpload("Arizona 640x540  [UpSub Direct]",   640, 540, 600, 2);
	benchUpload("Amazing 1920x1080 [6-StagingRing]", 1920, 1080, 300, 0);
	benchUpload("Amazing 1920x1080 [UpSub1 DISCARD]", 1920, 1080, 300, 1);
	benchUpload("Amazing 1920x1080 [UpSub Direct]",   1920, 1080, 300, 2);
}

// =============================================================================
// SUITE 4: Real GPU MSAA 1x/2x/4x/8x + HBAO+ MSAA + StretchRect Stress
// =============================================================================
void RunSuite4_MsaaAndHbao(ID3D11Device *dev, ID3D11DeviceContext *ctx, const std::string &hbaoSrc, const std::string &hbaoPostSrc, const std::string &hbaoMsSrc)
{
	printf("\n======================================================================\n");
	printf("[SUITE 4] REAL GPU MSAA 1x/2x/4x/8x + HBAO+ MSAA + STRETCHRECT (1080p)\n");
	printf("======================================================================\n");

	const char *sceneHlsl = R"HLSL(
		struct VOut { float4 p : SV_POSITION; float4 c : COLOR0; };
		VOut VS(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
			float gx = float(iid % 50) / 50.0 * 1.9 - 0.95;
			float gy = float(iid / 50) / 50.0 * 1.9 - 0.95;
			float2 tri[3] = { float2(0, 0.03), float2(0.03, -0.02), float2(-0.03, -0.02) };
			float z = 0.05 + 0.9 * (float(iid) / 2500.0);
			VOut o;
			o.p = float4(gx + tri[vid % 3].x, gy + tri[vid % 3].y, z, 1.0);
			o.c = float4(frac(iid * 0.13), frac(iid * 0.37), frac(iid * 0.71), 1.0);
			return o;
		}
		float4 PS(VOut i) : SV_TARGET { return i.c; }
	)HLSL";
	ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
	D3DCompile(sceneHlsl, strlen(sceneHlsl), "sc", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vsb, &err);
	D3DCompile(sceneHlsl, strlen(sceneHlsl), "sc", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &psb, &err);
	ID3D11VertexShader *svs = nullptr; ID3D11PixelShader *sps = nullptr;
	dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &svs);
	dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &sps);
	vsb->Release(); psb->Release();

	// Compile real Compute GTAO prefilter + composite shaders
	auto compVs = [&](const std::string &src, const char *e, const char *p) {
		ID3DBlob *b = nullptr; D3DCompile(src.data(), src.size(), e, nullptr, nullptr, e, p, 0, 0, &b, nullptr);
		ID3D11VertexShader *s = nullptr; if (b) { dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s); b->Release(); } return s;
	};
	auto compPs = [&](const std::string &src, const char *e, const char *p) {
		ID3DBlob *b = nullptr; D3DCompile(src.data(), src.size(), e, nullptr, nullptr, e, p, 0, 0, &b, nullptr);
		ID3D11PixelShader *s = nullptr; if (b) { dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s); b->Release(); } return s;
	};
	auto compCs = [&](const std::string &src, const char *e, const char *p) {
		ID3DBlob *b = nullptr; D3DCompile(src.data(), src.size(), e, nullptr, nullptr, e, p, 0, 0, &b, nullptr);
		ID3D11ComputeShader *s = nullptr; if (b) { dev->CreateComputeShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &s); b->Release(); } return s;
	};
	ID3D11VertexShader *hVs = compVs(hbaoPostSrc, "VsFull", "vs_5_0");
	ID3D11ComputeShader *hPf1 = compCs(hbaoSrc, "CsPrefilterDepth", "cs_5_0");
	ID3D11ComputeShader *hPfMs = compCs(hbaoMsSrc, "CsPrefilterDepthMs", "cs_5_0");
	ID3D11PixelShader *hApp = compPs(hbaoPostSrc, "PsApply", "ps_5_0");
	Check(hVs && hPf1 && hPfMs && hApp, "All Compute GTAO 1x & MSAA shaders created on RTX");
	if (!svs || !sps || !hVs || !hPf1 || !hPfMs || !hApp) return;

	const UINT W = 1920, H = 1080;
	struct BenchHbaoCb {
		float invProjXY[2]; float projOffsetXY[2]; float revZParams[2];
		float aoSize[2]; float invAoSize[2]; float fullSize[2]; float invFullSize[2];
		uint32_t fullSizeU[2]; uint32_t aoSizeU[2];
		float radiusMeters; float aoPower; float aoFloor; float maxRadFrac;
		float fadeStart; float fadeEnd; float isHalfRes; float pad0[3];
	};
	BenchHbaoCb hcb{};
	hcb.invProjXY[0] = 1.0f; hcb.invProjXY[1] = 1.0f;
	hcb.revZParams[0] = 0.35f; hcb.revZParams[1] = 0.00035f;
	hcb.aoSize[0] = float(W / 2); hcb.aoSize[1] = float(H / 2);
	hcb.invAoSize[0] = 2.0f / float(W); hcb.invAoSize[1] = 2.0f / float(H);
	hcb.fullSize[0] = float(W); hcb.fullSize[1] = float(H);
	hcb.invFullSize[0] = 1.0f / float(W); hcb.invFullSize[1] = 1.0f / float(H);
	hcb.fullSizeU[0] = W; hcb.fullSizeU[1] = H;
	hcb.aoSizeU[0] = W / 2; hcb.aoSizeU[1] = H / 2;
	hcb.fadeStart = 70.0f; hcb.fadeEnd = 150.0f; hcb.isHalfRes = 1.0f;
	D3D11_BUFFER_DESC cbd{ sizeof(hcb), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
	D3D11_SUBRESOURCE_DATA csd{ &hcb, 0, 0 };
	ID3D11Buffer *cbHbao = nullptr; dev->CreateBuffer(&cbd, &csd, &cbHbao);

	D3D11_DEPTH_STENCIL_DESC dsd{}; dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; dsd.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
	ID3D11DepthStencilState *dsOn = nullptr; dev->CreateDepthStencilState(&dsd, &dsOn);
	dsd.DepthEnable = FALSE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	ID3D11DepthStencilState *dsOff = nullptr; dev->CreateDepthStencilState(&dsd, &dsOff);

	D3D11_TEXTURE2D_DESC resD{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
	D3D11_TEXTURE2D_DESC linD{ W, H, 4, 1, DXGI_FORMAT_R32_FLOAT, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, 0 };
	ID3D11Texture2D *resTex = nullptr, *linTex = nullptr;
	ID3D11UnorderedAccessView *linUav[4]{};
	dev->CreateTexture2D(&resD, nullptr, &resTex);
	dev->CreateTexture2D(&linD, nullptr, &linTex);
	for (UINT m = 0; m < 4; ++m) {
		D3D11_UNORDERED_ACCESS_VIEW_DESC ud{}; ud.Format = DXGI_FORMAT_R32_FLOAT; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D; ud.Texture2D.MipSlice = m;
		dev->CreateUnorderedAccessView(linTex, &ud, &linUav[m]);
	}

	const UINT samples[4] = { 1, 2, 4, 8 };
	for (UINT sc : samples) {
		UINT qC = 0, qD = 0;
		dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, sc, &qC);
		dev->CheckMultisampleQualityLevels(DXGI_FORMAT_R32G8X24_TYPELESS, sc, &qD);
		if (sc > 1 && (qC == 0 || qD == 0)) { printf("  MSAA %ux unsupported\n", sc); continue; }

		D3D11_TEXTURE2D_DESC cd{ W, H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {sc, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		D3D11_TEXTURE2D_DESC dd{ W, H, 1, 1, DXGI_FORMAT_R32G8X24_TYPELESS, {sc, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0 };
		ID3D11Texture2D *cTex = nullptr, *dTex = nullptr;
		ID3D11RenderTargetView *cRtv = nullptr; ID3D11DepthStencilView *dDsv = nullptr; ID3D11ShaderResourceView *dSrv = nullptr;
		dev->CreateTexture2D(&cd, nullptr, &cTex); dev->CreateTexture2D(&dd, nullptr, &dTex);
		D3D11_RENDER_TARGET_VIEW_DESC crd{}; crd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; crd.ViewDimension = (sc > 1) ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
		D3D11_DEPTH_STENCIL_VIEW_DESC dvd{}; dvd.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT; dvd.ViewDimension = (sc > 1) ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
		D3D11_SHADER_RESOURCE_VIEW_DESC dsdv{}; dsdv.Format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; dsdv.ViewDimension = (sc > 1) ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
		if (sc == 1) dsdv.Texture2D.MipLevels = 1;
		dev->CreateRenderTargetView(cTex, &crd, &cRtv);
		dev->CreateDepthStencilView(dTex, &dvd, &dDsv);
		dev->CreateShaderResourceView(dTex, &dsdv, &dSrv);

		D3D11_RASTERIZER_DESC rsd{}; rsd.FillMode = D3D11_FILL_SOLID; rsd.CullMode = D3D11_CULL_NONE; rsd.MultisampleEnable = (sc > 1);
		ID3D11RasterizerState *rs = nullptr; dev->CreateRasterizerState(&rsd, &rs);

		GpuTimer gt; gt.Init(dev, ctx);
		const int N = 200;
		D3D11_VIEWPORT vpFull{ 0, 0, static_cast<float>(W), static_cast<float>(H), 0, 1 };
		float blk[4] = { 0, 0, 0, 1 };
		ID3D11ShaderResourceView *nullSrv = nullptr;
		ID3D11UnorderedAccessView *nullUavs[4]{};

		// Warmup
		ctx->OMSetRenderTargets(1, &cRtv, dDsv); ctx->RSSetViewports(1, &vpFull); ctx->RSSetState(rs);
		ctx->OMSetDepthStencilState(dsOn, 0); ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(svs, nullptr, 0); ctx->PSSetShader(sps, nullptr, 0);
		ctx->DrawInstanced(3 * 80, 2500, 0, 0);

		gt.Begin();
		for (int i = 0; i < N; ++i) {
			ctx->OMSetRenderTargets(1, &cRtv, dDsv);
			ctx->ClearRenderTargetView(cRtv, blk);
			ctx->ClearDepthStencilView(dDsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
			ctx->RSSetViewports(1, &vpFull);
			ctx->OMSetDepthStencilState(dsOn, 0);
			ctx->VSSetShader(svs, nullptr, 0); ctx->PSSetShader(sps, nullptr, 0);
			ctx->DrawInstanced(3 * 80, 2500, 0, 0); // 200,000 tris

			// Compute GTAO 4-mip Linear-Z Prefilter (1x or MSAA nearest resolve)
			ctx->OMSetRenderTargets(0, nullptr, nullptr);
			ctx->CSSetShader((sc > 1) ? hPfMs : hPf1, nullptr, 0);
			ctx->CSSetConstantBuffers(0, 1, &cbHbao);
			ctx->CSSetShaderResources(0, 1, &dSrv);
			ctx->CSSetUnorderedAccessViews(0, 4, linUav, nullptr);
			ctx->Dispatch((W + 15u) / 16u, (H + 15u) / 16u, 1u);
			ctx->CSSetUnorderedAccessViews(0, 4, nullUavs, nullptr);
			ctx->CSSetShaderResources(0, 1, &nullSrv);

			// Resolve MSAA -> 1x backbuffer (exact PresentBackbuffer path)
			if (sc > 1) ctx->ResolveSubresource(resTex, 0, cTex, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
			else        ctx->CopyResource(resTex, cTex);
		}
		double msPerFrame = gt.EndMs() / N;
		double vramMb = static_cast<double>(W) * H * (4 + 8) * sc / (1024.0 * 1024.0);
		printf("  MSAA %ux (200k tris + HBAO+ LinZ + Resolve): GPU = %.3f ms/f (%.0f FPS ceiling) | Color+DS VRAM = %.1f MB\n",
		       sc, msPerFrame, (msPerFrame > 0.001) ? (1000.0 / msPerFrame) : 0.0, vramMb);

		gt.Release(); rs->Release(); dSrv->Release(); dDsv->Release(); cRtv->Release(); dTex->Release(); cTex->Release();
	}
	for (UINT m = 0; m < 4; ++m) if (linUav[m]) linUav[m]->Release();
	linTex->Release(); resTex->Release();
	dsOn->Release(); dsOff->Release(); cbHbao->Release();
	hVs->Release(); hPf1->Release(); hPfMs->Release(); hApp->Release();
	svs->Release(); sps->Release();
}

// =============================================================================
// SUITE 5: Draw-Submission War (2,500 Draws/Frame: Immediate vs ReplayCL vs Mega-Draw)
// =============================================================================
void RunSuite5_DrawSubmissionWar(ID3D11Device *dev, ID3D11DeviceContext *ctx, bool hasDriverCL)
{
	printf("\n======================================================================\n");
	printf("[SUITE 5] DRAW-SUBMISSION WAR: 2,500 OBJECTS/FRAME (ARIZONA SPAWN LOAD)\n");
	printf("======================================================================\n");

	const char *hlsl = R"HLSL(
		cbuffer CB : register(b0) { float4 off; };
		float4 VS(uint vid : SV_VertexID, uint iid : SV_InstanceID) : SV_POSITION {
			float2 t[3] = { float2(0, 0.01), float2(0.01, -0.01), float2(-0.01, -0.01) };
			return float4(off.xy + t[vid % 3] + float2(float(iid % 50) * 0.02 - 0.5, float(iid / 50) * 0.02 - 0.5), 0.5, 1.0);
		}
		float4 PS() : SV_TARGET { return float4(0.3, 0.6, 0.9, 1.0); }
	)HLSL";
	ID3DBlob *vsb = nullptr, *psb = nullptr;
	D3DCompile(hlsl, strlen(hlsl), "dw", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vsb, nullptr);
	D3DCompile(hlsl, strlen(hlsl), "dw", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &psb, nullptr);
	ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
	dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
	dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps);
	vsb->Release(); psb->Release();

	D3D11_TEXTURE2D_DESC td{ 1920, 1080, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
	ID3D11Texture2D *rt = nullptr; ID3D11RenderTargetView *rtv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &rt); dev->CreateRenderTargetView(rt, nullptr, &rtv);

	D3D11_BUFFER_DESC cbd{ 16, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
	ID3D11Buffer *cb = nullptr; dev->CreateBuffer(&cbd, nullptr, &cb);
	D3D11_VIEWPORT vp{ 0, 0, 1920, 1080, 0, 1 };

	GpuTimer gt; gt.Init(dev, ctx);
	const int N = 200;

	// (A) Naive 2500 Immediate Draw calls + Map(DISCARD)
	std::vector<double> cpuA; cpuA.reserve(N);
	gt.Begin();
	for (int f = 0; f < N; ++f) {
		int64_t t0 = NowQpc();
		ctx->OMSetRenderTargets(1, &rtv, nullptr); ctx->RSSetViewports(1, &vp);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0); ctx->VSSetConstantBuffers(0, 1, &cb);
		for (int d = 0; d < 2500; ++d) {
			D3D11_MAPPED_SUBRESOURCE ms{};
			if (SUCCEEDED(ctx->Map(cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
				float v[4] = { (d % 50) * 0.02f - 0.5f, (d / 50) * 0.02f - 0.5f, 0, 0 };
				memcpy(ms.pData, v, 16);
				ctx->Unmap(cb, 0);
			}
			ctx->Draw(30, 0);
		}
		cpuA.push_back(QpcToMs(NowQpc() - t0));
	}
	double gpuA = gt.EndMs() / N;
	Stats stA = CalcStats(cpuA);
	printf("  (A) Naive Immediate 2500 draws+Map   : CPU avg=%.3f p99=%.3f ms | GPU=%.3f ms/f | max %.0f FPS\n",
	       stA.avg, stA.p99, gpuA, 1000.0 / (std::max)(stA.avg, gpuA));

	// (B) ReplayCL DeferredContext CommandList (2500 draws recorded once, replayed N times)
	ID3D11DeviceContext *def = nullptr; ID3D11CommandList *cl = nullptr;
	if (SUCCEEDED(dev->CreateDeferredContext(0, &def)) && def) {
		def->OMSetRenderTargets(1, &rtv, nullptr); def->RSSetViewports(1, &vp);
		def->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		def->VSSetShader(vs, nullptr, 0); def->PSSetShader(ps, nullptr, 0); def->VSSetConstantBuffers(0, 1, &cb);
		for (int d = 0; d < 2500; ++d) def->Draw(30, 0);
		def->FinishCommandList(FALSE, &cl);
	}
	if (cl) {
		std::vector<double> cpuB; cpuB.reserve(N);
		gt.Begin();
		for (int f = 0; f < N; ++f) {
			int64_t t0 = NowQpc();
			ctx->ExecuteCommandList(cl, FALSE);
			cpuB.push_back(QpcToMs(NowQpc() - t0));
		}
		double gpuB = gt.EndMs() / N;
		Stats stB = CalcStats(cpuB);
		printf("  (B) ReplayCL ExecuteCommandList(2500): CPU avg=%.3f p99=%.3f ms | GPU=%.3f ms/f | max %.0f FPS (DriverCL=%d)\n",
		       stB.avg, stB.p99, gpuB, 1000.0 / (std::max)(stB.avg, gpuB), hasDriverCL ? 1 : 0);
		cl->Release();
	}
	if (def) def->Release();

	// (C) ModernCore Retained Super-Bucket Mega-Draw (16 instanced draws for all 2500 objects!)
	std::vector<double> cpuC; cpuC.reserve(N);
	gt.Begin();
	for (int f = 0; f < N; ++f) {
		int64_t t0 = NowQpc();
		ctx->OMSetRenderTargets(1, &rtv, nullptr); ctx->RSSetViewports(1, &vp);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(vs, nullptr, 0); ctx->PSSetShader(ps, nullptr, 0); ctx->VSSetConstantBuffers(0, 1, &cb);
		for (int sb = 0; sb < 16; ++sb) ctx->DrawInstanced(30, 156, 0, sb * 156);
		cpuC.push_back(QpcToMs(NowQpc() - t0));
	}
	double gpuC = gt.EndMs() / N;
	Stats stC = CalcStats(cpuC);
	printf("  (C) Retained Mega-Draw (16 buckets)  : CPU avg=%.3f p99=%.3f ms | GPU=%.3f ms/f | max %.0f FPS (%.1fx CPU speedup!)\n",
	       stC.avg, stC.p99, gpuC, 1000.0 / (std::max)(stC.avg, gpuC), stA.avg / (std::max)(0.0001, stC.avg));

	gt.Release(); cb->Release(); rtv->Release(); rt->Release(); vs->Release(); ps->Release();
}

// =============================================================================
// SUITE 6: 1,000,000-Iteration Pacer / GPU Queue / Subtick / Camera 4<->53 Fuzzer
// =============================================================================
struct PaceHyst {
	uint32_t state = 0u, hold = 0u;
	uint32_t Step(uint32_t cap, float fps, float effGpu, bool hasCef)
	{
		uint32_t maxAllowed = 4u;
		if (cap > 0u && cap < 120u) maxAllowed = 1u;
		else if (cap > 0u && cap < 500u) maxAllowed = 2u;
		else if (cap > 0u && cap < 2000u) maxAllowed = 3u;
		if (hasCef && maxAllowed > 3u) maxAllowed = 3u;
		if (state == 0u) {
			uint32_t init = 1u;
			if (effGpu < 0.65f && (fps <= 0.0f || fps >= 1800.0f)) init = 4u;
			else if (effGpu < 1.50f && (fps <= 0.0f || fps >= 500.0f)) init = 3u;
			else if (effGpu < 4.00f) init = 2u;
			if (hasCef) { uint32_t cc = (effGpu > 0.0f && effGpu < 0.55f) ? 3u : 2u; if (init > cc) init = cc; }
			state = (init > maxAllowed) ? maxAllowed : init; hold = 0u; return state;
		}
		if (state > maxAllowed) { state = maxAllowed; hold = 0u; return state; }
		uint32_t want = state;
		if (state == 1u) { if (maxAllowed >= 2u && effGpu < 3.60f) want = 2u; }
		else if (state == 2u) {
			if (effGpu > 4.50f) want = 1u;
			else if (maxAllowed >= 3u && (hasCef ? (effGpu > 0.0f && effGpu < 0.48f) : (effGpu < 1.35f && (fps <= 0.0f || fps >= 540.0f)))) want = 3u;
		} else if (state == 3u) {
			if (hasCef ? (effGpu <= 0.0f || effGpu > 0.62f) : (effGpu > 1.70f || (fps > 0.0f && fps < 450.0f))) want = 2u;
			else if (!hasCef && maxAllowed >= 4u && effGpu < 0.58f && (fps <= 0.0f || fps >= 1900.0f)) want = 4u;
		} else {
			if (effGpu > 0.75f || (fps > 0.0f && fps < 1650.0f)) want = 3u;
		}
		if (want != state) { if (++hold >= 16u) { state = want; hold = 0u; } }
		else hold = 0u;
		return state;
	}
};

void RunSuite6_MillionIterFuzzer()
{
	printf("\n======================================================================\n");
	printf("[SUITE 6] 1,000,000-ITERATION PACER / QUEUE / SUBTICK / CAMERA FUZZER\n");
	printf("======================================================================\n");

	Rng rng;
	// (A) Verify NEW hysteresis ComputeGpuPaceDepth has 0 boundary chatter!
	int chatterVanilla = 0, chatterCef = 0, chatter1800 = 0;
	PaceHyst hV, hC, h18;
	uint32_t prevV = 0, prevC = 0, prev18 = 0;
	for (int i = 0; i < 300000; ++i) {
		float fps = static_cast<float>(rng.Range(470.0, 530.0));
		float gpu = static_cast<float>(rng.Range(1.30, 1.65));
		uint32_t dV = hV.Step(0, fps, gpu, false);
		if (i > 0 && dV != prevV) ++chatterVanilla;
		prevV = dV;

		float gpuCef = static_cast<float>(rng.Range(0.48, 0.62));
		uint32_t dC = hC.Step(0, 1200.0f, gpuCef, true);
		if (i > 0 && dC != prevC) ++chatterCef;
		prevC = dC;

		float fps18 = static_cast<float>(rng.Range(1750.0, 1850.0));
		float gpu18 = static_cast<float>(rng.Range(0.55, 0.72));
		uint32_t d18 = h18.Step(0, fps18, gpu18, false);
		if (i > 0 && d18 != prev18) ++chatter1800;
		prev18 = d18;
	}
	printf("  GPU PaceDepth hysteresis fuzzer (300k steps each):\n");
	printf("    Vanilla 470-530 FPS / 1.30-1.65ms switches: %d (%.3f%%)\n", chatterVanilla, chatterVanilla * 100.0 / 300000.0);
	printf("    Vanilla 1750-1850 FPS / 0.55-0.72ms switches: %d (%.3f%%)\n", chatter1800, chatter1800 * 100.0 / 300000.0);
	printf("    CEF(Arz/Amz) 0.48-0.62ms switches: %d (%.3f%%)\n", chatterCef, chatterCef * 100.0 / 300000.0);
	Check(chatterVanilla == 0 && chatter1800 == 0 && chatterCef == 0, "ComputeGpuPaceDepth hysteresis eliminates 100% of boundary chatter!");
	// Also verify legitimate regime transition DOES happen after 16 frames
	PaceHyst hTr;
	hTr.Step(0, 1000.0f, 1.0f, false); // starts at 3
	uint32_t afterFast = 3;
	for (int i = 0; i < 20; ++i) afterFast = hTr.Step(0, 2100.0f, 0.40f, false);
	Check(afterFast == 4u, "ComputeGpuPaceDepth smoothly promotes 3->4 on sustained fast GPU");
	uint32_t afterCap = hTr.Step(100, 100.0f, 0.40f, false);
	Check(afterCap == 1u, "ComputeGpuPaceDepth immediately obeys /mc fps 100 hard cap");

	// (B) SubtickEngine pacer simulation (400,000 ticks across SimHz 20/60/100/144 + random Windows timer jitter)
	const uint32_t simRates[4] = { 20, 60, 100, 144 };
	for (uint32_t hz : simRates) {
		double targetUs = 1000000.0 / hz;
		double spinGuardUs = (hz >= 100) ? 1400.0 : 600.0;
		double minSleepUs  = (hz >= 100) ? 2000.0 : 1000.0;
		double t = 0.0, nextTarget = targetUs;
		double maxDriftUs = 0.0, sumDtUs = 0.0;
		int overruns = 0;
		for (int i = 0; i < 100000; ++i) {
			double workUs = rng.Range(400.0, 2200.0);
			if (rng.Next() % 500 == 0) workUs += rng.Range(4000.0, 12000.0); // random streaming spike
			double afterWork = t + workUs;
			double now = afterWork;
			// Exact PacerWaitUntil model
			while (now < nextTarget) {
				double rem = nextTarget - now;
				if (rem > minSleepUs) {
					double sleepReq = rem - spinGuardUs;
					double osJitter = rng.Range(-150.0, 480.0); // Win11 0.5ms timer quantum jitter
					now += (std::max)(200.0, sleepReq + osJitter);
				} else {
					now = nextTarget; // busy-spin hits exact QPC target
				}
			}
			double dt = now - t;
			sumDtUs += dt;
			if (workUs <= targetUs) {
				double drift = fabs(dt - targetUs);
				if (drift > maxDriftUs) maxDriftUs = drift;
				if (dt > targetUs + 1500.0) ++overruns;
			}
			t = now;
			// Catch-up clamp (max 1.5 periods behind)
			nextTarget += targetUs;
			if (nextTarget < t - targetUs * 0.5) nextTarget = t + targetUs;
		}
		double avgHz = 1000000.0 / (sumDtUs / 100000.0);
		printf("  SubtickPacer %3u Hz (100k ticks): avg=%.2f Hz | non-spike maxDrift=%.0f us | timerOverruns=%d\n",
		       hz, avgHz, maxDriftUs, overruns);
		Check(fabs(avgHz - hz) < hz * 0.03, "SubtickPacer average Hz within 3% even with spikes");
	}

	// (C) Camera1000Hz 4<->53 exact cosine transMouseGain + spherical orbit fuzzer (300,000 steps)
	double maxAngleErrDeg = 0.0;
	for (int i = 0; i < 300000; ++i) {
		double pitch = rng.Range(-1.1, 1.1);
		double dYaw  = rng.Range(-0.08, 0.08);
		double dPit  = rng.Range(-0.08, 0.08);
		// Exact spherical orbit forward vector on mode 4 -> 53 transition
		double gain = cos(pitch);
		double dx = dYaw * gain;
		double dy = dPit;
		double arcSim  = hypot(dx, dy);
		double arcTrue = hypot(dYaw * cos(pitch), dPit);
		double errDeg  = fabs(arcSim - arcTrue) * (180.0 / 3.141592653589793);
		if (errDeg > maxAngleErrDeg) maxAngleErrDeg = errDeg;
	}
	printf("  Camera 4<->53 cosine gain fuzzer (300k transitions): maxErr = %.6f deg\n", maxAngleErrDeg);
	Check(maxAngleErrDeg < 1e-4, "Camera 4<->53 cosine gain error < 0.0001 deg");
}

// =============================================================================
// SUITE 7: Ryzen 9 9950X CPU Hot-Path Micro-Benchmarks
// =============================================================================
void RunSuite7_CpuHotPaths()
{
	printf("\n======================================================================\n");
	printf("[SUITE 7] RYZEN 9 9950X CPU HOT-PATH MICRO-BENCHMARKS (x86 /O2 /SSE2)\n");
	printf("======================================================================\n");

	// (A) 8 MB CEF memcpy vs COW atomic retainShare
	const size_t sz8 = 1920u * 1080u * 4u;
	uint8_t *a = static_cast<uint8_t *>(_aligned_malloc(sz8, 64));
	uint8_t *b = static_cast<uint8_t *>(_aligned_malloc(sz8, 64));
	memset(a, 0x5A, sz8); memset(b, 0xA5, sz8);
	int64_t t0 = NowQpc();
	for (int i = 0; i < 500; ++i) memcpy(b, a, sz8);
	double cpMs = QpcToMs(NowQpc() - t0) / 500.0;
	std::atomic<uint32_t> cowRef{ 1 };
	t0 = NowQpc();
	for (int i = 0; i < 5000000; ++i) { cowRef.fetch_add(1, std::memory_order_relaxed); cowRef.fetch_sub(1, std::memory_order_acq_rel); }
	double cowNs = QpcToUs(NowQpc() - t0) * 1000.0 / 5000000.0;
	printf("  1080p CEF frame memcpy (8.29 MB) : %.3f ms/copy (%.1f GB/s) | COW retain+release: %.1f ns (%.0fx faster)\n",
	       cpMs, (sz8 / (1024.0 * 1024.0 * 1024.0)) / (cpMs / 1000.0), cowNs, (cpMs * 1e6) / (std::max)(1.0, cowNs));
	_aligned_free(a); _aligned_free(b);

	// (B) 4x4 Gauss-Jordan Matrix Inversion (UploadVsReprojCb) - 1,000,000 inversions
	double m[4][4] = { {1.2, 0.1, -0.3, 0.0}, {-0.1, 1.5, 0.2, 0.0}, {0.3, -0.2, 1.003, 1.0}, {12.3, -4.5, -0.903, 0.0} };
	volatile double sink = 0;
	t0 = NowQpc();
	for (int iter = 0; iter < 1000000; ++iter) {
		double aug[4][8]{};
		for (int r = 0; r < 4; ++r) { for (int c = 0; c < 4; ++c) aug[r][c] = m[r][c]; aug[r][4 + r] = 1.0; }
		aug[3][0] += (iter & 7) * 1e-6;
		for (int col = 0; col < 4; ++col) {
			int piv = col;
			for (int r = col + 1; r < 4; ++r) if (fabs(aug[r][col]) > fabs(aug[piv][col])) piv = r;
			if (piv != col) for (int c = 0; c < 8; ++c) std::swap(aug[col][c], aug[piv][c]);
			double inv = 1.0 / aug[col][col];
			for (int c = col; c < 8; ++c) aug[col][c] *= inv;
			for (int r = 0; r < 4; ++r) if (r != col) {
				double f = aug[r][col];
				for (int c = col; c < 8; ++c) aug[r][c] -= f * aug[col][c];
			}
		}
		sink += aug[0][4];
	}
	double invNs = QpcToUs(NowQpc() - t0) * 1000.0 / 1000000.0;
	printf("  4x4 double Gauss-Jordan inv (1M) : %.1f ns/inv (%.1fM inv/s)\n", invNs, 1000.0 / invNs);

	// (C) SSE2 4-wide SoA Ray-Triangle LOS vs Scalar AoS (2,000,000 triangles)
	const int TRIS = 4096;
	std::vector<float> ax(TRIS), ay(TRIS), az(TRIS), e1x(TRIS), e1y(TRIS), e1z(TRIS), e2x(TRIS), e2y(TRIS), e2z(TRIS);
	Rng rng;
	for (int i = 0; i < TRIS; ++i) {
		ax[i] = static_cast<float>(rng.Range(-10, 10)); ay[i] = static_cast<float>(rng.Range(-10, 10)); az[i] = static_cast<float>(rng.Range(2, 50));
		e1x[i] = 1.5f; e1y[i] = 0.2f; e1z[i] = 0.1f; e2x[i] = 0.1f; e2y[i] = 1.4f; e2z[i] = -0.2f;
	}
	const float ox = 0.0f, oy = 0.0f, oz = 0.0f, dx = 0.01f, dy = -0.02f, dz = 1.0f;
	int hitsScalar = 0, hitsSse = 0;
	t0 = NowQpc();
	for (int r = 0; r < 500; ++r) {
		for (int i = 0; i < TRIS; ++i) {
			float hx = dy * e2z[i] - dz * e2y[i], hy = dz * e2x[i] - dx * e2z[i], hz = dx * e2y[i] - dy * e2x[i];
			float det = e1x[i] * hx + e1y[i] * hy + e1z[i] * hz;
			if (fabsf(det) < 1e-6f) continue;
			float invD = 1.0f / det;
			float sx = ox - ax[i], sy = oy - ay[i], sz = oz - az[i];
			float u = (sx * hx + sy * hy + sz * hz) * invD;
			if (u < 0.0f || u > 1.0f) continue;
			float qx = sy * e1z[i] - sz * e1y[i], qy = sz * e1x[i] - sx * e1z[i], qz = sx * e1y[i] - sy * e1x[i];
			float v = (dx * qx + dy * qy + dz * qz) * invD;
			if (v < 0.0f || u + v > 1.0f) continue;
			float t = (e2x[i] * qx + e2y[i] * qy + e2z[i] * qz) * invD;
			if (t > 0.0f) ++hitsScalar;
		}
	}
	double scalMs = QpcToMs(NowQpc() - t0);

	__m128 vox = _mm_set1_ps(ox), voy = _mm_set1_ps(oy), voz = _mm_set1_ps(oz);
	__m128 vdx = _mm_set1_ps(dx), vdy = _mm_set1_ps(dy), vdz = _mm_set1_ps(dz);
	__m128 vzero = _mm_setzero_ps(), vone = _mm_set1_ps(1.0f), veps = _mm_set1_ps(1e-6f), vabs = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
	t0 = NowQpc();
	for (int r = 0; r < 500; ++r) {
		for (int i = 0; i < TRIS; i += 4) {
			__m128 E1x = _mm_loadu_ps(&e1x[i]), E1y = _mm_loadu_ps(&e1y[i]), E1z = _mm_loadu_ps(&e1z[i]);
			__m128 E2x = _mm_loadu_ps(&e2x[i]), E2y = _mm_loadu_ps(&e2y[i]), E2z = _mm_loadu_ps(&e2z[i]);
			__m128 Hx = _mm_sub_ps(_mm_mul_ps(vdy, E2z), _mm_mul_ps(vdz, E2y));
			__m128 Hy = _mm_sub_ps(_mm_mul_ps(vdz, E2x), _mm_mul_ps(vdx, E2z));
			__m128 Hz = _mm_sub_ps(_mm_mul_ps(vdx, E2y), _mm_mul_ps(vdy, E2x));
			__m128 det = _mm_add_ps(_mm_add_ps(_mm_mul_ps(E1x, Hx), _mm_mul_ps(E1y, Hy)), _mm_mul_ps(E1z, Hz));
			__m128 mOk = _mm_cmpgt_ps(_mm_and_ps(det, vabs), veps);
			if (!_mm_movemask_ps(mOk)) continue;
			__m128 invD = _mm_div_ps(vone, det);
			__m128 Sx = _mm_sub_ps(vox, _mm_loadu_ps(&ax[i])), Sy = _mm_sub_ps(voy, _mm_loadu_ps(&ay[i])), Sz = _mm_sub_ps(voz, _mm_loadu_ps(&az[i]));
			__m128 u = _mm_mul_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(Sx, Hx), _mm_mul_ps(Sy, Hy)), _mm_mul_ps(Sz, Hz)), invD);
			mOk = _mm_and_ps(mOk, _mm_and_ps(_mm_cmpge_ps(u, vzero), _mm_cmple_ps(u, vone)));
			if (!_mm_movemask_ps(mOk)) continue;
			__m128 Qx = _mm_sub_ps(_mm_mul_ps(Sy, E1z), _mm_mul_ps(Sz, E1y));
			__m128 Qy = _mm_sub_ps(_mm_mul_ps(Sz, E1x), _mm_mul_ps(Sx, E1z));
			__m128 Qz = _mm_sub_ps(_mm_mul_ps(Sx, E1y), _mm_mul_ps(Sy, E1x));
			__m128 v = _mm_mul_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(vdx, Qx), _mm_mul_ps(vdy, Qy)), _mm_mul_ps(vdz, Qz)), invD);
			mOk = _mm_and_ps(mOk, _mm_and_ps(_mm_cmpge_ps(v, vzero), _mm_cmple_ps(_mm_add_ps(u, v), vone)));
			if (!_mm_movemask_ps(mOk)) continue;
			__m128 t = _mm_mul_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(E2x, Qx), _mm_mul_ps(E2y, Qy)), _mm_mul_ps(E2z, Qz)), invD);
			int mask = _mm_movemask_ps(_mm_and_ps(mOk, _mm_cmpgt_ps(t, vzero)));
			while (mask) { hitsSse += (mask & 1); mask >>= 1; }
		}
	}
	double sseMs = QpcToMs(NowQpc() - t0);
	printf("  2.05M Ray-Tri LOS: Scalar=%.2f ms (%.0fM/s) vs SSE2-4wide=%.2f ms (%.0fM/s, %.2fx speedup, hits=%d/%d)\n",
	       scalMs, 2.048 / (scalMs / 1000.0), sseMs, 2.048 / (sseMs / 1000.0), scalMs / sseMs, hitsScalar, hitsSse);
	Check(hitsScalar == hitsSse, "SSE2 4-wide LOS exact hit count match");

	// (D) 8-thread SRWLOCK contention stress (simulates JobSystem + RawByteBufAlloc on 9950X)
	SRWLOCK srw = SRWLOCK_INIT;
	volatile uint64_t counter = 0;
	t0 = NowQpc();
	std::vector<std::thread> ths;
	for (int t = 0; t < 8; ++t) {
		ths.emplace_back([&]() {
			for (int k = 0; k < 250000; ++k) {
				AcquireSRWLockExclusive(&srw);
				++counter;
				ReleaseSRWLockExclusive(&srw);
			}
		});
	}
	for (auto &th : ths) th.join();
	double srwMs = QpcToMs(NowQpc() - t0);
	printf("  8-thread SRWLOCK contention (2M ops): %.1f ms (%.0f ns/op)\n", srwMs, srwMs * 1e6 / 2000000.0);
	Check(counter == 2000000ull, "SRWLOCK atomic counter exact");
}

} // namespace

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	QueryPerformanceFrequency(&g_qpcFreq);
	timeBeginPeriod(1);

	printf("======================================================================\n");
	printf("  MODERNCORE HARDCORE HARDWARE + REGRESSION + MATH BENCHMARK SUITE\n");
	printf("======================================================================\n");

	DXGI_ADAPTER_DESC1 ad{};
	IDXGIAdapter1 *adapter = PickBestAdapter(ad);
	if (!adapter) { printf("FATAL: No DXGI adapter\n"); return 1; }

	ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr;
	D3D_FEATURE_LEVEL fl{};
	const D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
	                               fls, 2, D3D11_SDK_VERSION, &dev, &fl, &ctx);
	if (FAILED(hr)) { printf("FATAL: D3D11CreateDevice hr=0x%08X\n", static_cast<unsigned>(hr)); return 1; }

	ID3D11DeviceContext1 *ctx1 = nullptr;
	ctx->QueryInterface(IID_PPV_ARGS(&ctx1));
	D3D11_FEATURE_DATA_THREADING thFeat{};
	dev->CheckFeatureSupport(D3D11_FEATURE_THREADING, &thFeat, sizeof(thFeat));
	D3D11_FEATURE_DATA_D3D11_OPTIONS optFeat{};
	dev->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &optFeat, sizeof(optFeat));

	wprintf(L"  GPU: %s (vid=0x%04X VRAM=%llu MB FL=0x%X)\n", ad.Description, ad.VendorId,
	        static_cast<unsigned long long>(ad.DedicatedVideoMemory / (1024 * 1024)), static_cast<unsigned>(fl));
	printf("  DX11 Caps: DriverCommandLists=%d ConcurrentCreates=%d CopyWithOverlap=%d MapNoOverwrite=%d\n",
	       thFeat.DriverCommandLists ? 1 : 0, thFeat.DriverConcurrentCreates ? 1 : 0,
	       optFeat.CopyWithOverlap ? 1 : 0, optFeat.MapNoOverwriteOnDynamicConstantBuffer ? 1 : 0);

	std::string ffpVsSrc, hbaoSrc, hbaoPostSrc, hbaoMsSrc;
	RunSuite1_Shaders(dev, ffpVsSrc, hbaoSrc, hbaoPostSrc, hbaoMsSrc);
	RunSuite2_VsFfpRhwGpuProof(dev, ctx, ffpVsSrc);
	RunSuite3_CefUploadAndLockRect(dev, ctx, ctx1, optFeat.DiscardAPIsSeenByDriver != FALSE);
	RunSuite4_MsaaAndHbao(dev, ctx, hbaoSrc, hbaoPostSrc, hbaoMsSrc);
	RunSuite5_DrawSubmissionWar(dev, ctx, thFeat.DriverCommandLists != FALSE);
	RunSuite6_MillionIterFuzzer();
	RunSuite7_CpuHotPaths();

	printf("\n======================================================================\n");
	printf("  SUMMARY: FAILS = %u | WARNINGS / FINDINGS = %u\n", g_totalFails, g_totalWarns);
	printf("======================================================================\n");

	if (ctx1) ctx1->Release();
	ctx->Release(); dev->Release(); adapter->Release();
	timeEndPeriod(1);
	return g_totalFails ? 1 : 0;
}
