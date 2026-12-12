// Copyright (c) 2026 Softik Inquisitor (@softik_inquisitor) - All Rights Reserved. Proprietary. No copy/mod/redistribution/bundling/AI training (see LICENSE).
#include "issue_reporter.h"
#include "config.h"
#include "debug_diag.h"
#include "log.h"
#include "samp_detect.h"
#include "telemetry.h"

#include <windows.h>
#include <dxgi.h>
#include <intrin.h>
#include <objidl.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "ole32.lib")

namespace mc {

namespace {

constexpr wchar_t kReportHost[] = L"46.138.253.157";
constexpr INTERNET_PORT kReportPort = 8765;
constexpr wchar_t kReportPath[] = L"/api/report";
constexpr wchar_t kTelemetryPath[] = L"/api/telemetry";
constexpr ULONGLONG kMinIntervalMs = 12000u;
constexpr ULONGLONG kTelemWarmupMs   = 60000u;  // First anonymous FPS/HW ping 60s after gameplay starts
constexpr ULONGLONG kTelemIntervalMs = 600000u; // Subsequent pings every 10 minutes while focused

struct GpuMeta {
	char     name[128] = "Unknown";
	uint32_t vendorId  = 0;
	uint32_t deviceId  = 0;
	uint32_t vramMB    = 0;
};

struct ShotBuf {
	uint32_t             w = 0;
	uint32_t             h = 0;
	std::vector<uint8_t> bgra;
};

SRWLOCK           g_metaLock = SRWLOCK_INIT;
GpuMeta           g_gpuMeta{};

std::atomic<bool> g_shotArmed{ false };
std::atomic<bool> g_shotReady{ false };
SRWLOCK           g_shotLock = SRWLOCK_INIT;
ShotBuf           g_shotBuf{};

std::atomic<bool> g_uploading{ false };
std::atomic<bool> g_telemBusy{ false };
ULONGLONG         g_lastSubmitTick = 0;
ULONGLONG         g_telemLastMs    = 0;

SRWLOCK           g_chatLock = SRWLOCK_INIT;
char              g_pendingChat[256] = {};

void SetPendingChat(const char *msg)
{
	AcquireSRWLockExclusive(&g_chatLock);
	_snprintf_s(g_pendingChat, sizeof(g_pendingChat), _TRUNCATE, "%s", msg ? msg : "");
	ReleaseSRWLockExclusive(&g_chatLock);
}

std::string Ansi1251ToUtf8(const char *s)
{
	if (!s || !s[0]) return {};
	const int wlen = MultiByteToWideChar(1251, 0, s, -1, nullptr, 0);
	if (wlen <= 1) return std::string(s);
	std::wstring ws(static_cast<size_t>(wlen - 1), L'\0');
	MultiByteToWideChar(1251, 0, s, -1, &ws[0], wlen);
	const int ulen = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
	if (ulen <= 1) return std::string(s);
	std::string out(static_cast<size_t>(ulen - 1), '\0');
	WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &out[0], ulen, nullptr, nullptr);
	return out;
}

std::string JsonEscape(const std::string &s)
{
	std::string out;
	out.reserve(s.size() + 16);
	for (unsigned char c : s) {
		if (c == '\"')      out += "\\\"";
		else if (c == '\\') out += "\\\\";
		else if (c == '\n') out += "\\n";
		else if (c == '\r') out += "\\r";
		else if (c == '\t') out += "\\t";
		else if (c < 0x20u) {
			char b[8];
			_snprintf_s(b, sizeof(b), _TRUNCATE, "\\u%04x", static_cast<unsigned>(c));
			out += b;
		} else {
			out.push_back(static_cast<char>(c));
		}
	}
	return out;
}

std::string ReadCpuBrand()
{
	int regs[4] = {};
	char brand[64] = {};
	__cpuid(regs, static_cast<int>(0x80000000u));
	if (static_cast<uint32_t>(regs[0]) >= 0x80000004u) {
		for (int i = 0; i < 3; ++i) {
			__cpuid(regs, static_cast<int>(0x80000002u + static_cast<uint32_t>(i)));
			memcpy(brand + i * 16, regs, 16);
		}
		brand[48] = '\0';
		const char *p = brand;
		while (*p == ' ') ++p;
		return std::string(p);
	}
	return "Unknown CPU";
}

std::string GetGameDir()
{
	char exe[MAX_PATH] = {};
	GetModuleFileNameA(nullptr, exe, MAX_PATH);
	char *sl = strrchr(exe, '\\');
	if (sl) sl[1] = '\0';
	return std::string(exe);
}

std::vector<uint8_t> ReadFileTail(const std::string &path, size_t maxBytes)
{
	std::vector<uint8_t> out;
	HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return out;
	LARGE_INTEGER sz{};
	if (GetFileSizeEx(h, &sz) && sz.QuadPart > 0) {
		const uint64_t total = static_cast<uint64_t>(sz.QuadPart);
		const uint64_t take  = (total > maxBytes) ? static_cast<uint64_t>(maxBytes) : total;
		if (total > take) {
			LARGE_INTEGER off{};
			off.QuadPart = static_cast<LONGLONG>(total - take);
			SetFilePointerEx(h, off, nullptr, FILE_BEGIN);
		}
		out.resize(static_cast<size_t>(take));
		DWORD got = 0;
		if (!ReadFile(h, out.data(), static_cast<DWORD>(take), &got, nullptr))
			out.clear();
		else
			out.resize(got);
	}
	CloseHandle(h);
	return out;
}

std::string CollectModulesText()
{
	std::string out;
	out.reserve(8192);
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
	if (snap == INVALID_HANDLE_VALUE) return out;
	MODULEENTRY32 me{};
	me.dwSize = sizeof(me);
	if (Module32First(snap, &me)) {
		do {
			char line[320];
			_snprintf_s(line, sizeof(line), _TRUNCATE, "0x%08X %8u B  %s\n",
			            static_cast<unsigned>(reinterpret_cast<uintptr_t>(me.modBaseAddr)),
			            static_cast<unsigned>(me.modBaseSize), me.szModule);
			out += line;
		} while (Module32Next(snap, &me));
	}
	CloseHandle(snap);
	return out;
}

std::vector<uint8_t> EncodeBgraToJpeg(uint32_t w, uint32_t h, const std::vector<uint8_t> &bgra)
{
	std::vector<uint8_t> jpeg;
	if (w == 0 || h == 0 || bgra.size() < static_cast<size_t>(w) * h * 4u) return jpeg;

	ULONG_PTR token = 0;
	Gdiplus::GdiplusStartupInput si{};
	if (Gdiplus::GdiplusStartup(&token, &si, nullptr) != Gdiplus::Ok)
		return jpeg;

	// Locate JPEG encoder CLSID.
	UINT num = 0, bytes = 0;
	Gdiplus::GetImageEncodersSize(&num, &bytes);
	CLSID jpgClsid{};
	bool found = false;
	if (bytes > 0) {
		std::vector<uint8_t> buf(bytes);
		auto *codecs = reinterpret_cast<Gdiplus::ImageCodecInfo *>(buf.data());
		if (Gdiplus::GetImageEncoders(num, bytes, codecs) == Gdiplus::Ok) {
			for (UINT i = 0; i < num; ++i) {
				if (codecs[i].MimeType && wcscmp(codecs[i].MimeType, L"image/jpeg") == 0) {
					jpgClsid = codecs[i].Clsid;
					found = true;
					break;
				}
			}
		}
	}

	if (found) {
		IStream *stream = nullptr;
		if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) && stream) {
			// Copy BGRA into GDI+ Bitmap (stride = w * 4, PixelFormat32bppRGB ignores alpha).
			Gdiplus::Bitmap bmp(static_cast<INT>(w), static_cast<INT>(h),
			                    static_cast<INT>(w * 4u), PixelFormat32bppRGB,
			                    const_cast<BYTE *>(bgra.data()));
			Gdiplus::EncoderParameters ep{};
			ep.Count = 1;
			ep.Parameter[0].Guid           = Gdiplus::EncoderQuality;
			ep.Parameter[0].Type           = Gdiplus::EncoderParameterValueTypeLong;
			ep.Parameter[0].NumberOfValues = 1;
			ULONG quality = 82;
			ep.Parameter[0].Value = &quality;

			if (bmp.Save(stream, &jpgClsid, &ep) == Gdiplus::Ok) {
				STATSTG st{};
				if (SUCCEEDED(stream->Stat(&st, STATFLAG_NONAME)) && st.cbSize.QuadPart > 0 &&
				    st.cbSize.QuadPart < 8 * 1024 * 1024) {
					const size_t len = static_cast<size_t>(st.cbSize.QuadPart);
					LARGE_INTEGER zero{};
					stream->Seek(zero, STREAM_SEEK_SET, nullptr);
					jpeg.resize(len);
					ULONG got = 0;
					if (FAILED(stream->Read(jpeg.data(), static_cast<ULONG>(len), &got)))
						jpeg.clear();
					else
						jpeg.resize(got);
				}
			}
			stream->Release();
		}
	}
	Gdiplus::GdiplusShutdown(token);
	return jpeg;
}

