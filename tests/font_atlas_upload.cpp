// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#include <d3d9.h>
#include <cstdio>
#include <vector>
#include "../src/gfx/font_atlas.h"

#pragma comment(lib, "gdi32.lib")

struct TestTexture {
	uint32_t width = 1024;
	uint32_t height = 1024;
	std::vector<uint32_t> pixels = std::vector<uint32_t>(1024u * 1024u);
	HRESULT lockResult = D3D_OK;
	HRESULT unlockResult = D3D_OK;
	bool nullBits = false;
	unsigned fullLocks = 0;
	unsigned regionLocks = 0;
	unsigned unlocks = 0;
	unsigned releases = 0;
	void (*onUnlock)(void *) = nullptr;
	void *onUnlockContext = nullptr;
	void Release() { ++releases; }
	HRESULT LockRect(UINT, D3DLOCKED_RECT *out, const RECT *rect, DWORD)
	{
		const bool full = rect->left == 0 && rect->top == 0 &&
		                  rect->right == static_cast<LONG>(width) && rect->bottom == static_cast<LONG>(height);
		if (full) ++fullLocks;
		else ++regionLocks;
		if (FAILED(lockResult)) return lockResult;
		if (rect->left < 0 || rect->top < 0 ||
		    rect->right > static_cast<LONG>(width) || rect->bottom > static_cast<LONG>(height))
			return D3DERR_INVALIDCALL;
		out->Pitch = static_cast<INT>(width * sizeof(uint32_t));
		out->pBits = !full && nullBits ? nullptr : pixels.data() + static_cast<size_t>(rect->top) * width + rect->left;
		return D3D_OK;
	}
	HRESULT UnlockRect(UINT)
	{
		++unlocks;
		if (const auto notify = onUnlock) {
			onUnlock = nullptr;
			notify(onUnlockContext);
		}
		return unlockResult;
	}
};

struct TestDevice {
	TestTexture texture;
	unsigned createCount = 0;
	bool scissorDisabled = false;
	TestDevice *inner = nullptr;
	bool forwardQi = true;
	bool emitProbeOnCaps = false;
	HRESULT QueryInterface(REFIID riid, void **ppv)
	{
		if (!ppv) return E_POINTER;
		if (inner && forwardQi) return inner->QueryInterface(riid, ppv);
		if (!inner && riid == mc::gfx::kIidMcFontAtlasDevice) { *ppv = this; AddRef(); return S_OK; }
		*ppv = nullptr;
		return E_NOINTERFACE;
	}
	HRESULT GetDeviceCaps(D3DCAPS9 *caps)
	{
		if (inner) return inner->GetDeviceCaps(caps);
		if (emitProbeOnCaps) mc::gfx::ObserveFontAtlasDeviceProbe(this);
		return D3D_OK;
	}
	void AddRef() {}
	void Release() {}
	HRESULT CreateTexture(UINT w, UINT h, UINT, DWORD, D3DFORMAT, D3DPOOL, TestTexture **out, HANDLE *)
	{
		++createCount;
		texture.width = w;
		texture.height = h;
		texture.pixels.assign(static_cast<size_t>(w) * h, 0u);
		*out = &texture;
		return D3D_OK;
	}
	void GetTexture(DWORD, IDirect3DBaseTexture9 **out) { *out = nullptr; }
	void SetTexture(DWORD, IDirect3DBaseTexture9 *) {}
	void SetTexture(DWORD, TestTexture *) {}
	void GetVertexShader(IDirect3DVertexShader9 **) {}
	void GetPixelShader(IDirect3DPixelShader9 **) {}
	void GetVertexDeclaration(IDirect3DVertexDeclaration9 **) {}
	void GetStreamSource(UINT, IDirect3DVertexBuffer9 **, UINT *, UINT *) {}
	void GetIndices(IDirect3DIndexBuffer9 **) {}
	void GetFVF(DWORD *) {}
	void GetRenderState(D3DRENDERSTATETYPE, DWORD *) {}
	void GetSamplerState(DWORD, D3DSAMPLERSTATETYPE, DWORD *) {}
	void GetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD *) {}
	void SetVertexShader(IDirect3DVertexShader9 *) {}
	void SetPixelShader(IDirect3DPixelShader9 *) {}
	void SetVertexDeclaration(IDirect3DVertexDeclaration9 *) {}
	void SetStreamSource(UINT, IDirect3DVertexBuffer9 *, UINT, UINT) {}
	void SetIndices(IDirect3DIndexBuffer9 *) {}
	void SetFVF(DWORD) {}
	void SetRenderState(D3DRENDERSTATETYPE rs, DWORD val)
	{
		if (rs == D3DRS_SCISSORTESTENABLE && val == FALSE) scissorDisabled = true;
	}
	void SetSamplerState(DWORD, D3DSAMPLERSTATETYPE, DWORD) {}
	void SetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) {}
	void DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE, UINT, UINT, UINT, const void *, D3DFORMAT, const void *, UINT) {}
};

