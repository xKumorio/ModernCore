// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Regression test: compiles & reflects all 62 ModernCore HLSL shaders (register & CB size contracts)
// and verifies real D3D9 SM 2.0/3.0 -> D3D11 shader transpilation on D3D11 WARP.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")

#include "core/config.h"
#include "core/log.h"
#include "gfx/d3d11_cmd_stream.h"
#include "gfx/d3d11_shaders.h"
#include "gfx/retained_gpu.h"

namespace mc {

Config g_cfg{};
std::string g_fixtureDir;
const char *PluginDir() { return g_fixtureDir.c_str(); }
const wchar_t *PluginDirW()
{
	static std::wstring w;
	w.clear();
	if (!g_fixtureDir.empty()) {
		const int n = MultiByteToWideChar(CP_UTF8, 0, g_fixtureDir.c_str(), -1, nullptr, 0);
		if (n > 1) {
			w.resize(static_cast<size_t>(n - 1));
			MultiByteToWideChar(CP_UTF8, 0, g_fixtureDir.c_str(), -1, w.data(), n);
		}
	}
	return w.c_str();
}
std::atomic<uint32_t> g_compiles{0};
HANDLE g_alphaStarted = nullptr;
bool g_alphaStartedDuringBase = false;
void LogInfo(const char *, ...) {}
void LogWarn(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "  [LogWarn] ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
}
void LogError(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(stderr, "  [LogError] ");
	vfprintf(stderr, fmt, ap);
	fprintf(stderr, "\n");
	va_end(ap);
}

bool SafeReadBytes(const void *src, void *dst, size_t size)
{
	if (!src) return false;
	memcpy(dst, src, size);
	return true;
}

namespace gfx {

bool CompileHlsl(const char *src, size_t len, const char *entry, const char *profile,
                 std::vector<uint8_t> &outDxbc, bool silent)
{
	++g_compiles;
	if (g_alphaStarted && std::strcmp(profile, "ps_5_0") == 0) {
		const std::string_view hlsl(src, len);
		if (hlsl.find("uint _a = ") != hlsl.npos)
			SetEvent(g_alphaStarted);
		else
			g_alphaStartedDuringBase = WaitForSingleObject(g_alphaStarted, 2000u) == WAIT_OBJECT_0;
	}
	ID3DBlob *code = nullptr, *err = nullptr;
	const HRESULT hr = D3DCompile(src, len, entry, nullptr, nullptr, entry, profile,
	                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
	if (FAILED(hr) || !code) {
		if (!silent && err) {
			fprintf(stderr, "  [CompileHlsl FAIL %s/%s] %.*s\n", entry, profile,
			        static_cast<int>(err->GetBufferSize()), static_cast<const char *>(err->GetBufferPointer()));
		}
		if (code) code->Release();
		if (err) err->Release();
		return false;
	}
	const auto *p = static_cast<const uint8_t *>(code->GetBufferPointer());
	outDxbc.assign(p, p + code->GetBufferSize());
	code->Release();
	if (err) err->Release();
	return true;
}

bool CompileHlslWithOptions(const char *src, size_t len, const char *entry, const char *profile,
                            std::vector<uint8_t> &outDxbc, bool silent, UINT, bool)
{
	return CompileHlsl(src, len, entry, profile, outDxbc, silent);
}

} // namespace gfx
} // namespace mc

// Include the REAL D3D9->D3D11 shader transpiler directly into the test binary.
#include "../src/gfx/d3d11_shader_transpile.cpp"
#include "../src/gfx/d3d11_shader_prewarm.cpp"

namespace {

int g_fails = 0;

void Check(bool cond, const char *fmt, ...)
{
	if (!cond) {
		++g_fails;
		va_list ap;
		va_start(ap, fmt);
		fprintf(stderr, "[FAIL] ");
		vfprintf(stderr, fmt, ap);
		fprintf(stderr, "\n");
		va_end(ap);
	}
}

std::string ReadWholeFile(const char *path)
{
	std::ifstream f(path, std::ios::binary);
	if (!f) return {};
	std::ostringstream ss;
	ss << f.rdbuf();
	return ss.str();
}

std::string ExtractRaw(const std::string &src, const char *marker, const char *delim)
{
	const size_t p = src.find(marker);
	if (p == std::string::npos) return {};
	const std::string open = std::string("R\"") + delim + "(";
	const std::string close = std::string(")") + delim + "\"";
	size_t s = src.find(open, p);
	if (s == std::string::npos) return {};
	s += open.size();
	const size_t e = src.find(close, s);
	if (e == std::string::npos) return {};
	return src.substr(s, e - s);
}

struct BindingExpect {
	const char *name;
	UINT        slot;
	UINT        cbSize; // 0 if not a cbuffer or don't check exact size
};

void VerifyShaderReflection(const char *entry, const char *profile, const std::string &src,
                            const std::vector<BindingExpect> &expects)
{
	std::vector<uint8_t> dxbc;
	if (!mc::gfx::CompileHlsl(src.data(), src.size(), entry, profile, dxbc, false)) {
		Check(false, "%s (%s): D3DCompile failed", entry, profile);
		return;
	}

	ID3D11ShaderReflection *refl = nullptr;
	const HRESULT hr = D3DReflect(dxbc.data(), dxbc.size(), IID_ID3D11ShaderReflection,
	                              reinterpret_cast<void **>(&refl));
	if (FAILED(hr) || !refl) {
		Check(false, "%s (%s): D3DReflect failed (hr=0x%08X)", entry, profile, static_cast<unsigned>(hr));
		return;
	}

	D3D11_SHADER_DESC sd{};
	refl->GetDesc(&sd);

	for (UINT i = 0; i < sd.BoundResources; ++i) {
		D3D11_SHADER_INPUT_BIND_DESC bd{};
		if (FAILED(refl->GetResourceBindingDesc(i, &bd))) continue;
		for (const auto &exp : expects) {
			if (strcmp(bd.Name, exp.name) == 0) {
				Check(bd.BindPoint == exp.slot,
				      "%s (%s): resource '%s' bound at slot %u, expected %u (REGISTER DRIFT!)",
				      entry, profile, bd.Name, bd.BindPoint, exp.slot);
				if (exp.cbSize != 0u && bd.Type == D3D_SIT_CBUFFER) {
					ID3D11ShaderReflectionConstantBuffer *cb = refl->GetConstantBufferByName(bd.Name);
					D3D11_SHADER_BUFFER_DESC cbd{};
					if (cb && SUCCEEDED(cb->GetDesc(&cbd))) {
						Check(cbd.Size == exp.cbSize,
						      "%s (%s): cbuffer '%s' size=%u bytes, expected C++ sizeof=%u bytes",
						      entry, profile, bd.Name, cbd.Size, exp.cbSize);
					}
				}
			}
		}
	}
	refl->Release();
}

void TestAllBuiltinShaders()
{
	const std::string ffpFile  = ReadWholeFile("src\\gfx\\d3d11_shaders.cpp");
	const std::string retFile  = ReadWholeFile("src\\gfx\\retained_shaders.cpp");
	const std::string hbaoFile = ReadWholeFile("src\\gfx\\hbao_pass.cpp");
	const std::string wtFile   = ReadWholeFile("src\\gfx\\world_text_gpu.cpp");
	const std::string ovFile   = ReadWholeFile("src\\ui\\overlay_renderer.cpp");

	const std::string ffpVs  = ExtractRaw(ffpFile,  "kFfpVsHlsl",          "HLSL");
	const std::string ffpPs  = ExtractRaw(ffpFile,  "kFfpPsHlsl",          "HLSL");
	const std::string ret1A  = ExtractRaw(retFile,  "kRetainedHlslPart1A", "HLSL");
	const std::string ret1B  = ExtractRaw(retFile,  "kRetainedHlslPart1B", "HLSL");
	const std::string ret2   = ExtractRaw(retFile,  "kRetainedHlslPart2",  "HLSL");
	const std::string retAll = ret1A + "\n" + ret1B + "\n" + ret2;
	const std::string hbao     = ExtractRaw(hbaoFile, "kHbaoHlsl",           "HLSL");
	const std::string hbaoPost = ExtractRaw(hbaoFile, "kHbaoPostHlsl",       "HLSL");
	const std::string hbaoMs   = ExtractRaw(hbaoFile, "kHbaoMsHlsl",         "HLSL");
	const std::string wtSrc    = ExtractRaw(wtFile,   "kWorldTextShaderSrc", "");
	const std::string ovSrc    = ExtractRaw(ovFile,   "kUiSdfShaderSrc",     "");

	Check(!ffpVs.empty() && !ffpPs.empty(), "Extract FFP HLSL");
	Check(!ret1A.empty() && !ret1B.empty() && !ret2.empty(), "Extract Retained HLSL");
	Check(!hbao.empty() && !hbaoPost.empty() && !hbaoMs.empty(), "Extract HBAO HLSL");
	Check(!wtSrc.empty() && !ovSrc.empty(), "Extract WorldText/Overlay HLSL");
	if (g_fails > 0) return;

	const std::vector<BindingExpect> kFfpVsExpect = {
		{ "FfpVsFrameCB",    0u, static_cast<UINT>(sizeof(mc::gfx::FfpVsFrameCB)) },
		{ "FfpVsDrawCB",     1u, static_cast<UINT>(sizeof(mc::gfx::FfpVsDrawCB)) },
		{ "FfpVsTexCB",      2u, 256u },
		{ "D3D9VsReproj",    3u, 80u },
		{ "World2DAnchorCB", 4u, 8192u },
		{ "g_passMotions",   7u, 0u },
	};
	const std::vector<BindingExpect> kFfpPsExpect = {
		{ "FfpPsCB", 0u, 112u },
		{ "PsCfCB",  2u, 16u },
		{ "g_tex0",  0u, 0u },
		{ "g_tex1",  1u, 0u },
		{ "g_tex2",  2u, 0u },
		{ "g_tex3",  3u, 0u },
		{ "g_smp0",  0u, 0u },
		{ "g_smp1",  1u, 0u },
		{ "g_smp2",  2u, 0u },
		{ "g_smp3",  3u, 0u },
	};
	const std::vector<BindingExpect> kRetExpect = {
		{ "RetainedFrameCB", 0u, 368u },
		{ "RetainedCsCB",    1u, 48u },
		{ "WorldLightCB",    5u, 10256u },
		{ "g_hiZDst0",       0u, 0u },
		{ "g_hiZDst1",       1u, 0u },
		{ "g_hiZDst2",       2u, 0u },
		{ "g_hiZDst3",       3u, 0u },
		{ "g_draws",         0u, 0u },
		{ "g_bonePalette",   1u, 0u },
		{ "g_texArray",      2u, 0u },
		{ "g_texSingle",     3u, 0u },
		{ "g_megaVbRaw",     4u, 0u },
		{ "g_texEnv",        5u, 0u },
		{ "g_motions",       7u, 0u },
		{ "g_smpLinear",     0u, 0u },
	};

	const char *kFfpVsEntries[] = { "VsFfp3D", "VsFfpRHW" };
	for (const char *e : kFfpVsEntries)
		VerifyShaderReflection(e, "vs_5_0", ffpVs, kFfpVsExpect);

	const char *kFfpPsEntries[] = {
		"PsFfp", "PsFfpATMsaa", "PsFfpTexModNoAT", "PsFfpTexModAT", "PsFfpTexModATMsaa",
		"PsFfpTexOnlyNoAT", "PsFfpColorNoAT", "PsFfpColorAT", "PsFfpTfacNoAT",
		"PsFfpTfacTexAlphaAT", "PsFfpConstTexAlpha", "PsFfpCarEnvNoAT", "PsFfpCarEnvAT",
		"PsBlit", "PsBlitGamma", "PsSolid", "PsHudComp"
	};
	for (const char *e : kFfpPsEntries)
		VerifyShaderReflection(e, "ps_5_0", ffpPs, kFfpPsExpect);

	const char *kFfpBlitVs[] = { "VsBlit", "VsBlitRect", "VsHudTile" };
	for (const char *e : kFfpBlitVs)
		VerifyShaderReflection(e, "vs_5_0", ffpPs, {});

	const char *kRetVs[] = {
		"VsRetainedRigid", "VsRetainedMerged", "VsRetainedMergedOpaque", "VsRetainedMergedOpaqueUnlit",
		"VsRetainedMergedCutout", "VsRetainedMergedCutoutUnlit", "VsRetainedSkinned", "VsRetainedIm3D"
	};
	for (const char *e : kRetVs)
		VerifyShaderReflection(e, "vs_5_0", retAll, kRetExpect);

	const char *kRetPs[] = {
		"PsRetainedArray", "PsRetainedArrayMsaa", "PsRetainedSingle", "PsRetainedSingleMsaa",
		"PsRetainedArrayOpaque", "PsRetainedArrayMergedOpaque", "PsRetainedArrayMergedOpaqueUnlit",
		"PsRetainedArrayMergedCutout", "PsRetainedArrayMergedCutoutUnlit",
		"PsRetainedArrayMergedCutoutMsaa", "PsRetainedArrayMergedCutoutMsaaUnlit",
		"PsRetainedSingleOpaque", "PsRetainedArrayCar",
		"PsRetainedSingleCar", "PsRetainedIm3D", "PsRetainedIm3DOpaque"
	};
	for (const char *e : kRetPs)
		VerifyShaderReflection(e, "ps_5_0", retAll, kRetExpect);

	// Verify slim unlit retained shaders stay free of WorldSurface interpolators and WorldLightCB (#308).
	{
		auto reflectDesc = [&](const char *entry, const char *profile, D3D11_SHADER_DESC &outDesc, bool &outHasWorldLightCb) {
			outDesc = {};
			outHasWorldLightCb = false;
			ID3DBlob *blob = nullptr, *err = nullptr;
			const HRESULT hr = D3DCompile(retAll.data(), retAll.size(), entry, nullptr, nullptr, entry, profile,
			                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
			if (err) err->Release();
			if (FAILED(hr) || !blob) return false;
			ID3D11ShaderReflection *refl = nullptr;
			const bool okR = SUCCEEDED(D3DReflect(blob->GetBufferPointer(), blob->GetBufferSize(), IID_ID3D11ShaderReflection,
			                                      reinterpret_cast<void **>(&refl))) && refl;
			if (okR) {
				refl->GetDesc(&outDesc);
				for (UINT i = 0; i < outDesc.BoundResources; ++i) {
					D3D11_SHADER_INPUT_BIND_DESC bd{};
					if (SUCCEEDED(refl->GetResourceBindingDesc(i, &bd)) && bd.Name && std::strcmp(bd.Name, "WorldLightCB") == 0)
						outHasWorldLightCb = true;
				}
				refl->Release();
			}
			blob->Release();
			return okR;
		};
		D3D11_SHADER_DESC litVs{}, unlitVs{}, unlitCutVs{}, unlitOpPs{}, unlitCutPs{}, unlitCutMsPs{};
		bool b0 = false, b1 = false, b2 = false, b3 = false, b4 = false, b5 = false;
		Check(reflectDesc("VsRetainedMergedOpaque", "vs_5_0", litVs, b0) &&
		      reflectDesc("VsRetainedMergedOpaqueUnlit", "vs_5_0", unlitVs, b1) &&
		      unlitVs.OutputParameters == 4u && unlitVs.OutputParameters + 3u == litVs.OutputParameters,
		      "VsRetainedMergedOpaqueUnlit must output exactly 4 attributes (3 fewer than lit WorldSurface)");
		Check(reflectDesc("VsRetainedMergedCutoutUnlit", "vs_5_0", unlitCutVs, b2) &&
		      unlitCutVs.OutputParameters == 5u,
		      "VsRetainedMergedCutoutUnlit must output exactly 5 attributes (no WorldSurface)");
		Check(reflectDesc("PsRetainedArrayMergedOpaqueUnlit", "ps_5_0", unlitOpPs, b3) && !b3 && unlitOpPs.InputParameters == 4u,
		      "PsRetainedArrayMergedOpaqueUnlit must not bind WorldLightCB or consume WorldSurface");
		Check(reflectDesc("PsRetainedArrayMergedCutoutUnlit", "ps_5_0", unlitCutPs, b4) && !b4 && unlitCutPs.InputParameters == 5u,
		      "PsRetainedArrayMergedCutoutUnlit must not bind WorldLightCB or consume WorldSurface");
		Check(reflectDesc("PsRetainedArrayMergedCutoutMsaaUnlit", "ps_5_0", unlitCutMsPs, b5) && !b5 && unlitCutMsPs.InputParameters == 6u,
		      "PsRetainedArrayMergedCutoutMsaaUnlit must not bind WorldLightCB or consume WorldSurface");
	}

	const char *kRetCs[] = {
		"CsHiZInit4Mips", "CsHiZInit4MipsMsaa", "CsHiZDown3Mips", "CsCullDraws",
		"CsCullSuperBuckets", "CsPackMergedRefs", "CsPackStaticRefs"
	};
	for (const char *e : kRetCs)
		VerifyShaderReflection(e, "cs_5_0", retAll, kRetExpect);

	const struct { const char *e; const char *p; const std::string *s; } kExtra[] = {
		{ "VsFull",             "vs_5_0", &hbaoPost },
		{ "CsPrefilterDepth",   "cs_5_0", &hbao },
		{ "CsPrefilterDepthMs", "cs_5_0", &hbaoMs },
		{ "CsGtao",             "cs_5_0", &hbao },
		{ "CsDenoise",          "cs_5_0", &hbaoPost },
		{ "PsApply",            "ps_5_0", &hbaoPost },
		{ "WtVSMain",           "vs_4_0", &wtSrc },
		{ "WtPSOutline",        "ps_4_0", &wtSrc },
		{ "WtPSMain",           "ps_4_0", &wtSrc },
		{ "OvVSMain",           "vs_4_0", &ovSrc },
		{ "OvPSMain",           "ps_4_0", &ovSrc },
	};
	const std::vector<BindingExpect> hbaoBindings{
		{"HbaoCb", 0, 112}, {"gDepth", 0, 0}, {"gDepthMs", 0, 0},
		{"gLinZ", 1, 0}, {"gAoEdges", 2, 0}, {"gAoDenoised", 3, 0},
		{"uLinZ0", 0, 0}, {"uLinZ1", 1, 0}, {"uLinZ2", 2, 0}, {"uLinZ3", 3, 0},
		{"uAoOut", 0, 0}, {"uAoDenoised", 0, 0}
	};
	for (const auto &it : kExtra) {
		if (it.s == &hbao || it.s == &hbaoPost || it.s == &hbaoMs) VerifyShaderReflection(it.e, it.p, *it.s, hbaoBindings);
		else VerifyShaderReflection(it.e, it.p, *it.s, {});
	}
}

bool CompileD3D9Bytecode(const char *hlsl, const char *profile, std::vector<DWORD> &outDwords)
{
	ID3DBlob *code = nullptr, *err = nullptr;
	const HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "d3d9_test", nullptr, nullptr, "main", profile, 0, 0, &code, &err);
	if (FAILED(hr) || !code) {
		if (err) fprintf(stderr, "  [D3D9 Compile %s] %.*s\n", profile,
		                 static_cast<int>(err->GetBufferSize()), static_cast<const char *>(err->GetBufferPointer()));
		if (code) code->Release();
		if (err) err->Release();
		return false;
	}
	const size_t n = code->GetBufferSize() / sizeof(DWORD);
	outDwords.resize(n);
	memcpy(outDwords.data(), code->GetBufferPointer(), n * sizeof(DWORD));
	code->Release();
	if (err) err->Release();
	return true;
}

void ReleaseTranspiled(mc::gfx::TranspiledShader &ts)
{
	if (ts.vs) { ts.vs->Release(); ts.vs = nullptr; }
	if (ts.ps) { ts.ps->Release(); ts.ps = nullptr; }
	if (ts.psAlphaTest) { ts.psAlphaTest->Release(); ts.psAlphaTest = nullptr; }
}

void TestEmbeddedShaderModule(const std::string &path, const std::vector<DWORD> &bytecode, LPCSTR type)
{
	char self[MAX_PATH]{};
	if (!GetModuleFileNameA(nullptr, self, _countof(self)) || !CopyFileA(self, path.c_str(), TRUE)) {
		Check(false, "Create embedded shader PE fixture");
		return;
	}
	const HANDLE update = BeginUpdateResourceA(path.c_str(), TRUE);
	const DWORD bytes = static_cast<DWORD>(bytecode.size() * sizeof(DWORD));
	if (update) {
		const BOOL valid = UpdateResourceA(update, type, MAKEINTRESOURCEA(7), 1033,
		                                   const_cast<DWORD *>(bytecode.data()), bytes);
		const BOOL truncated = UpdateResourceA(update, type, MAKEINTRESOURCEA(12), 1033,
		                                       const_cast<DWORD *>(bytecode.data()), bytes - sizeof(DWORD));
		Check(valid && truncated, "Embed complete and truncated D3D9 shaders");
		Check(EndUpdateResourceA(update, !(valid && truncated)) != FALSE, "Save shader resources");
	}
	const HMODULE module = LoadLibraryExA(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE);
	Check(update && module, "Map embedded shader test module");
	if (module) {
		mc::gfx::PrewarmStats stats{};
		mc::gfx::PrewarmModuleResources(module, stats);
		Check(stats.prepared == 1u && stats.candidates == 1u,
		      "Startup did not accept exactly the complete embedded shader (%u/%u)", stats.prepared, stats.candidates);
		FreeLibrary(module);
	}
	DeleteFileA(path.c_str());
}

void TestShaderCacheRestart(ID3D11Device *dev, const std::vector<DWORD> &bc)
{
	using namespace mc::gfx;
	char tmp[MAX_PATH]{}, root[MAX_PATH]{};
	if (!GetTempPathA(MAX_PATH, tmp) || !GetTempFileNameA(tmp, "mct", 0, root) ||
	    !DeleteFileA(root) || !CreateDirectoryA(root, nullptr)) {
		Check(false, "Create isolated cache fixture");
		return;
	}
	char old[MAX_PATH]{};
	const DWORD oldSize = GetEnvironmentVariableA("LOCALAPPDATA", old, MAX_PATH);
	if (oldSize >= MAX_PATH || !SetEnvironmentVariableA("LOCALAPPDATA", root)) {
		Check(false, "Redirect per-user shader cache");
		RemoveDirectoryA(root);
		return;
	}
	mc::g_fixtureDir = std::string(root) + "\\game";
	const std::string userDir = std::string(root) + "\\ModernCore";
	const std::string cache = userDir + "\\transpiled_v" + std::to_string(kShaderCacheVer) + ".bin";
	const std::string legacy = mc::g_fixtureDir + "\\ModernCore_shaders.cache";
	auto restart = [] {
		g_shCache.clear();
		g_shCacheLoaded = false;
		g_shCachePath[0] = 0;
	};
	auto load = [&] {
		TranspiledShader ts{};
		Check(TranspileD3D9Shader(dev, bc.data(), bc.size(), ts, true) && ts.ps && ts.psAlphaTest, "Recreate both PS variants");
		ReleaseTranspiled(ts);
	};
	// No writable game path. Recreate both shader variants on WARP with zero compiler calls after boot.
	restart();
	DWORD_PTR processMask = 0, systemMask = 0;
	const bool testOverlap = GetProcessAffinityMask(GetCurrentProcess(), &processMask, &systemMask) &&
	                         (processMask & (processMask - 1u)) != 0u;
	if (testOverlap) mc::g_alphaStarted = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	load();
	if (testOverlap)
		Check(mc::g_alphaStarted && mc::g_alphaStartedDuringBase, "Cold pixel shader variants were compiled in series");
	if (mc::g_alphaStarted) CloseHandle(mc::g_alphaStarted);
	mc::g_alphaStarted = nullptr;
	const uint32_t cold = mc::g_compiles.load();
	restart();
	load();
	Check(mc::g_compiles == cold, "Recompiled cached pixel shaders on restart without a writable game folder");

	// A second reader or a read-only file must not turn a complete cache into a cold start.
	HANDLE reader = CreateFileA(cache.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
	Check(reader != INVALID_HANDLE_VALUE, "Open cache with write sharing denied");
	restart();
	load();
	Check(mc::g_compiles == cold, "Recompiled a valid cache while another reader held the file");
	if (reader != INVALID_HANDLE_VALUE) CloseHandle(reader);
	Check(SetFileAttributesA(cache.c_str(), FILE_ATTRIBUTE_READONLY) != FALSE, "Make DXBC fixture read-only");
	restart();
	load();
	Check(mc::g_compiles == cold, "Recompiled a valid read-only DXBC cache");
	Check(SetFileAttributesA(cache.c_str(), FILE_ATTRIBUTE_NORMAL) != FALSE, "Restore writable DXBC fixture");

	// A partial header after the last complete record must not hide the next saved shader.
	CreateDirectoryA(mc::g_fixtureDir.c_str(), nullptr);
	restart();
	load();
	Check(GetFileAttributesA(cache.c_str()) != INVALID_FILE_ATTRIBUTES, "DXBC cache must be per-user");
	{
		std::ofstream torn(cache, std::ios::binary | std::ios::app);
		torn.write("bad", 3);
		Check(torn.good(), "Append partial record to test cache");
	}
	restart();
	load();
	TranspiledShader extra{};
	extra.hash = 0x34567890u;
	extra.isPixelShader = true;
	extra.dxbc = g_shCache.at(HashBytecode(bc.data(), bc.size())).dxbc;
	StoreShaderCache(extra);
	restart();
	TranspiledShader saved{};
	Check(TryLookupShaderCache(extra.hash, true, saved) && saved.dxbc == extra.dxbc,
	      "Interrupted cache append hid a later record");
	Check(MoveFileA(cache.c_str(), legacy.c_str()) != FALSE, "Prepare legacy game cache fixture");
	restart();
	load();
	Check(mc::g_compiles == cold && GetFileAttributesA(cache.c_str()) != INVALID_FILE_ATTRIBUTES &&
	      GetFileAttributesA(legacy.c_str()) != INVALID_FILE_ATTRIBUTES, "Reuse legacy DXBC without modifying the game folder");
	DeleteFileA(cache.c_str());
	DeleteFileA(legacy.c_str());
	restart();
	// A damaged record must be compiled once and replaced, not compiled again on every start.
	for (const bool alphaVariant : { false, true }) {
		const char *variant = alphaVariant ? "alpha-test" : "base";
		load();
		const CachedShaderBlob &good = g_shCache.at(HashBytecode(bc.data(), bc.size()));
		const std::vector<uint8_t> blob = alphaVariant ? good.dxbcAlphaTest : good.dxbc;
		std::stringstream content;
		content << std::ifstream(cache, std::ios::binary).rdbuf();
		std::string bytes = content.str();
		const size_t pos = bytes.find(std::string(blob.begin(), blob.end()));
		Check(!blob.empty() && pos != std::string::npos, "Find the %s shader in the cache file", variant);
		if (blob.empty() || pos == std::string::npos) break;
		bytes[pos + blob.size() / 2u] ^= 0x5A;
		{
			std::ofstream damaged(cache, std::ios::binary | std::ios::trunc);
			damaged.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
			Check(damaged.good(), "Damage the %s shader", variant);
		}
		restart();
		const uint32_t beforeRepair = mc::g_compiles.load();
		load();
		Check(mc::g_compiles == beforeRepair + 2u, "Damaged %s shader was not compiled again", variant);
		restart();
		load();
		Check(mc::g_compiles == beforeRepair + 2u, "Damaged %s shader was never replaced on disk", variant);
		DeleteFileA(cache.c_str());
		restart();
	}
	const uint32_t beforePrewarm = mc::g_compiles.load();
	TestEmbeddedShaderModule(std::string(root) + "\\client-a.asi", bc, MAKEINTRESOURCEA(10));
	const uint32_t afterPrewarm = mc::g_compiles.load();
	Check(afterPrewarm == beforePrewarm + 2u, "Cold module did not compile both shader variants exactly once");
	TestEmbeddedShaderModule(std::string(root) + "\\another-client.dll", bc, "LEGACYSHADER");
	Check(mc::g_compiles == afterPrewarm, "Prewarm compiled the same shader from a second module");
	restart();
	load();
	Check(mc::g_compiles == afterPrewarm, "First shader request recompiled after startup prewarm");
	restart();
	{
		const uint32_t v18[] = { kShaderCacheMagic, 18u };
		DiskShaderRecHdr rec{};
		rec.hash = extra.hash;
		rec.flags = 32u; // kVsDepthBiasCacheFlag: upgraded VS stays cached across world-mip PS rebuild
		rec.dxbcBytes = static_cast<uint32_t>(extra.dxbc.size());
		std::ofstream previous(cache, std::ios::binary | std::ios::trunc);
		previous.write(reinterpret_cast<const char *>(v18), sizeof(v18));
		previous.write(reinterpret_cast<const char *>(&rec), sizeof(rec));
		previous.write(reinterpret_cast<const char *>(extra.dxbc.data()), extra.dxbc.size());
		rec.hash += 1u;
		rec.flags = 0u;
		rec.isPs = 1u;
		rec.samplerMask = 1u;
		previous.write(reinterpret_cast<const char *>(&rec), sizeof(rec));
		previous.write(reinterpret_cast<const char *>(extra.dxbc.data()), extra.dxbc.size());
		rec.hash += 1u;
		rec.isPs = 0u;
		rec.samplerMask = 0u;
		previous.write(reinterpret_cast<const char *>(&rec), sizeof(rec));
		previous.write(reinterpret_cast<const char *>(extra.dxbc.data()), extra.dxbc.size());
		Check(previous.good(), "Write pre-sRGB vertex and pixel fixtures");
	}
	Check(TryLookupShaderCache(extra.hash, false, saved), "World mip update discarded the upgraded vertex shader cache");
	Check(!TryLookupShaderCache(extra.hash + 1u, true, saved), "World mip update reused a stage-0 pixel shader without sRGB support");
	Check(!TryLookupShaderCache(extra.hash + 2u, false, saved), "Depth-bias update reused a vertex shader without reprojFlags.w support");
	restart();
	mc::g_fixtureDir.clear();
	SetEnvironmentVariableA("LOCALAPPDATA", oldSize ? old : nullptr);
	DeleteFileA(cache.c_str());
	DeleteFileA(legacy.c_str());
	RemoveDirectoryA((std::string(root) + "\\game").c_str());
	RemoveDirectoryA(userDir.c_str());
	RemoveDirectoryA(root);
}

uint64_t LegacyShaderHash(const std::vector<DWORD> &bc)
{
	uint64_t hash = 14695981039346656037ull;
	const auto *bytes = reinterpret_cast<const uint8_t *>(bc.data());
	for (size_t i = 0; i < bc.size() * sizeof(DWORD); ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
	return hash;
}

void TestD3D9TranspilerOnWarp()
{
	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	const D3D_FEATURE_LEVEL reqFl = D3D_FEATURE_LEVEL_11_0;
	D3D_FEATURE_LEVEL gotFl = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
	                                     &reqFl, 1, D3D11_SDK_VERSION, &dev, &gotFl, &ctx);
	Check(SUCCEEDED(hr) && dev && ctx, "Create D3D11 WARP device (hr=0x%08X)", static_cast<unsigned>(hr));
	if (!dev) return;

	// Case 1: SM 2.0 VS with MVP transform + fog output (typical SkyGFX/Amazing/GTA custom VS)
	{
		static const char kVs20Fog[] = R"(
			float4x4 mWVP : register(c0);
			float4 fogP : register(c4);
			struct In { float4 pos : POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
			struct Out { float4 pos : POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; float fog : FOG; };
			Out main(In i) {
				Out o;
				o.pos = mul(i.pos, mWVP);
				o.col = i.col;
				o.uv = i.uv;
				o.fog = saturate((fogP.y - o.pos.w) * fogP.z);
				return o;
			}
		)";
		std::vector<DWORD> bc;
		Check(CompileD3D9Bytecode(kVs20Fog, "vs_2_0", bc), "Compile SM 2.0 Fog VS");
		mc::gfx::TranspiledShader ts{};
		Check(mc::gfx::TranspileD3D9Shader(dev, bc.data(), bc.size(), ts), "Transpile SM 2.0 Fog VS");
		Check(ts.vs != nullptr && !ts.isPixelShader && ts.wroteFog, "SM 2.0 Fog VS flags (wroteFog=%d)", ts.wroteFog ? 1 : 0);
		Check(ts.maxConstF >= 5u, "SM 2.0 Fog VS maxConstF=%u", ts.maxConstF);
		ReleaseTranspiled(ts);
	}

	// Case 2: SM 3.0 Skinned VS with relative bone indexing (a0.x)
	{
		static const char kVs30Skin[] = R"(
			float4x4 mVP : register(c0);
			float4 bones[48] : register(c4);
			struct In { float4 pos : POSITION; float4 idx : BLENDINDICES; float4 w : BLENDWEIGHT; float2 uv : TEXCOORD0; };
			struct Out { float4 pos : POSITION; float2 uv : TEXCOORD0; };
			Out main(In i) {
				Out o;
				int b0 = (int)i.idx.x * 3;
				float3 p;
				p.x = dot(i.pos, bones[b0 + 0]);
				p.y = dot(i.pos, bones[b0 + 1]);
				p.z = dot(i.pos, bones[b0 + 2]);
				o.pos = mul(float4(p, 1.0), mVP);
				o.uv = i.uv;
				return o;
			}
		)";
		std::vector<DWORD> bc;
		Check(CompileD3D9Bytecode(kVs30Skin, "vs_3_0", bc), "Compile SM 3.0 Skinned VS");
		mc::gfx::TranspiledShader ts{};
		Check(mc::gfx::TranspileD3D9Shader(dev, bc.data(), bc.size(), ts), "Transpile SM 3.0 Skinned VS");
		Check(ts.vs != nullptr && ts.usesRelativeConst, "SM 3.0 Skinned VS relative const");
		ReleaseTranspiled(ts);
	}

	// Case 3: SM 2.0 PS with tex2D + diffuse modulation + clip (texkill)
	{
		static const char kPs20[] = R"(
			sampler2D s0 : register(s0);
			float4 tint : register(c0);
			float4 main(float4 col : COLOR0, float2 uv : TEXCOORD0) : COLOR0 {
				float4 t = tex2D(s0, uv) * col * tint;
				clip(t.a - 0.25);
				return t;
			}
		)";
		std::vector<DWORD> bc;
		Check(CompileD3D9Bytecode(kPs20, "ps_2_0", bc), "Compile SM 2.0 texkill PS");
		mc::gfx::TranspiledShader ts{};
		Check(mc::gfx::TranspileD3D9Shader(dev, bc.data(), bc.size(), ts), "Transpile SM 2.0 texkill PS");
		Check(ts.ps != nullptr && ts.psAlphaTest != nullptr, "SM 2.0 PS + AlphaTest variant created");
		Check((ts.samplerMask & 1u) != 0u, "SM 2.0 PS samplerMask=0x%X", ts.samplerMask);
		ReleaseTranspiled(ts);
		TestShaderCacheRestart(dev, bc);
	}