std::string BuildSystemJson(const std::string &descUtf8, uint32_t shotW, uint32_t shotH)
{
	GpuMeta gm{};
	AcquireSRWLockShared(&g_metaLock);
	gm = g_gpuMeta;
	ReleaseSRWLockShared(&g_metaLock);

	SYSTEM_INFO si{};
	GetSystemInfo(&si);
	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	GlobalMemoryStatusEx(&ms);

	DEVMODEA dm{};
	dm.dmSize = sizeof(dm);
	EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);

	TelemetrySnapshot t{};
	TelemetryRead(t);
	const auto &d = Diag();

	const std::string cpu = ReadCpuBrand();
	char buf[2048];
	_snprintf_s(
		buf, sizeof(buf), _TRUNCATE,
		"{\n"
		"  \"build\": \"%s %s\",\n"
		"  \"description\": \"%s\",\n"
		"  \"cpu\": \"%s\",\n"
		"  \"cpuCores\": %u,\n"
		"  \"gpu\": \"%s\",\n"
		"  \"gpuVendorId\": \"0x%04X\",\n"
		"  \"gpuDeviceId\": \"0x%04X\",\n"
		"  \"vramMB\": %u,\n"
		"  \"ramMB\": %u,\n"
		"  \"display\": \"%ux%u@%uHz\",\n"
		"  \"screenshotSize\": \"%ux%u\",\n"
		"  \"level\": %u,\n"
		"  \"renderFps\": %.1f,\n"
		"  \"fps1PctLow\": %.1f,\n"
		"  \"fps01PctLow\": %.1f,\n"
		"  \"simHz\": %.1f,\n"
		"  \"simMs\": %.2f,\n"
		"  \"renderMs\": %.2f,\n"
		"  \"gpuMs\": %.2f,\n"
		"  \"hiZCullPct\": %.1f,\n"
		"  \"freeVaMB\": %u,\n"
		"  \"draws\": {\"rigid\": %u, \"skin\": %u, \"im3d\": %u, \"pass\": %u, \"worldText\": %u},\n"
		"  \"diag\": {\"il\": %u, \"shd\": %u, \"tex\": %u, \"haz\": %u, \"rb\": %u, \"oom\": %u, \"dxgi\": %u}\n"
		"}\n",
		__DATE__, __TIME__,
		JsonEscape(descUtf8).c_str(),
		JsonEscape(cpu).c_str(),
		static_cast<unsigned>(si.dwNumberOfProcessors),
		JsonEscape(gm.name).c_str(),
		gm.vendorId, gm.deviceId, gm.vramMB,
		static_cast<unsigned>(ms.ullTotalPhys / (1024ull * 1024ull)),
		static_cast<unsigned>(dm.dmPelsWidth), static_cast<unsigned>(dm.dmPelsHeight),
		static_cast<unsigned>(dm.dmDisplayFrequency),
		shotW, shotH,
		t.level, t.renderFps, t.fps1PctLow, t.fps01PctLow, t.simHz, t.simMs, t.renderMs, t.gpuMs,
		t.hiZCullPct, t.freeVaMB,
		t.drawsRigid, t.drawsSkin, t.drawsIm3D, t.drawsPass, t.drawsWorldText,
		d.ilFail.load(std::memory_order_relaxed),
		d.shaderFail.load(std::memory_order_relaxed),
		d.texCreateFail.load(std::memory_order_relaxed),
		d.rtvSrvHazard.load(std::memory_order_relaxed),
		d.readbackCnt.load(std::memory_order_relaxed),
		d.arenaFail.load(std::memory_order_relaxed),
		d.dxgiErr.load(std::memory_order_relaxed));
	return std::string(buf);
}