#define IDirect3DDevice9 TestDevice
#define IDirect3DTexture9 TestTexture
#include "../src/gfx/font_atlas.cpp"
#undef IDirect3DTexture9
#undef IDirect3DDevice9

namespace mc {
Config g_cfg;
std::atomic<bool> g_debugSessionActive{};
DiagCounters &Diag() { static DiagCounters counters; return counters; }
bool IsSimDumpActive() { return false; }
void DebugDumpLine(const char *, ...) {}
void DebugSessionRecordFontFallback(const char *, uint32_t) {}
void LogInfo(const char *, ...) {}
bool PatchExportJump5(HMODULE, const char *, void *, void **) { return false; }
}

namespace {
struct TestFont final : mc::gfx::ID3DXFontRaw {
	HDC dc = CreateCompatibleDC(nullptr);
	unsigned fallback = 0;
	bool faultOnDrawW = false;
	wchar_t lastText[8]{};
	~TestFont() { if (dc) DeleteDC(dc); }
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **) override { return E_NOINTERFACE; }
	ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
	ULONG STDMETHODCALLTYPE Release() override { return 1; }
	HRESULT STDMETHODCALLTYPE GetDevice(TestDevice **) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDescA(mc::gfx::D3DXFontDescA *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE GetDescW(mc::gfx::D3DXFontDescW *) override { return E_NOTIMPL; }
	BOOL STDMETHODCALLTYPE GetTextMetricsA(TEXTMETRICA *tm) override { return ::GetTextMetricsA(dc, tm); }
	BOOL STDMETHODCALLTYPE GetTextMetricsW(TEXTMETRICW *tm) override { return ::GetTextMetricsW(dc, tm); }
	HDC STDMETHODCALLTYPE GetDC() override { return dc; }
	HRESULT STDMETHODCALLTYPE GetGlyphData(UINT, TestTexture **, RECT *, POINT *) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadCharacters(UINT, UINT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadGlyphs(UINT, UINT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadTextA(LPCSTR, INT) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE PreloadTextW(LPCWSTR, INT) override { return E_NOTIMPL; }
	INT STDMETHODCALLTYPE DrawTextA(void *, LPCSTR, INT, LPRECT, DWORD, D3DCOLOR) override { return 0; }
	INT STDMETHODCALLTYPE DrawTextW(void *, LPCWSTR text, INT count, LPRECT, DWORD, D3DCOLOR) override
	{
		++fallback;
		if (faultOnDrawW) {
			volatile int *p = nullptr;
			return *p;
		}
		wcsncpy_s(lastText, text, count >= 0 ? (std::min)(static_cast<size_t>(count), size_t{7}) : 7u);
		return 0;
	}
	HRESULT STDMETHODCALLTYPE OnLostDevice() override { return D3D_OK; }
	HRESULT STDMETHODCALLTYPE OnResetDevice() override { return D3D_OK; }
};
}

int main()
{
	TestDevice dev;
	TestFont real;
	if (!real.dc) return 1;
	mc::gfx::ProxyID3DXFont font(&dev, &real);
	RECT rect{};
	auto measure = [&](wchar_t ch) { return font.DrawTextW(nullptr, &ch, 1, &rect, DT_CALCRECT, 0); };
	if (!measure(L'W')) return 1;
	auto &tex = dev.texture;
	unsigned failures = 0;
	const auto check = [&](bool ok, const char *label) {
		if (!ok) { ++failures; std::printf("FAIL %s\n", label); }
	};
	tex.lockResult = E_FAIL;
	measure(L'B');
	check(real.fallback == 1, "failed glyph lock must use native font");
	tex.lockResult = D3D_OK;
	const auto beforeRetry = tex.regionLocks;
	check(measure(L'B') > 0 && tex.regionLocks == beforeRetry + 1, "failed glyph must retry its upload");
	tex.nullBits = true;
	const auto beforeUnlock = tex.unlocks;
	measure(L'C');
	check(real.fallback == 2 && tex.unlocks == beforeUnlock + 1, "null bits must unlock and use native font");
	tex.nullBits = false;
	tex.unlockResult = E_FAIL;
	measure(L'D');
	check(real.fallback == 3, "failed glyph unlock must use native font");
	tex.unlockResult = D3D_OK;
	const auto beforeUnlockRetry = tex.regionLocks;
	check(measure(L'D') > 0 && tex.regionLocks == beforeUnlockRetry + 1, "failed glyph unlock must be retried");
	mc::gfx::ProxyID3DXFont sampFont(&dev, &real, true);
	{
		// Exact D3DX9 DrawTextA contract: always decode using CP_ACP so ANSI/DBCS byte pairs that happen
		// to look like valid UTF-8 (e.g. GBK Chinese dialogs #516 or CP1251 Cyrillic) are never mangled.
		const char ambiguousText[] = "\xD0\xB8";
		wchar_t acpAmbiguous[8]{};
		MultiByteToWideChar(CP_ACP, 0, ambiguousText, -1, acpAmbiguous, 8);
		sampFont.DrawTextA(nullptr, ambiguousText, 2, &rect, DT_RTLREADING, 0);
		check(wcscmp(real.lastText, acpAmbiguous) == 0, "SA-MP DrawTextA must honor CP_ACP for UTF-8-colliding ANSI bytes");

		const char legacyText[] = "\xD0\xB8\xDF";
		wchar_t legacyWide[8]{};
		MultiByteToWideChar(CP_ACP, 0, legacyText, -1, legacyWide, 8);
		sampFont.DrawTextA(nullptr, legacyText, 3, &rect, DT_RTLREADING, 0);
		check(wcscmp(real.lastText, legacyWide) == 0, "SA-MP DrawTextA must decode legacy ANSI strings via CP_ACP");

		// Regression (#516): GBK strings "沙漠之鹰" and "C4炸药" are syntactically valid UTF-8
		// ("ɳĮ֮ӥ" and "C4ըҩ") and must decode as Chinese under CP 936.
		if (IsValidCodePage(936u)) {
			wchar_t gbkWide[16]{};
			const int n1 = mc::gfx::DecodeSampTextWithCodePage("\xC9\xB3\xC4\xAE\xD6\xAE\xD3\xA5", -1, 936u, gbkWide, 16);
			check(n1 == 5 && wcscmp(gbkWide, L"\u6C99\u6F20\u4E4B\u9E70") == 0,
			      "GBK '沙漠之鹰' must not be misdecoded as UTF-8 (#516)");
			const int n2 = mc::gfx::DecodeSampTextWithCodePage("C4\xD5\xA8\xD2\xA9", -1, 936u, gbkWide, 16);
			check(n2 == 5 && wcscmp(gbkWide, L"C4\u70B8\u836F") == 0,
			      "GBK 'C4炸药' must not be misdecoded as UTF-8 (#516)");
		}
		if (IsValidCodePage(1251u)) {
			wchar_t cp1251Wide[8]{};
			const int n = mc::gfx::DecodeSampTextWithCodePage("\xD0\xB8", -1, 1251u, cp1251Wide, 8);
			check(n == 3 && wcscmp(cp1251Wide, L"\u0420\u0451") == 0,
			      "CP1251 'Рё' must not be misdecoded as UTF-8 'и'");
		}
		wchar_t utf8Wide[8]{};
		const int nu = mc::gfx::DecodeSampTextWithCodePage("A\xD0\xAF" "B", -1, CP_UTF8, utf8Wide, 8);
		check(nu == 4 && wcscmp(utf8Wide, L"A\u042FB") == 0,
		      "UTF-8 system locale (CP_UTF8) decodes UTF-8 natively");
	}

	// Multi-line text renders on fast-path without falling back to native ID3DXFont / TextShaping.dll,
	// and matches D3DX9 (d3dx9_25/43) vertical centering, trailing newlines, DT_SINGLELINE, and DT_CALCRECT (#515).
	{
		struct SpySprite final : mc::gfx::ID3DXSpriteRaw {
			int   count = 0;
			float firstY = 0.0f;
			float lastY = 0.0f;
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void **p) override { if (p) *p = nullptr; return E_NOINTERFACE; }
			ULONG   STDMETHODCALLTYPE AddRef() override { return 1; }
			ULONG   STDMETHODCALLTYPE Release() override { return 1; }
			HRESULT STDMETHODCALLTYPE GetDevice(TestDevice **) override { return E_NOTIMPL; }
			HRESULT STDMETHODCALLTYPE GetTransform(D3DMATRIX *) override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE SetTransform(const D3DMATRIX *) override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE SetWorldViewRH(const D3DMATRIX *, const D3DMATRIX *) override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE SetWorldViewLH(const D3DMATRIX *, const D3DMATRIX *) override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE Begin(DWORD) override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE Draw(TestTexture *, const RECT *, const mc::gfx::D3DXVec3 *, const mc::gfx::D3DXVec3 *pos, D3DCOLOR) override
			{
				const float y = pos ? pos->y : 0.0f;
				if (count == 0) firstY = y;
				lastY = y;
				++count;
				return D3D_OK;
			}
			HRESULT STDMETHODCALLTYPE Flush() override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE End() override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE OnLostDevice() override { return D3D_OK; }
			HRESULT STDMETHODCALLTYPE OnResetDevice() override { return D3D_OK; }
		};

		const unsigned fbBefore = real.fallback;
		RECT mrc{ 0, 0, 400, 200 };
		const int h1 = font.DrawTextW(nullptr, L"Line1", -1, &mrc, DT_CALCRECT, 0xFFFFFFFFu);
		const int w1 = mrc.right - mrc.left;
		RECT mrc2{ 0, 0, 400, 200 };
		const int h2 = font.DrawTextW(nullptr, L"Line1\nLine2", -1, &mrc2, DT_CALCRECT, 0xFFFFFFFFu);
		check(real.fallback == fbBefore && h1 > 0 && h2 == h1 * 2, "multiline text uses fast atlas path");

		// Multi-line DT_VCENTER and DT_BOTTOM must center/bottom-align all lines (SetObjectMaterialText #515).
		SpySprite topSpy, vctrSpy, botSpy;
		RECT rTop{ 0, 0, 400, 200 };
		const int retTop = font.DrawTextW(&topSpy, L"Line1\nLine2", -1, &rTop, DT_CENTER | DT_TOP | DT_NOCLIP, 0xFFFFFFFFu);
		RECT rVctr{ 0, 0, 400, 200 };
		const int retVctr = font.DrawTextW(&vctrSpy, L"Line1\nLine2", -1, &rVctr, DT_CENTER | DT_VCENTER | DT_NOCLIP, 0xFFFFFFFFu);
		RECT rBot{ 0, 0, 400, 200 };
		const int retBot = font.DrawTextW(&botSpy, L"Line1\nLine2", -1, &rBot, DT_CENTER | DT_BOTTOM | DT_NOCLIP, 0xFFFFFFFFu);
		const int expectedVctrBase = (200 - h2) / 2;
		const int expectedBotBase  = 200 - h2;
		check(real.fallback == fbBefore && topSpy.count > 0 && vctrSpy.count == topSpy.count &&
		      retTop == h2 && retVctr == expectedVctrBase + h2 && retBot == 200 &&
		      static_cast<int>(vctrSpy.firstY - topSpy.firstY) == expectedVctrBase &&
		      static_cast<int>(botSpy.firstY - topSpy.firstY) == expectedBotBase,
		      "multiline DT_VCENTER and DT_BOTTOM match D3DX9 glyph Y and return height (#515)");

		// DT_CALCRECT honors DT_CENTER / DT_RIGHT / DT_VCENTER / DT_BOTTOM on input rect.
		RECT calcVc{ 100, 50, 400, 200 };
		const int retCalcVc = font.DrawTextW(nullptr, L"Line1\nLine2", -1, &calcVc, DT_CALCRECT | DT_CENTER | DT_VCENTER, 0xFFFFFFFFu);
		const int expCalcLeft = 100 + (300 - w1) / 2;
		const int expCalcTop  = 50 + (150 - h2) / 2;
		check(calcVc.left == expCalcLeft && calcVc.right == expCalcLeft + w1 &&
		      calcVc.top == expCalcTop && calcVc.bottom == expCalcTop + h2 &&
		      retCalcVc == (expCalcTop + h2) - 50,
		      "DT_CALCRECT aligns output rect and returns bottom - origTop matching D3DX9");

		// Trailing '\n' does not add a phantom blank line; leading '\n' and "\n\n" do; DT_SINGLELINE ignores '\n'.
		RECT rTrail{ 0, 0, 400, 200 };
		const int hTrail = font.DrawTextW(nullptr, L"Line1\n", -1, &rTrail, DT_CALCRECT, 0xFFFFFFFFu);
		RECT rTrail2{ 0, 0, 400, 200 };
		const int hTrail2 = font.DrawTextW(nullptr, L"Line1\n\n", -1, &rTrail2, DT_CALCRECT, 0xFFFFFFFFu);
		RECT rLead{ 0, 0, 400, 200 };
		const int hLead = font.DrawTextW(nullptr, L"\nLine1", -1, &rLead, DT_CALCRECT, 0xFFFFFFFFu);
		RECT rSingle{ 0, 0, 400, 200 };
		const int hSingle = font.DrawTextW(nullptr, L"Line1\nLine2", -1, &rSingle, DT_CALCRECT | DT_SINGLELINE, 0xFFFFFFFFu);
		check(hTrail == h1 && hTrail2 == h1 * 2 && hLead == h1 * 2 && hSingle == h1 && real.fallback == fbBefore,
		      "trailing/leading newlines and DT_SINGLELINE match D3DX9 line count");

		dev.scissorDisabled = false;
		RECT drc{ 0, 0, 400, 200 };
		font.DrawTextW(nullptr, L"Line1\nLine2", -1, &drc, DT_NOCLIP, 0xFFFFFFFFu);
		check(!dev.scissorDisabled, "DrawCachedW must preserve caller D3DRS_SCISSORTESTENABLE");
	}
	{
		const unsigned releases = tex.releases;
		tex.onUnlockContext = &font;
		tex.onUnlock = [](void *context) { static_cast<mc::gfx::ProxyID3DXFont *>(context)->OnLostDevice(); };
		check(measure(L'Q') > 0 && !tex.onUnlock && tex.releases == releases,
		      "device loss during a glyph upload must leave the in-use atlas alive");
		check(SUCCEEDED(font.OnResetDevice()), "native font reset must succeed");
		const unsigned uploads = tex.regionLocks;
		check(measure(L'Q') > 0 && tex.releases == releases + 1 && tex.regionLocks == uploads + 1,
		      "the next draw rebuilds the lost atlas and uploads the glyph again");
		check(measure(L'Q') > 0 && tex.regionLocks == uploads + 1, "the rebuilt glyph must be cached");
	}
	// SEH containment prevents d3dx9_25.dll OOM NULL-deref crashes from taking down the game.
	{
		TestFont crashingReal;
		crashingReal.faultOnDrawW = true;
		mc::gfx::ProxyID3DXFont safeFont(&dev, &crashingReal);
		RECT frc{ 0, 0, 100, 50 };
		const int r1 = safeFont.DrawTextW(nullptr, L"Test", -1, &frc, DT_RTLREADING, 0xFFFFFFFFu);
		const int r2 = safeFont.DrawTextW(nullptr, L"Test", -1, &frc, DT_RTLREADING, 0xFFFFFFFFu);
		check(r1 > 0 && r2 > 0 && crashingReal.fallback == 1, "SEH catches native DrawTextW crash and latches suppression");
	}
	// Right-sized 256x256 initial atlas, zero full-atlas clear upload, whitespace fast-path, and seamless GrowAtlas (#258 / #398209).
	{
		TestDevice growDev;
		TestFont growReal;
		HFONT bigFont = CreateFontW(-28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
		                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
		                            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Arial");
		HGDIOBJ prevObj = bigFont ? SelectObject(growReal.dc, bigFont) : nullptr;
		mc::gfx::ProxyID3DXFont growFont(&growDev, &growReal);

		RECT spRc{ 0, 0, 0, 0 };
		const int spH = growFont.DrawTextW(nullptr, L"   ", 3, &spRc, DT_CALCRECT, 0xFFFFFFFFu);
		check(spH > 0 && spRc.right > spRc.left && growDev.createCount == 0 && growDev.texture.regionLocks == 0,
		      "whitespace fast-path measures advance without creating or locking atlas");

		RECT aRc{ 0, 0, 0, 0 };
		check(growFont.DrawTextW(nullptr, L"A", 1, &aRc, DT_CALCRECT, 0xFFFFFFFFu) > 0, "first inked glyph succeeds");
		check(growDev.createCount == 1 && growDev.texture.width == 256u && growDev.texture.height == 256u &&
		      growDev.texture.fullLocks == 0u, "initial atlas is 256x256 with zero full-atlas clear upload");

		wchar_t many[180];
		int n = 0;
		for (wchar_t c = 0x21; c <= 0x7E && n < 179; ++c) many[n++] = c;
		for (wchar_t c = 0x0410; c <= 0x044F && n < 179; ++c) many[n++] = c;
		many[n] = L'\0';
		RECT mRc{ 0, 0, 0, 0 };
		const int mH = growFont.DrawTextW(nullptr, many, n, &mRc, DT_CALCRECT | DT_NOPREFIX, 0xFFFFFFFFu);
		bool hasOldHalfPixels = false, hasNewHalfPixels = false;
		for (uint32_t y = 0; y < 256u && y < growDev.texture.height; ++y) {
			for (uint32_t x = 0; x < 256u && x < growDev.texture.width; ++x) {
				if ((growDev.texture.pixels[static_cast<size_t>(y) * growDev.texture.width + x] >> 24) != 0u) {
					hasOldHalfPixels = true; break;
				}
			}
			if (hasOldHalfPixels) break;
		}
		for (uint32_t y = 256u; y < growDev.texture.height; ++y) {
			for (uint32_t x = 0; x < growDev.texture.width; ++x) {
				if ((growDev.texture.pixels[static_cast<size_t>(y) * growDev.texture.width + x] >> 24) != 0u) {
					hasNewHalfPixels = true; break;
				}
			}
			if (hasNewHalfPixels) break;
		}
		check(mH > 0 && growReal.fallback == 0u && growDev.createCount >= 2u &&
		      growDev.texture.width >= 512u && growDev.texture.height >= 512u &&
		      hasOldHalfPixels && hasNewHalfPixels,
		      "GrowAtlas seamlessly grows 256->512 preserving existing glyphs and writing new ones");
		// Batched single-LockRect per atlas phase: 158 glyphs should take <= 4 locks (256 batch + 256->512 copy + 512 batch), not 158!
		check(growDev.texture.regionLocks <= 6u, "multi-glyph string uploads in batched LockRects instead of per-glyph");

		if (prevObj) SelectObject(growReal.dc, prevObj);
		if (bigFont) DeleteObject(bigFont);
	}
	// Shared FontAtlasCore LRU cache across transient ID3DXFont create->draw->release bursts (#258 / #400093).
	{
		TestDevice sharedDev;
		TestFont sharedReal;
		mc::gfx::RegisterFontAtlasCacheDevice(&sharedDev);
		mc::gfx::FontAtlasKey k1{};
		k1.dev = &sharedDev; k1.height = 24; k1.weight = FW_BOLD; k1.charSet = DEFAULT_CHARSET;
		mc::gfx::NormalizeFontFaceLower(k1.faceName, L"Arial");
		mc::gfx::FontAtlasKey k2 = k1;
		mc::gfx::NormalizeFontFaceLower(k2.faceName, L"arial");

		{
			mc::gfx::ProxyID3DXFont f1(&sharedDev, &sharedReal, false, &k1);
			RECT r1{ 0, 0, 400, 100 };
			const int h1 = f1.DrawTextW(nullptr, L"Hello Market 12345", -1, &r1, DT_CALCRECT, 0xFFFFFFFFu);
			check(h1 > 0 && sharedDev.createCount == 1u && sharedDev.texture.regionLocks == 1u,
			      "cold multi-char string creates 1 atlas and uploads all glyphs in 1 LockRect");
		}
		check(sharedDev.texture.releases == 0u, "transient font release keeps shared atlas warm in LRU cache");
		{
			mc::gfx::ProxyID3DXFont f2(&sharedDev, &sharedReal, false, &k2);
			RECT r2{ 0, 0, 400, 100 };
			const int h2 = f2.DrawTextW(nullptr, L"Hello Market 12345", -1, &r2, DT_CALCRECT, 0xFFFFFFFFu);
			check(h2 > 0 && sharedDev.createCount == 1u && sharedDev.texture.regionLocks == 1u,
			      "second transient font with same descriptor reuses cached glyphs with 0 creates and 0 LockRects");
		}
		mc::gfx::UnregisterFontAtlasCacheDevice(&sharedDev);
		check(sharedDev.texture.releases == 1u, "device unregister releases cached shared atlas cleanly");
	}
	// Proxy-wrapped IDirect3DDevice9 (e.g. SAMPFUNCS -> vorbisfile -> ProxyD3D11Device9, #258/#459727) must unwrap
	// to the canonical registered device via QueryInterface or GetDeviceCaps probe so FontAtlasCore cache is shared.
	{
		TestDevice canonical;
		canonical.emitProbeOnCaps = true;
		TestDevice qiProxy;
		qiProxy.inner = &canonical;
		qiProxy.forwardQi = true;
		TestDevice opaqueProxy;
		opaqueProxy.inner = &canonical;
		opaqueProxy.forwardQi = false;
		TestDevice unregisteredDev;

		mc::gfx::RegisterFontAtlasCacheDevice(&canonical);
		check(mc::gfx::ResolveFontAtlasCacheDevice(&canonical) == &canonical, "canonical registered device resolves directly");
		check(mc::gfx::ResolveFontAtlasCacheDevice(&qiProxy) == &canonical, "COM-forwarding D3D9 wrapper unwraps via QueryInterface");
		check(mc::gfx::ResolveFontAtlasCacheDevice(&opaqueProxy) == &canonical, "non-QI-forwarding D3D9 wrapper unwraps via GetDeviceCaps probe");
		check(mc::gfx::ResolveFontAtlasCacheDevice(&unregisteredDev) == nullptr, "unregistered device returns nullptr");
		// Verify aliased proxies share the exact same cached FontAtlasCore and create the texture on canonical.
		TestFont proxyReal;
		mc::gfx::FontAtlasKey pk{};
		pk.dev = mc::gfx::ResolveFontAtlasCacheDevice(&qiProxy);
		pk.height = 36; pk.weight = FW_BOLD; pk.charSet = DEFAULT_CHARSET;
		mc::gfx::NormalizeFontFaceLower(pk.faceName, L"Arial");
		{
			mc::gfx::ProxyID3DXFont pf1(&qiProxy, &proxyReal, false, &pk, static_cast<TestDevice *>(const_cast<void *>(pk.dev)));
			RECT r{ 0, 0, 400, 100 };
			check(pf1.DrawTextW(nullptr, L"CR Stall 1", -1, &r, DT_CALCRECT, 0xFFFFFFFFu) > 0, "first wrapped font draws");
		}
		{
			TestDevice *c2 = mc::gfx::ResolveFontAtlasCacheDevice(&opaqueProxy);
			mc::gfx::FontAtlasKey pk2 = pk;
			pk2.dev = c2;
			mc::gfx::ProxyID3DXFont pf2(&opaqueProxy, &proxyReal, false, &pk2, c2);
			RECT r{ 0, 0, 400, 100 };
			check(pf2.DrawTextW(nullptr, L"CR Stall 1", -1, &r, DT_CALCRECT, 0xFFFFFFFFu) > 0, "second wrapped font draws");
		}
		check(canonical.createCount == 1u && qiProxy.createCount == 0u && opaqueProxy.createCount == 0u &&
		      canonical.texture.regionLocks == 1u,
		      "wrapped proxies share one canonical FontAtlasCore with 1 create and 1 LockRect");
		mc::gfx::UnregisterFontAtlasCacheDevice(&canonical);
		check(mc::gfx::ResolveFontAtlasCacheDevice(&qiProxy) == nullptr &&
		      mc::gfx::ResolveFontAtlasCacheDevice(&opaqueProxy) == nullptr &&
		      canonical.texture.releases == 1u,
		      "unregistering canonical clears proxy aliases and releases cached atlas");
	}
	// Idle native ID3DXFont lending cache avoids repeated D3DXCreateFontIndirect GDI churn on transient bursts (#258/#461245).
	{
		TestDevice lendDev;
		TestFont lendReal;
		mc::gfx::RegisterFontAtlasCacheDevice(&lendDev);
		mc::gfx::FontAtlasKey lk{};
		lk.dev = &lendDev; lk.height = 42; lk.weight = FW_BOLD; lk.charSet = DEFAULT_CHARSET;
		mc::gfx::NormalizeFontFaceLower(lk.faceName, L"Arial");
		check(mc::gfx::BorrowCachedRealFont(lk, 1u, &lendDev, 1u) == nullptr, "cold borrow returns null");
		{
			mc::gfx::ProxyID3DXFont f1(&lendDev, &lendReal, false, &lk, &lendDev, 1u, 1u, true);
			RECT r{ 0, 0, 300, 80 };
			check(f1.DrawTextW(nullptr, L"Plate 777", -1, &r, DT_CALCRECT, 0xFFFFFFFFu) > 0, "initial lent font draws");
		}
		auto *borrowed = mc::gfx::BorrowCachedRealFont(lk, 1u, &lendDev, 1u);
		check(borrowed == &lendReal, "released transient font lends its native ID3DXFont back on matching descriptor");
		check(mc::gfx::BorrowCachedRealFont(lk, 1u, &lendDev, 1u) == nullptr, "borrowed native ID3DXFont is exclusive while checked out");
		mc::gfx::ReturnCachedRealFont(lk, 1u, &lendDev, 1u, borrowed);
		check(mc::gfx::BorrowCachedRealFont(lk, 2u, &lendDev, 1u) == nullptr, "mismatched d3dx9 module slot does not borrow");
		check(mc::gfx::BorrowCachedRealFont(lk, 1u, &lendDev, 2u) == nullptr, "mismatched mipLevels does not borrow");
		mc::gfx::UnregisterFontAtlasCacheDevice(&lendDev);
		check(mc::gfx::BorrowCachedRealFont(lk, 1u, &lendDev, 1u) == nullptr, "unregister releases cached idle native font");
	}
	return failures != 0;
}