	// Case 4: SM 3.0 PS with 2 samplers + VFACE (two-sided foliage / car env)
	{
		static const char kPs30[] = R"(
			sampler2D s0 : register(s0);
			sampler2D s1 : register(s1);
			float4 envP : register(c0);
			float4 main(float4 col : COLOR0, float2 uv0 : TEXCOORD0, float2 uv1 : TEXCOORD1, float face : VFACE) : COLOR0 {
				float4 base = tex2D(s0, uv0) * col;
				float4 env = tex2D(s1, uv1) * envP.x;
				float signF = (face > 0.0) ? 1.0 : 0.7;
				return float4(base.rgb * signF + env.rgb, base.a);
			}
		)";
		std::vector<DWORD> bc;
		Check(CompileD3D9Bytecode(kPs30, "ps_3_0", bc), "Compile SM 3.0 2-sampler VFACE PS");
		mc::gfx::TranspiledShader ts{};
		Check(mc::gfx::TranspileD3D9Shader(dev, bc.data(), bc.size(), ts), "Transpile SM 3.0 2-sampler VFACE PS");
		Check(ts.ps != nullptr && ts.psAlphaTest != nullptr, "SM 3.0 PS + AlphaTest variant created");
		Check(ts.hash == LegacyShaderHash(bc), "Keep the warm cache for shaders using only s0..s7");
		Check((ts.samplerMask & 3u) == 3u, "SM 3.0 PS samplerMask=0x%X (expected bits 0+1)", ts.samplerMask);
		ReleaseTranspiled(ts);
	}