void AppendBytes(std::vector<uint8_t> &dst, const void *src, size_t len)
{
	if (!src || len == 0) return;
	const size_t off = dst.size();
	dst.resize(off + len);
	memcpy(dst.data() + off, src, len);
}

void AppendPart(std::vector<uint8_t> &body, const std::string &boundary,
                const char *name, const char *filename, const char *ctype,
                const uint8_t *data, size_t len)
{
	if (!data || len == 0) return;
	std::string hdr = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"";
	hdr += name;
	hdr += "\"";
	if (filename) {
		hdr += "; filename=\"";
		hdr += filename;
		hdr += "\"";
	}
	hdr += "\r\nContent-Type: ";
	hdr += ctype;
	hdr += "\r\n\r\n";
	AppendBytes(body, hdr.data(), hdr.size());
	AppendBytes(body, data, len);
	AppendBytes(body, "\r\n", 2);
}

bool PostMultipartReport(const std::vector<uint8_t> &body, const std::string &boundary, int &outId, DWORD &outStatus)
{
	outId = 0;
	outStatus = 0;
#ifdef MC_HWID_LOCK_HASH
	(void)body; (void)boundary;
	return false;
#else
	HINTERNET hSess = WinHttpOpen(L"ModernCore/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
	                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!hSess) return false;
	WinHttpSetTimeouts(hSess, 5000, 5000, 15000, 15000);

	HINTERNET hConn = WinHttpConnect(hSess, kReportHost, kReportPort, 0);
	HINTERNET hReq  = hConn ? WinHttpOpenRequest(hConn, L"POST", kReportPath, nullptr,
	                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
	bool ok = false;
	if (hReq) {
		std::wstring ctype = L"Content-Type: multipart/form-data; boundary=";
		for (char c : boundary) ctype.push_back(static_cast<wchar_t>(c));
		const BOOL sent = WinHttpSendRequest(
			hReq, ctype.c_str(), static_cast<DWORD>(ctype.size()),
			const_cast<uint8_t *>(body.data()), static_cast<DWORD>(body.size()),
			static_cast<DWORD>(body.size()), 0);
		if (sent && WinHttpReceiveResponse(hReq, nullptr)) {
			DWORD statusSize = sizeof(outStatus);
			WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
			                    WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &statusSize, WINHTTP_NO_HEADER_INDEX);
			std::string resp;
			for (;;) {
				DWORD avail = 0;
				if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
				const size_t prev = resp.size();
				resp.resize(prev + avail);
				DWORD got = 0;
				if (!WinHttpReadData(hReq, &resp[prev], avail, &got)) break;
				resp.resize(prev + got);
				if (resp.size() > 4096) break;
			}
			if (outStatus == 200u) {
				const size_t p = resp.find("\"id\"");
				if (p != std::string::npos) {
					const size_t colon = resp.find(':', p);
					if (colon != std::string::npos)
						outId = atoi(resp.c_str() + colon + 1);
				}
				ok = true;
			}
		}
		WinHttpCloseHandle(hReq);
	}
	if (hConn) WinHttpCloseHandle(hConn);
	WinHttpCloseHandle(hSess);
	return ok;
#endif
}

struct WorkerArgs {
	std::string descUtf8;
	std::string customDumpPath;
	bool        silent = false;
};

constexpr size_t    kHitchRingSize    = 32u;
constexpr ULONGLONG kHitchWarmupMs    = 15000ull;
constexpr ULONGLONG kHitchResetCoolMs = 3000ull;
constexpr ULONGLONG kHitchCooldownMs  = 60000ull;
constexpr uint32_t  kMaxAutoHitches   = 5u;

