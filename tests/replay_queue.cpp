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
#include "core/config.h"
#include "gfx/d3d11_presenter.h"
#include <cstdio>

using namespace mc::gfx;

template<class Tag, auto member> struct Access {
	Access() { Tag::value = member; }
	static Access inst;
};
template<class Tag, auto member> Access<Tag, member> Access<Tag, member>::inst{};
struct Replay { inline static bool (D3D11Presenter::*value)(bool, bool){}; };
struct Slot { inline static int D3D11Presenter::*value{}; };
struct Color { inline static ID3D11ShaderResourceView *D3D11Presenter::*value{}; };
struct Target { inline static ID3D11RenderTargetView *D3D11Presenter::*value{}; };
struct Queue { inline static std::atomic<bool> D3D11Presenter::*value{}; };
struct Wake { inline static HANDLE D3D11Presenter::*value{}; };
struct Sync { inline static D3D11Presenter::SyncTaskFn D3D11Presenter::*value{}; };
struct Schedule { inline static PresentSchedule D3D11Presenter::*value{}; };
struct Executor { inline static D3D11Executor D3D11Presenter::*value{}; };
struct ReplayCount { inline static uint32_t D3D11Presenter::*value{}; };
template struct Access<Executor, &D3D11Presenter::m_exec>;
template struct Access<ReplayCount, &D3D11Presenter::m_replayExecForSim>;
template struct Access<Replay, &D3D11Presenter::ExecuteDecoupledReplay>;
template struct Access<Slot, &D3D11Presenter::m_replaySlot>;
template struct Access<Color, &D3D11Presenter::m_replayColorSrv>;
template struct Access<Target, &D3D11Presenter::m_replayMainRtv>;
template struct Access<Queue, &D3D11Presenter::m_hasPendingWork>;
template struct Access<Wake, &D3D11Presenter::m_evWake>;
template struct Access<Sync, &D3D11Presenter::m_syncFn>;
template struct Access<Schedule, &D3D11Presenter::m_presentSchedule>;

struct GpuCheck { inline static bool (D3D11Presenter::*value)(uint32_t, uint32_t, float){}; };
struct LastGpu { inline static float D3D11Presenter::*value{}; };
struct Poll { inline static void (D3D11Presenter::*value)(){}; };
struct Context { inline static ID3D11DeviceContext *D3D11Presenter::*value{}; };
struct Pending { inline static bool (D3D11Presenter::*value)[D3D11Presenter::kGpuQuerySlots]{}; };
template<int N> struct Queries { inline static ID3D11Query *(D3D11Presenter::*value)[D3D11Presenter::kGpuQuerySlots]{}; };
template struct Access<GpuCheck, &D3D11Presenter::UpdateGpuBoundNoReplay>;
template struct Access<LastGpu, &D3D11Presenter::m_lastGpuMs>;
template struct Access<Poll, &D3D11Presenter::PollGpuTimer>;
template struct Access<Context, &D3D11Presenter::m_ctx>;
template struct Access<Pending, &D3D11Presenter::m_tsIssued>;
template struct Access<Queries<0>, &D3D11Presenter::m_tsDisjoint>;
template struct Access<Queries<1>, &D3D11Presenter::m_tsStart>;
template struct Access<Queries<2>, &D3D11Presenter::m_tsEnd>;

static int views, failures;
static void Check(bool ok, const char *msg)
{
	if (!ok) { ++failures; std::printf("FAIL %s\n", msg); }
}

