// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <d3d9.h>
#include <stdint.h>
#include <windows.h>

namespace mc::gfx {

// One display output as the kernel names it.
struct ScanlineOutput {
	UINT adapter = 0u, source = 0u;
};

struct ScanlineApi {
	bool (*open)(HMONITOR monitor, ScanlineOutput &out);
	bool (*read)(const ScanlineOutput &output, D3DRASTER_STATUS &out);
	void (*close)(const ScanlineOutput &output);
};

// Direct3D 11 has no raster query, but the kernel call below it works for any monitor.
inline const ScanlineApi &SystemScanlineApi()
{
	// d3dkmthk.h is not part of a plain Windows SDK setup, so the three structures are repeated here.
	struct OpenAdapter { HDC dc; UINT adapter; LUID luid; UINT source; };
	struct GetScanLine { UINT adapter, source; BOOLEAN inVBlank; UINT line; };
	struct CloseAdapter { UINT adapter; };
	struct Fns {
		LONG(APIENTRY *open)(OpenAdapter *) = nullptr;
		LONG(APIENTRY *read)(GetScanLine *) = nullptr;
		LONG(APIENTRY *close)(const CloseAdapter *) = nullptr;
	};
	static const Fns s_fns = [] {
		Fns f{};
		if (const HMODULE gdi = GetModuleHandleW(L"gdi32.dll")) {
			f.open  = reinterpret_cast<decltype(f.open)>(reinterpret_cast<void *>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc")));
			f.read  = reinterpret_cast<decltype(f.read)>(reinterpret_cast<void *>(GetProcAddress(gdi, "D3DKMTGetScanLine")));
			f.close = reinterpret_cast<decltype(f.close)>(reinterpret_cast<void *>(GetProcAddress(gdi, "D3DKMTCloseAdapter")));
		}
		return f;
	}();
	static const ScanlineApi s_api{
		[](HMONITOR monitor, ScanlineOutput &out) {
			MONITORINFOEXW info{};
			info.cbSize = sizeof(info);
			if (!s_fns.open || !s_fns.read || !s_fns.close || !GetMonitorInfoW(monitor, &info)) return false;
			OpenAdapter args{};
			args.dc = CreateDCW(nullptr, info.szDevice, nullptr, nullptr);
			if (!args.dc) return false;
			const LONG status = s_fns.open(&args);
			DeleteDC(args.dc);
			if (status < 0) return false;
			out = { args.adapter, args.source };
			return true;
		},
		[](const ScanlineOutput &output, D3DRASTER_STATUS &out) {
			GetScanLine args{ output.adapter, output.source, FALSE, 0u };
			if (s_fns.read(&args) < 0) return false;
			out.InVBlank = args.inVBlank ? TRUE : FALSE;
			out.ScanLine = args.inVBlank ? 0u : args.line; // As IDirect3DDevice9::GetRasterStatus documents it.
			return true;
		},
		[](const ScanlineOutput &output) {
			const CloseAdapter args{ output.adapter };
			s_fns.close(&args);
		},
	};
	return s_api;
}

// The beam position of the monitor that shows the window. Every device has its own.
class ScanlineReader {
public:
	explicit ScanlineReader(const ScanlineApi &api = SystemScanlineApi()) : m_api(&api) {}
	~ScanlineReader() { Close(); }
	ScanlineReader(const ScanlineReader &) = delete;
	ScanlineReader &operator=(const ScanlineReader &) = delete;

	// On failure the status still reads as VBlank, which ends loops that ignore the result.
	HRESULT Read(HWND hwnd, D3DRASTER_STATUS &out)
	{
		const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
		if (m_open && monitor == m_monitor && m_api->read(m_output, out)) return D3D_OK;
		// A failed open is remembered, so polling an unsupported output stays cheap.
		if (m_open || monitor != m_monitor || !m_tried) {
			Close();
			m_tried   = true;
			m_monitor = monitor;
			m_open    = m_api->open(monitor, m_output);
			if (m_open && m_api->read(m_output, out)) return D3D_OK;
			Close();
		}
		out.InVBlank = TRUE;
		out.ScanLine = 0u;
		return D3DERR_INVALIDCALL;
	}

	void Reset() { Close(); m_tried = false; } // The display mode may have changed.

private:
	void Close()
	{
		if (m_open) m_api->close(m_output);
		m_open = false;
	}

	const ScanlineApi *m_api;
	ScanlineOutput     m_output{};
	HMONITOR           m_monitor = nullptr;
	bool               m_open = false, m_tried = false;
};

} // namespace mc::gfx