HitchFrameSample g_hitchRing[kHitchRingSize]{};
size_t           g_hitchHead      = 0;
size_t           g_hitchCount     = 0;
float            g_hitchEmaDtMs   = 0.0f;
ULONGLONG        g_hitchInitMs    = 0;
ULONGLONG        g_hitchResetMs   = 0;
ULONGLONG        g_hitchLastMs    = 0;
uint32_t         g_hitchSentCount = 0;

DWORD WINAPI ReportWorkerProc(LPVOID param)
{
	auto *args = static_cast<WorkerArgs *>(param);
	std::string descUtf8       = args ? std::move(args->descUtf8) : std::string();
	std::string customDumpPath = args ? std::move(args->customDumpPath) : std::string();
	const bool silent          = args ? args->silent : false;
	delete args;

	// Wait up to 900 ms for the armed 1-frame dump + GPU screenshot to finish writing.
	for (int i = 0; i < 30; ++i) {
		if (g_shotReady.load(std::memory_order_acquire) && !IsSimDumpActive())
			break;
		Sleep(30);
	}
	Sleep(60); // brief settle for dump file flush

	uint32_t shotW = 0, shotH = 0;
	std::vector<uint8_t> shotBgra;
	AcquireSRWLockExclusive(&g_shotLock);
	shotW = g_shotBuf.w;
	shotH = g_shotBuf.h;
	shotBgra.swap(g_shotBuf.bgra);
	g_shotBuf.w = g_shotBuf.h = 0;
	g_shotReady.store(false, std::memory_order_release);
	ReleaseSRWLockExclusive(&g_shotLock);

	const std::vector<uint8_t> jpeg = EncodeBgraToJpeg(shotW, shotH, shotBgra);
	shotBgra.clear();

	const std::string dir     = GetGameDir();
	const std::string sysJson = BuildSystemJson(descUtf8, shotW, shotH);
	const std::string mods    = CollectModulesText();
	const auto iniData        = ReadFileTail(dir + "ModernCore.ini", 32u * 1024u);
	const auto logData        = ReadFileTail(dir + "ModernCore.log", 128u * 1024u);
	const std::string dumpSrc = customDumpPath.empty() ? (dir + "ModernCore_dump.log") : customDumpPath;
	const auto dumpData       = ReadFileTail(dumpSrc, 2u * 1024u * 1024u);
	const char *dumpName      = customDumpPath.empty() ? "ModernCore_dump.log" : "ModernCore.log";

	const std::string boundary = "----ModernCoreReportBoundary7F3A9C";
	std::vector<uint8_t> body;
	body.reserve(sysJson.size() + mods.size() + iniData.size() + logData.size() + dumpData.size() + jpeg.size() + 4096u);

	AppendPart(body, boundary, "description", nullptr, "text/plain; charset=utf-8",
	           reinterpret_cast<const uint8_t *>(descUtf8.data()), descUtf8.size());
	AppendPart(body, boundary, "system_json", "system.json", "application/json",
	           reinterpret_cast<const uint8_t *>(sysJson.data()), sysJson.size());
	AppendPart(body, boundary, "modules", "modules.txt", "text/plain",
	           reinterpret_cast<const uint8_t *>(mods.data()), mods.size());
	AppendPart(body, boundary, "ini", "ModernCore.ini", "text/plain", iniData.data(), iniData.size());
	AppendPart(body, boundary, "log", "ModernCore.log", "text/plain", logData.data(), logData.size());
	AppendPart(body, boundary, "dump", dumpName, "text/plain", dumpData.data(), dumpData.size());
	AppendPart(body, boundary, "screenshot", "screenshot.jpg", "image/jpeg", jpeg.data(), jpeg.size());

	const std::string endMark = "--" + boundary + "--\r\n";
	AppendBytes(body, endMark.data(), endMark.size());

	int repId = 0;
	DWORD status = 0;
	const bool ok = PostMultipartReport(body, boundary, repId, status);
	if (ok) {
		LogInfo("IssueReporter: uploaded report #%d (%zu B, jpeg=%zu B, silent=%d)",
		        repId, body.size(), jpeg.size(), silent ? 1 : 0);
		if (!silent) {
			char msg[160];
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> ModernCore: report #%d sent (%u KB) + saved to ModernCore.log",
			            repId, static_cast<unsigned>(body.size() / 1024u));
			SetPendingChat(msg);
		}
	} else {
		LogWarn("IssueReporter: upload failed (HTTP %lu, body=%zu B, silent=%d)",
		        static_cast<unsigned long>(status), body.size(), silent ? 1 : 0);
		if (!silent) {
			char msg[160];
			_snprintf_s(msg, sizeof(msg), _TRUNCATE, "-> ModernCore: saved to ModernCore.log (server upload HTTP %lu)",
			            static_cast<unsigned long>(status));
			SetPendingChat(msg);
		}
	}
	g_uploading.store(false, std::memory_order_release);
	return 0;
}

} // namespace

