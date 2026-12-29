// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma comment(lib, "build/obj/moderncore_test.lib")
#pragma comment(lib, "delayimp.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "psapi.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "winhttp.lib")
#include "core/telemetry.h"
#include "gfx/d3d11_cmd_stream.h"
#include <deque>
#include <cstdio>
#include <cmath>

// Drive the real submission window without a swapchain or a live game.
#include "gfx/d3d11_presenter.h"

using Presenter = mc::gfx::D3D11Presenter;

struct Update {
	using Member = void (Presenter::*)(float, float, int64_t, bool, HRESULT);
	friend Member Get(Update);
};
struct Focus {
	using Member = bool Presenter::*;
	friend Member Get(Focus);
};

template<class Tag, typename Tag::Member Ptr>
struct TestAccess {
	friend typename Tag::Member Get(Tag) { return Ptr; }
};
template struct TestAccess<Update, &Presenter::UpdateRenderFps>;
template struct TestAccess<Focus, &Presenter::m_cachedFocused>;

int main()
{
	static mc::gfx::D3D11Presenter p;
	int64_t now = 1;
	int errors = 0;
	p.*Get(Focus{}) = true;
	auto tick = [&](int us, HRESULT hr = S_OK) {
		now += us * 10LL;
		(p.*Get(Update{}))(0, 0, now, false, hr);
	};
	// An unsampled percentile is unknown, not 0 FPS, so an expectation of 0 here means NaN - and a
	// regression back to 0.0 has to fail rather than pass quietly.
	auto expect = [&](const char *label, float one, float tenth) {
		mc::TelemetrySnapshot t{};
		mc::TelemetryRead(t);
		const auto matches = [](float got, float want) {
			return (want <= 0.0f) ? std::isnan(got) : (std::fabs(got - want) < 0.01f);
		};
		if (matches(t.fps1PctLow, one) && matches(t.fps01PctLow, tenth)) return;
		std::printf("FAIL %s got %.3f/%.3f expected %s/%s\n", label, t.fps1PctLow, t.fps01PctLow,
		            one <= 0.0f ? "unknown" : "value", tenth <= 0.0f ? "unknown" : "value");
		++errors;
	};
	tick(0);
	for (int i = 0; i < 50; ++i) tick(10000);
	expect("50 frames", 0, 0);
	for (int i = 0; i < 50; ++i) tick(10000);
	expect("100 frames", 100, 0);
	for (int i = 0; i < 850; ++i) tick(10000);
	for (int i = 0; i < 48; ++i) tick(7500);
	tick(50000);
	tick(90000);
	expect("p999 is not the slowest frame", 100, 20);
	p.*Get(Focus{}) = false;
	for (int i = 0; i < 5; ++i) tick(100000);
	expect("background", 0, 0);
	p.*Get(Focus{}) = true;
	tick(400000);
	for (int i = 0; i < 10; ++i) tick(10000);
	expect("focus return", 0, 0);
	for (int i = 0; i < 90; ++i) tick(10000);
	tick(100000);
	expect("focus transition excluded", 100, 0);
	tick(500000, DXGI_STATUS_OCCLUDED);
	expect("occluded", 0, 0);
	tick(500000);
	for (int i = 0; i < 1005; ++i) tick(33334);
	expect("30 fps cap", 30, 30);
	p.NotifyDeactivated();
	p.NotifyActivated();
	tick(300000);
	tick(200000);
	expect("alt-tab without intermediate presents", 0, 0);
	for (int i = 0; i < 100; ++i) tick(10000);
	expect("refill", 100, 0);
	tick(500000);
	expect("long pause", 0, 0);
	if (errors) return 1;
	puts("Frame lows PASS");
	return 0;
}