	// SM3 pixel samplers are independent of the eight legacy texture coordinate registers.
	{
		static const char source[] = R"(
			sampler2D baseColor : register(s0);
			sampler2D flakes : register(s8);
			sampler2D mask : register(s15);
			float4 main(float2 uv : TEXCOORD0) : COLOR0 {
				return tex2D(baseColor, uv) + tex2D(flakes, uv) * tex2Dlod(mask, float4(uv, 0, 1));
			}
		)";
		std::vector<DWORD> bc;
		Check(CompileD3D9Bytecode(source, "ps_3_0", bc), "Compile independent SM3 s0, s8 and s15");
		mc::gfx::TranspiledShader ts{};
		Check(mc::gfx::TranspileD3D9Shader(dev, bc.data(), bc.size(), ts), "Transpile high sampler indices");
		Check(ts.samplerMask == 0x8101u, "s0/s8/s15 sampler mask was 0x%X", ts.samplerMask);
		Check(ts.hash != LegacyShaderHash(bc), "High sampler indices cannot reuse aliased DXBC from v16");
		for (const auto *binary : {&ts.dxbc, &ts.dxbcAlphaTest}) {
			ID3D11ShaderReflection *ref = nullptr;
			const HRESULT reflect = D3DReflect(binary->data(), binary->size(), IID_ID3D11ShaderReflection,
			                                   reinterpret_cast<void **>(&ref));
			Check(SUCCEEDED(reflect) && ref, "Reflect full and alpha-tested sampler bindings");
			if (!ref) continue;
			for (unsigned slot : {0u, 8u, 15u}) {
				char name[24]{};
				D3D11_SHADER_INPUT_BIND_DESC desc{};
				sprintf_s(name, "g_tex%u", slot);
				Check(SUCCEEDED(ref->GetResourceBindingDescByName(name, &desc)) && desc.BindPoint == slot &&
				      desc.Type == D3D_SIT_TEXTURE, "Missing texture t%u", slot);
				sprintf_s(name, "g_smp%u", slot);
				Check(SUCCEEDED(ref->GetResourceBindingDescByName(name, &desc)) && desc.BindPoint == slot &&
				      desc.Type == D3D_SIT_SAMPLER, "Missing sampler s%u", slot);
			}
			ref->Release();
		}
		ReleaseTranspiled(ts);
		TestShaderCacheRestart(dev, bc);
	}
	ctx->Release();
	dev->Release();
}

} // namespace

int main()
{
	TestAllBuiltinShaders();
	TestD3D9TranspilerOnWarp();
	if (g_fails != 0) {
		fprintf(stderr, "shader_reflection: FAILED (%d errors)\n", g_fails);
		return 1;
	}
	printf("shader_reflection: PASS (63 built-in shaders reflected + 5 D3D9 SM2/SM3 transpiler WARP cases)\n");
	return 0;
}