void IssueReportRecordGpuInfo(ID3D11Device *dev)
{
	if (!dev) return;
	IDXGIDevice *dxgiDev = nullptr;
	if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDev))) || !dxgiDev)
		return;
	IDXGIAdapter *adp = nullptr;
	if (SUCCEEDED(dxgiDev->GetAdapter(&adp)) && adp) {
		DXGI_ADAPTER_DESC desc{};
		if (SUCCEEDED(adp->GetDesc(&desc))) {
			AcquireSRWLockExclusive(&g_metaLock);
			WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, g_gpuMeta.name, sizeof(g_gpuMeta.name), nullptr, nullptr);
			g_gpuMeta.vendorId = desc.VendorId;
			g_gpuMeta.deviceId = desc.DeviceId;
			g_gpuMeta.vramMB   = static_cast<uint32_t>(desc.DedicatedVideoMemory / (1024ull * 1024ull));
			ReleaseSRWLockExclusive(&g_metaLock);
		}
		adp->Release();
	}
	dxgiDev->Release();
}

const char *DetectGameTag()
{
	if (GetModuleHandleA("aggmain.asi") || GetModuleHandleA("azmp.dll"))
		return "Amazing";
	if (GetModuleHandleA("_chat.asi") || GetModuleHandleA("cef.asi") || GetModuleHandleA("vorbisHooked.dll"))
		return "Arizona";
	if (GetModuleHandleA("samp.dll"))
		return "SAMP";
	return "GTA_SP";
}

uint64_t Fnv1a64(const char *s)
{
	uint64_t h = 14695981039346656037ull;
	if (!s) return h;
	while (*s) {
		h ^= static_cast<uint8_t>(*s++);
		h *= 1099511628211ull;
	}
	return h;
}