static void CheckGpuPressure(D3D11Presenter &p, ID3D11Device *dev)
{
	// A single replay is followed by 12 slow Sim frames with no replay slot pinned.
	p.*ReplayCount::value = 1u;
	p.*LastGpu::value = 16.5f;
	for (int i = 0; i <= 12; ++i)
		Check((p.*GpuCheck::value)(70, 0, 53.0f) == (i == 12), "old replay masked subsequent GPU pressure");
	// Keep the capped/lockstep policy intact and let the existing recovery window elapse.
	for (int i = 0; i < 12; ++i)
		Check((p.*GpuCheck::value)(70, 0, 72.0f) == (i < 11), "GPU pressure recovery window changed");
	p.*ReplayCount::value = 0u;
	p.*LastGpu::value = 0.0f;

	// Simulate a delayed sample still in flight when the writer wraps to slot zero.
	auto &ctx = p.*Context::value;
	dev->GetImmediateContext(&ctx);
	auto &disjoint = (p.*Queries<0>::value)[0];
	auto &start = (p.*Queries<1>::value)[0];
	auto &end = (p.*Queries<2>::value)[0];
	const D3D11_QUERY_DESC freq{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, ts{D3D11_QUERY_TIMESTAMP, 0};
	if (SUCCEEDED(dev->CreateQuery(&freq, &disjoint)) && SUCCEEDED(dev->CreateQuery(&ts, &start)) &&
	    SUCCEEDED(dev->CreateQuery(&ts, &end))) {
		ctx->Begin(disjoint);
		ctx->End(start);
		ctx->End(end);
		ctx->End(disjoint);
		ctx->Flush();
		auto &pending = (p.*Pending::value)[0];
		pending = true;
		for (int i = 0; i < 200 && pending; ++i) {
			(p.*Poll::value)();
			if (pending) Sleep(1);
		}
		Check(!pending, "GPU timer sample lost at writer wrap");
		pending = false;
	} else Check(false, "WARP timestamp creation failed");
	for (auto *q : {&disjoint, &start, &end}) {
		if (*q) (*q)->Release();
		*q = nullptr;
	}
	ctx->Release();
	ctx = nullptr;
	p.*LastGpu::value = 0.0f;
}

int main()
{
	static D3D11Presenter p;
	ID3D11Device *dev = nullptr;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
	                            D3D11_SDK_VERSION, &dev, nullptr, nullptr))) return 2;
	CheckGpuPressure(p, dev);
	D3D11_TEXTURE2D_DESC desc{1, 1, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
	                          D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
	ID3D11Texture2D *tex = nullptr;
	if (FAILED(dev->CreateTexture2D(&desc, nullptr, &tex)) ||
	    FAILED(dev->CreateShaderResourceView(tex, nullptr, &(p.*Color::value))) ||
	    FAILED(dev->CreateRenderTargetView(tex, nullptr, &(p.*Target::value)))) return 2;
	p.*Slot::value = 0;
	HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!wake) return 2;
	p.*Wake::value = wake;
	mc::g_cfg.cameraInterp = true;
	p.SetLiveViewProvider([](D3DMATRIX &, float &, float &, float &, int64_t, uint64_t) {
		++views;
		return false; // Stop before any drawing or presenting.
	});
	auto replay = [&](bool idle = false, bool shader = false) {
		views = 0;
		(p.*Replay::value)(idle, shader);
		return views;
	};
	mc::SetMaxFps(0, false);
	Check(replay() == 1, "free GPU time should allow interleaving");
	p.*Queue::value = true;
	Check(replay() == 1, "ordinary streaming work suppressed interleaved display");
	p.*Sync::value = [](void *, ID3D11Device *, ID3D11DeviceContext *) {};
	Check(replay() == 0, "interleaved replay overtook work queued during uploads");
	Check(replay(true) == 0, "idle replay overtook a newly queued readback");
	Check(replay(true, true) == 1, "later work blocked the head shader dependency");
	p.*Sync::value = nullptr;
	p.*Queue::value = false;

	// An auto-reset event distinguishes waiting from a nonblocking check without timing assertions.
	auto &schedule = p.*Schedule::value;
	mc::SetMaxFps(60, false);
	schedule.SetCap(60);
	LARGE_INTEGER now{}, freq{};
	QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&now);
	const auto deadline = now.QuadPart + freq.QuadPart;
	schedule.nextQpc = deadline;
	SetEvent(wake);
	Check(replay() == 0 && schedule.nextQpc == deadline, "future replay consumed the next slot");
	Check(WaitForSingleObject(wake, 0) == WAIT_OBJECT_0, "opportunistic replay waited on the frame cap");
	schedule.nextQpc = 0;
	Check(replay() == 1 && !schedule.nextQpc, "cancelled ready replay advanced pacing");

	// A creation failure on the simulation thread can arrive after admission, before Execute.
	ID3D11DeviceContext *ctx = nullptr;
	dev->GetImmediateContext(&ctx);
	if (!ctx || !(p.*Executor::value).Init(dev, ctx)) return 2;
	mc::SetMaxFps(0, false);
	p.SetLiveViewProvider([](D3DMATRIX &, float &, float &, float &, int64_t, uint64_t) {
		++views;
		return true;
	});
	Check(replay() == 1 && p.*ReplayCount::value == 1, "healthy replay did not execute");
	const auto healthyClock = schedule.lastEvalQpc;
	// The game can submit a blocking LockRect while the camera snapshot is being sampled.
	p.SetLiveViewProvider([](D3DMATRIX &, float &, float &, float &, int64_t, uint64_t) {
		++views;
		p.*Sync::value = [](void *, ID3D11Device *, ID3D11DeviceContext *) {};
		p.*Queue::value = true;
		return true;
	});
	for (bool idle : {false, true}) {
		Check(replay(idle) == 1, "missing camera snapshot");
		p.*Queue::value = false;
		p.*Sync::value = nullptr;
	}
	std::printf("Extra replays before waiting readbacks: %u\n", p.*ReplayCount::value - 1u);
	Check(p.*ReplayCount::value == 1 && schedule.lastEvalQpc == healthyClock, "late readback overtaken by replay");
	p.SetLiveViewProvider([](D3DMATRIX &, float &, float &, float &, int64_t, uint64_t) {
		++views;
		struct Removed { HRESULT GetDeviceRemovedReason() { return DXGI_ERROR_DRIVER_INTERNAL_ERROR; } } devLost;
		p.TextureLoss().Observe(&devLost, DXGI_ERROR_DEVICE_REMOVED);
		return true;
	});
	Check(replay() == 1 && p.IsDeviceRemoved(), "missing concurrent removal");
	Check(p.*ReplayCount::value == 1 && schedule.lastEvalQpc == healthyClock, "replay executed after concurrent texture loss");
	Check(replay() == 0, "upload replay started after loss");
	Check(replay(true) == 0, "idle replay started after loss");
	Check(replay(true, true) == 0, "shader wait kept replaying after loss");
	(p.*Executor::value).Shutdown();
	ctx->Release();

	p.*Slot::value = -1;
	(p.*Color::value)->Release();
	(p.*Target::value)->Release();
	p.*Color::value = nullptr;
	p.*Target::value = nullptr;
	CloseHandle(wake);
	p.*Wake::value = nullptr;
	tex->Release();
	dev->Release();
	std::printf("replay_queue failures=%d\n", failures);
	return failures ? 1 : 0;
}