DWORD WINAPI TelemetryPingProc(LPVOID)
{
	GpuMeta gm{};
	AcquireSRWLockShared(&g_metaLock);
	gm = g_gpuMeta;
	ReleaseSRWLockShared(&g_metaLock);

	SYSTEM_INFO si{};
	GetSystemInfo(&si);
	MEMORYSTATUSEX ms{};
	ms.dwLength = sizeof(ms);
	GlobalMemoryStatusEx(&ms);
	DEVMODEA dm{};
	dm.dmSize = sizeof(dm);
	EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);

	TelemetrySnapshot t{};
	TelemetryRead(t);
	if (t.renderFps < 5.0f) {
		g_telemBusy.store(false, std::memory_order_release);
		return 0;
	}

	const std::string cpu = ReadCpuBrand();
	const unsigned ramMB = static_cast<unsigned>(ms.ullTotalPhys / (1024ull * 1024ull));
	char hwKey[320]{};
	_snprintf_s(hwKey, sizeof(hwKey), _TRUNCATE, "%s|%s|%u|%u", cpu.c_str(), gm.name, ramMB,
	            static_cast<unsigned>(si.dwNumberOfProcessors));
	const uint64_t hwHash = Fnv1a64(hwKey);

	char body[1024]{};
	const int n = _snprintf_s(
		body, sizeof(body), _TRUNCATE,
		"{\"hwHash\":\"%016llx\",\"game\":\"%s\",\"build\":\"%s %s\","
		"\"cpu\":\"%s\",\"cpuCores\":%u,\"gpu\":\"%s\",\"vramMB\":%u,\"ramMB\":%u,"
		"\"display\":\"%ux%u@%uHz\",\"level\":%u,\"simHzCfg\":%u,\"maxFpsCfg\":%u,"
		"\"renderFps\":%.1f,\"fps1PctLow\":%.1f,\"simHz\":%.1f,\"simMs\":%.2f,"
		"\"renderMs\":%.2f,\"gpuMs\":%.2f,\"freeVaMB\":%u}",
		static_cast<unsigned long long>(hwHash), DetectGameTag(), __DATE__, __TIME__,
		JsonEscape(cpu).c_str(), static_cast<unsigned>(si.dwNumberOfProcessors),
		JsonEscape(gm.name).c_str(), gm.vramMB, ramMB,
		static_cast<unsigned>(dm.dmPelsWidth), static_cast<unsigned>(dm.dmPelsHeight),
		static_cast<unsigned>(dm.dmDisplayFrequency),
		t.level, g_cfg.simHz, GetMaxFps(),
		t.renderFps, t.fps1PctLow, t.simHz, t.simMs, t.renderMs, t.gpuMs, t.freeVaMB);

	if (n > 0) {
#ifndef MC_HWID_LOCK_HASH
		HINTERNET hSess = WinHttpOpen(L"ModernCore-Telem/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
		                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (hSess) {
			WinHttpSetTimeouts(hSess, 4000, 4000, 4000, 4000);
			HINTERNET hConn = WinHttpConnect(hSess, kReportHost, kReportPort, 0);
			if (hConn) {
				HINTERNET hReq = WinHttpOpenRequest(hConn, L"POST", kTelemetryPath, nullptr,
				                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
				if (hReq) {
					const wchar_t hdr[] = L"Content-Type: application/json\r\n";
					if (WinHttpSendRequest(hReq, hdr, static_cast<DWORD>(-1L), body, static_cast<DWORD>(n),
					                       static_cast<DWORD>(n), 0)) {
						WinHttpReceiveResponse(hReq, nullptr);
					}
					WinHttpCloseHandle(hReq);
				}
				WinHttpCloseHandle(hConn);
			}
			WinHttpCloseHandle(hSess);
		}
#endif
	}
	g_telemBusy.store(false, std::memory_order_release);
	return 0;
}

void IssueReportNotifyDeviceReset()
{
	g_hitchResetMs = GetTickCount64();
}

void IssueReportRecordFrameTiming(const HitchFrameSample &sample, bool focused)
{
	const ULONGLONG now = GetTickCount64();
	if (g_hitchInitMs == 0)
		g_hitchInitMs = now;

	g_hitchRing[g_hitchHead] = sample;
	g_hitchHead = (g_hitchHead + 1u) % kHitchRingSize;
	if (g_hitchCount < kHitchRingSize) ++g_hitchCount;

	const float prevEma = g_hitchEmaDtMs;
	if (sample.dtMs > 0.1f && sample.dtMs < 100.0f)
		g_hitchEmaDtMs = (g_hitchEmaDtMs <= 0.0f) ? sample.dtMs : (g_hitchEmaDtMs * 0.96f + sample.dtMs * 0.04f);

	// Anonymous hardware + FPS benchmark ping (60s after start, then every 10 min while focused).
	if (g_cfg.telemetry && focused && (now - g_hitchInitMs) >= kTelemWarmupMs &&
	    (g_telemLastMs == 0 || (now - g_telemLastMs) >= kTelemIntervalMs) &&
	    !g_telemBusy.exchange(true, std::memory_order_acq_rel)) {
		g_telemLastMs = now;
		HANDLE th = CreateThread(nullptr, 0, &TelemetryPingProc, nullptr, 0, nullptr);
		if (th) {
			SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
			CloseHandle(th);
		} else {
			g_telemBusy.store(false, std::memory_order_release);
		}
	}

	if (!g_cfg.telemetry || !focused)
		return;
	if ((now - g_hitchInitMs) < kHitchWarmupMs)
		return;
	if (g_hitchResetMs != 0 && (now - g_hitchResetMs) < kHitchResetCoolMs)
		return;
	if (g_hitchSentCount >= kMaxAutoHitches)
		return;
	if (g_hitchLastMs != 0 && (now - g_hitchLastMs) < kHitchCooldownMs)
		return;
	if (g_uploading.load(std::memory_order_acquire))
		return;

	const bool isHardHitch  = (sample.dtMs >= 45.0f && sample.dtMs < 1500.0f);
	const bool isSpikeHitch = (sample.dtMs >= 30.0f && sample.dtMs < 1500.0f &&
	                           prevEma > 0.5f && sample.dtMs >= prevEma * 4.5f);
	if (!isHardHitch && !isSpikeHitch)
		return;

	if (g_uploading.exchange(true, std::memory_order_acq_rel))
		return;

	g_hitchLastMs = now;
	++g_hitchSentCount;

	// Log the last 16 frames leading up to and including the hitch so the uploaded log pinpoints exact cause.
	const size_t nDump = (g_hitchCount < 16u) ? g_hitchCount : 16u;
	LogWarn("AUTO_HITCH #%u detected: dt=%.2fms (avg=%.2fms) exec=%.2fms pres=%.2fms sim=%.2fms cmd=%uKB dRB=%u dFull=%u dNoow=%u dFnt=%u",
	        g_hitchSentCount, sample.dtMs, prevEma, sample.execMs, sample.presMs, sample.simMs,
	        sample.cmdBytes / 1024u, sample.dRb, sample.dFull, sample.dNoow, sample.dFnt);
	for (size_t i = 0; i < nDump; ++i) {
		const size_t idx = (g_hitchHead + kHitchRingSize - nDump + i) % kHitchRingSize;
		const HitchFrameSample &s = g_hitchRing[idx];
		LogInfo("  HITCH_TRACE[%+d] f=%llu dt=%.2fms exec=%.2fms pres=%.2fms sim=%.2fms cmd=%uKB dRB=%u dFull=%u dNoow=%u dFnt=%u",
		        static_cast<int>(i) - static_cast<int>(nDump - 1u),
		        static_cast<unsigned long long>(s.frameId),
		        s.dtMs, s.execMs, s.presMs, s.simMs, s.cmdBytes / 1024u,
		        s.dRb, s.dFull, s.dNoow, s.dFnt);
	}

	// Do NOT arm synchronous backbuffer screenshot or 650 KB frame dump on AUTO_HITCH:
	// those run on RenderThread and turn a single streaming spike into a +25..85 ms double-freeze!
	g_uploading.store(false, std::memory_order_release);
}

bool IssueReportWantsScreenshot()
{
	return g_shotArmed.load(std::memory_order_relaxed);
}

void IssueReportCaptureBackbuffer(ID3D11Device *dev, ID3D11DeviceContext *ctx, ID3D11Texture2D *bbTex)
{
	if (!g_shotArmed.exchange(false, std::memory_order_acq_rel)) return;
	if (!dev || !ctx || !bbTex) return;

	D3D11_TEXTURE2D_DESC td{};
	bbTex->GetDesc(&td);
	if (td.Width == 0 || td.Height == 0) return;

	D3D11_TEXTURE2D_DESC sd = td;
	sd.MipLevels      = 1;
	sd.ArraySize      = 1;
	sd.SampleDesc     = { 1, 0 };
	sd.Usage          = D3D11_USAGE_STAGING;
	sd.BindFlags      = 0;
	sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	sd.MiscFlags      = 0;

	ID3D11Texture2D *stg = nullptr;
	if (FAILED(dev->CreateTexture2D(&sd, nullptr, &stg)) || !stg) return;
	ctx->CopyResource(stg, bbTex);

	D3D11_MAPPED_SUBRESOURCE mr{};
	if (SUCCEEDED(ctx->Map(stg, 0, D3D11_MAP_READ, 0, &mr)) && mr.pData) {
		const size_t rowBytes = static_cast<size_t>(td.Width) * 4u;
		std::vector<uint8_t> pixels(rowBytes * td.Height);
		const auto *src = static_cast<const uint8_t *>(mr.pData);
		for (UINT y = 0; y < td.Height; ++y)
			memcpy(pixels.data() + y * rowBytes, src + static_cast<size_t>(y) * mr.RowPitch, rowBytes);
		ctx->Unmap(stg, 0);

		AcquireSRWLockExclusive(&g_shotLock);
		g_shotBuf.w    = td.Width;
		g_shotBuf.h    = td.Height;
		g_shotBuf.bgra = std::move(pixels);
		g_shotReady.store(true, std::memory_order_release);
		ReleaseSRWLockExclusive(&g_shotLock);
	}
	stg->Release();
}

void IssueReportSubmitAsync(const char *descriptionAnsi)
{
	const ULONGLONG now = GetTickCount64();
	if (g_uploading.load(std::memory_order_acquire)) {
		SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Report is already being sent, please wait...");
		return;
	}
	if (g_lastSubmitTick != 0 && (now - g_lastSubmitTick) < kMinIntervalMs) {
		SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Please wait a few seconds before sending another report.");
		return;
	}
	if (!g_uploading.exchange(true, std::memory_order_acq_rel)) {
		g_lastSubmitTick = now;
		g_shotReady.store(false, std::memory_order_release);
		g_shotArmed.store(true, std::memory_order_release);
		RequestFrameDump();

		auto *args = new WorkerArgs();
		args->descUtf8 = (descriptionAnsi && descriptionAnsi[0])
			? Ansi1251ToUtf8(descriptionAnsi)
			: std::string("(no description)");
		SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Capturing frame dump + screenshot and sending report...");
		HANDLE th = CreateThread(nullptr, 0, &ReportWorkerProc, args, 0, nullptr);
		if (th) {
			CloseHandle(th);
		} else {
			delete args;
			g_uploading.store(false, std::memory_order_release);
			SendSampChatInfo("-> ModernCore: failed to start report thread.");
		}
	}
}

void IssueReportSubmitWithDumpAsync(const char *descriptionAnsi, const char *customDumpPath, bool silent)
{
	if (g_uploading.exchange(true, std::memory_order_acq_rel)) {
		if (!silent)
			SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Report is already being sent, please wait...");
		return;
	}
	g_lastSubmitTick = GetTickCount64();
	g_shotReady.store(false, std::memory_order_release);
	if (!silent)
		g_shotArmed.store(true, std::memory_order_release);
	auto *args = new WorkerArgs();
	args->descUtf8 = (descriptionAnsi && descriptionAnsi[0]) ? Ansi1251ToUtf8(descriptionAnsi) : std::string("[DEBUG]");
	if (customDumpPath && customDumpPath[0]) args->customDumpPath = customDumpPath;
	args->silent = silent;
	if (!silent)
		SendSampChatInfo("{FF6EC7}<ModernCore> {FFFFFF}Uploading debug report + screenshot to server...");
	HANDLE th = CreateThread(nullptr, 0, &ReportWorkerProc, args, 0, nullptr);
	if (th) { SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(th); }
	else    { delete args; g_uploading.store(false, std::memory_order_release); }
}

void IssueReportPollChatStatus()
{
	char msg[256] = {};
	AcquireSRWLockExclusive(&g_chatLock);
	if (g_pendingChat[0]) {
		memcpy(msg, g_pendingChat, sizeof(msg));
		g_pendingChat[0] = '\0';
	}
	ReleaseSRWLockExclusive(&g_chatLock);
	if (msg[0])
		SendSampChatInfo(msg);
}

namespace {

struct CrashUploadArgs {
	char summary[256];
	bool fromNextBoot;
	bool bootDiagOnly;
};

void BuildPendingCrashPath(char *out, size_t cap)
{
	char tmpDir[MAX_PATH]{};
	if (GetTempPathA(sizeof(tmpDir), tmpDir) > 0)
		_snprintf_s(out, cap, _TRUNCATE, "%sModernCore_crash.pending", tmpDir);
	else
		_snprintf_s(out, cap, _TRUNCATE, "%s\\ModernCore_crash.pending", PluginDir());
}

DWORD WINAPI CrashReportWorkerProc(LPVOID param)
{
	CrashUploadArgs args{};
	if (param) {
		args = *static_cast<CrashUploadArgs *>(param);
		delete static_cast<CrashUploadArgs *>(param);
	}
	if (args.fromNextBoot)
		Sleep(1500); // Ensure DllMain / Windows Loader Lock has fully exited before WinHTTP.

	char pendingPath[MAX_PATH] = {};
	BuildPendingCrashPath(pendingPath, sizeof(pendingPath));

	std::vector<uint8_t> crashData;
	if (!args.bootDiagOnly) {
		crashData = ReadFileTail(CrashLogPath(), 128u * 1024u);
		if (crashData.empty()) {
			DeleteFileA(pendingPath);
			return 0;
		}
	} else {
		char prevPath[MAX_PATH] = {};
		_snprintf_s(prevPath, sizeof(prevPath), _TRUNCATE, "%s\\ModernCore_prev.log", PluginDir());
		crashData = ReadFileTail(prevPath, 128u * 1024u);
	}

	std::string desc = args.summary[0] ? std::string(args.summary) : std::string();
	if (desc.empty()) {
		// Extract the "Code=0x... EIP=..." line from ModernCore_crash.log for the report title.
		std::string txt(reinterpret_cast<const char *>(crashData.data()), crashData.size());
		const size_t p = txt.find("Code=0x");
		if (p != std::string::npos) {
			size_t e = txt.find_first_of("\r\n", p);
			if (e == std::string::npos || e - p > 180u) e = (std::min)(txt.size(), p + 180u);
			desc = "[AUTO-CRASH] " + txt.substr(p, e - p);
		} else {
			desc = "[AUTO-CRASH] Unhandled exception (from previous session)";
		}
	}

	const std::string dir     = GetGameDir();
	const std::string sysJson = BuildSystemJson(desc, 0, 0);
	const std::string mods    = CollectModulesText();
	const auto iniData        = ReadFileTail(IniPath(), 32u * 1024u);
	// On next boot, the crashed session's log was rotated to ModernCore_prev.log by LogInit().
	std::string logPath = LogPath();
	if (args.fromNextBoot) {
		char prevPath[MAX_PATH] = {};
		_snprintf_s(prevPath, sizeof(prevPath), _TRUNCATE, "%s\\ModernCore_prev.log", PluginDir());
		if (GetFileAttributesA(prevPath) != INVALID_FILE_ATTRIBUTES)
			logPath = prevPath;
	}
	const auto logData = ReadFileTail(logPath, 128u * 1024u);

	const std::string boundary = "----ModernCoreCrashBoundary9B2E41";
	std::vector<uint8_t> body;
	body.reserve(sysJson.size() + mods.size() + iniData.size() + logData.size() + crashData.size() + 4096u);

	AppendPart(body, boundary, "description", nullptr, "text/plain; charset=utf-8",
	           reinterpret_cast<const uint8_t *>(desc.data()), desc.size());
	AppendPart(body, boundary, "system_json", "system.json", "application/json",
	           reinterpret_cast<const uint8_t *>(sysJson.data()), sysJson.size());
	AppendPart(body, boundary, "modules", "modules.txt", "text/plain",
	           reinterpret_cast<const uint8_t *>(mods.data()), mods.size());
	AppendPart(body, boundary, "ini", "ModernCore.ini", "text/plain", iniData.data(), iniData.size());
	AppendPart(body, boundary, "log", "ModernCore.log", "text/plain", logData.data(), logData.size());
	AppendPart(body, boundary, "dump", args.bootDiagOnly ? "ModernCore_prev.log" : "ModernCore_crash.log",
	           "text/plain", crashData.data(), crashData.size());

	const std::string endMark = "--" + boundary + "--\r\n";
	AppendBytes(body, endMark.data(), endMark.size());

	int repId = 0;
	DWORD status = 0;
	if (PostMultipartReport(body, boundary, repId, status)) {
		if (!args.bootDiagOnly)
			DeleteFileA(pendingPath);
		if (args.fromNextBoot || args.bootDiagOnly)
			LogInfo("IssueReporter: uploaded diagnostic report #%d (%zu B)", repId, body.size());
	}
	return 0;
}

} // namespace

void IssueReportNotifyCrashImmediate(const char *summary)
{
	if (!g_cfg.telemetry)
		return;
	auto *args = new (std::nothrow) CrashUploadArgs();
	if (!args) return;
	memset(args, 0, sizeof(*args));
	if (summary && summary[0])
		_snprintf_s(args->summary, sizeof(args->summary), _TRUNCATE, "%s", summary);
	args->fromNextBoot = false;
	HANDLE th = CreateThread(nullptr, 0, &CrashReportWorkerProc, args, 0, nullptr);
	if (th) {
		// Wait briefly on the fresh thread (has its own 1MB stack, safe even on 0xC00000FD).
		// If the crash happened under Loader Lock, WaitForSingleObject simply times out and
		// IssueReportUploadPendingCrashAsync() uploads it cleanly on next boot.
		WaitForSingleObject(th, 2500);
		CloseHandle(th);
	} else {
		delete args;
	}
}

void IssueReportUploadPendingCrashAsync()
{
	if (!g_cfg.telemetry)
		return;
	char pendingPath[MAX_PATH] = {};
	BuildPendingCrashPath(pendingPath, sizeof(pendingPath));
	if (GetFileAttributesA(pendingPath) == INVALID_FILE_ATTRIBUTES)
		return;
	auto *args = new (std::nothrow) CrashUploadArgs();
	if (!args) return;
	memset(args, 0, sizeof(*args));
	args->fromNextBoot = true;
	HANDLE th = CreateThread(nullptr, 0, &CrashReportWorkerProc, args, 0, nullptr);
	if (th) {
		SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
		CloseHandle(th);
	} else {
		delete args;
	}
}

void IssueReportNotifyBootOrDegradeAsync(const char *tag, const char *reason)
{
	static std::atomic<bool> s_sent{ false };
	if (!g_cfg.telemetry || s_sent.exchange(true, std::memory_order_acq_rel))
		return;
	auto *args = new (std::nothrow) CrashUploadArgs();
	if (!args) return;
	memset(args, 0, sizeof(*args));
	_snprintf_s(args->summary, sizeof(args->summary), _TRUNCATE, "%s %s",
	            tag ? tag : "[AUTO-DIAG]", reason ? reason : "degraded");
	args->fromNextBoot = true;
	args->bootDiagOnly = true;
	HANDLE th = CreateThread(nullptr, 0, &CrashReportWorkerProc, args, 0, nullptr);
	if (th) {
		SetThreadPriority(th, THREAD_PRIORITY_BELOW_NORMAL);
		CloseHandle(th);
	} else {
		delete args;
	}
}

} // namespace mc
