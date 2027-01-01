# ModernCore - Engineering & Agent Guidelines

ModernCore is a standalone 32-bit x86 C++20 / Direct3D 11.1 GPU-driven renderer and decoupled sub-tick engine (`ModernCore(tg @softik_inquisitor).asi`) for GTA: San Andreas 1.0 US and SA-MP / CR-MP clients (Arizona, Amazing, Radmir, Rodina, Evolve, etc.).

This file is the single source of truth for every contributor and AI agent modifying this repository.

---

## 1. Anti-Regression Workflow (Mandatory for Every Change)

Every bug fix or feature MUST follow this strict loop:

1. **Prove root cause first.** Identify the exact mechanism from logs, dumps, shader reflection, or code before editing `src/`. Never ship speculative "maybe this helps" patches or layered workarounds.
2. **Test first (Red -> Green).** For every bug fix, add a minimal regression test in `tests/*.cpp` that reproduces the failure on the unpatched code, then apply the minimal clean fix in `src/` so the test passes.
3. **One issue per change.** Keep fixes isolated and atomic. Do not bundle unrelated refactors with bug fixes.
4. **Run the local verification pipeline before finishing:**
   - `check.bat` - full gate: `src/` LOC limit (`<= 1500`) + `build.bat` (`/W4 /WX`) + all regression/WARP GPU tests (`tests\*.cpp`) + hardware GPU/CPU FPS benchmark with baseline diff (`build\bench_baseline.json`).
   - `check.bat fast` - rapid iteration gate (LOC + build + all `tests\*.cpp`).
   - `check.bat bench` - FPS/ms benchmark diff against local baseline (flags >15% FPS drop or >25% ms regression).
   - `check.bat analyze` - MSVC `/analyze` static audit across `src/` (`build\static_analysis.log`).
5. **Never bypass a failing test or warning.** If a regression test fails, fix the regression - never weaken assertions to make CI green.

---

## 2. Core Engineering Principles

- **Zero crutches / no workarounds:** Fix architectural root causes cleanly. Never hide broken state behind timers, random sleeps, magic offsets, or silent fallbacks that degrade FPS or break other servers.
- **Comment *why*, never *what*:** Keep comments to 1-2 lines explaining non-obvious invariants, GTA:SA 1.0 US addresses, driver quirks, or thread ownership. No decorative ASCII banners, emoji, dead commented-out code, or `TODO` placeholders.
- **Zero premature abstraction:** Use plain `struct`s, free functions in `namespace mc`, and concrete classes. Reserve virtual dispatch strictly for COM interfaces (`IDirect3DDevice9`, `ID3DXFont`, etc.).
- **Validate at boundaries, trust internally:** Check pointers/sizes/SEH once at COM entry points, GTA hooks, and INI parsing. Never swallow real failures silently when a clean degradation step-down is required.

---

## 3. C++20 x86 Systems Dialect & Performance Discipline

- **Compiler baseline:** MSVC x86 `/std:c++20 /O2 /GL /LTCG /arch:SSE2 /MT /W4 /WX /GR- /EHs-c-` (no C++ exceptions, no RTTI; SEH `__try/__except` only at explicit crash-containment boundaries).
- **Zero per-frame heap allocations on hot paths:** `RenderThread`, `InputThread`, `LeafCapture`, `JobSystem::ParallelFor`, and `ProxyD3D11Device9::Draw*` must perform **0** `malloc`/`new`/`std::vector` reallocations in steady state.
- **Forbidden in engine runtime:** `std::iostream`, `std::stringstream`, `std::regex`, `std::shared_ptr`, `std::function`, node-based containers (`std::map`, `std::list`), and `std::thread`/`std::mutex` in hot loops (use Win32 `WaitOnAddress`, `SRWLOCK`, `CreateThread`).
- **32-bit x86 VA safety:** Never assume 64-bit pointers; guard 4 GB virtual address budgets, pointer arithmetic, and stack frame sizes (keep functions well below 16 KB stack frames).
- **Data-oriented layout:** Pack hot GPU/CPU structs tightly and lock exact sizes with `static_assert` (e.g., `CanonicalRigidVertex == 32 B`, `CanonicalSkinnedVertex == 40 B`, `GpuDrawItem == 128 B`, `World2DAnchor == 48 B`). Isolate cross-thread atomics with `alignas(64)`.
- **File size limit:** Keep `src/` files focused and strictly **`<= 1500` LOC** (enforced by both `check.bat` and CI). Target `200-800 LOC` for new files.
- **Formatting:** Tabs (width 4), Allman braces on functions, K&R on control flow, `PascalCase` for types/functions, `kPascalCase` for constants, `m_camelCase` for members, `g_camelCase` for globals, `hk`/`o` prefixes for hooks/trampolines.

---

## 4. Repository Layering (Strict Acyclic DAG)

Dependencies must flow strictly downward. Circular includes are forbidden:

```text
Layer 0: src/core/      (config, log, patch, sentinel, job_system, gta_addrs.h, rw_types.h)
            ^
Layer 1: src/input/     (raw_input_thread, camera_1000hz, camera_subtick)
         src/sim/       (decoupled_loop, subtick_engine, math_sse2, renderer_opt, cpu_opt_gta)
         src/gfx/       (d3d9_bridge, d3d11_device9, d3d11_exec*, d3d11_presenter*, shaders, retained_gpu, hbao, world2d_reproj)
            ^
Layer 2: src/retained/  (geometry_cache, leaf_capture, motion_tracker, ped_skin_batch, im3d_capture, world2d_anchors)
            ^
Layer 3: src/ui/        (overlay_*)
         src/main.cpp   (DllMain, boot wiring)
```

Hard include bans:
1. `src/core/` must NEVER include `<d3d9.h>`, `<d3d11.h>`, `<dxgi.h>`, or higher layers.
2. `src/gfx/` must NEVER dereference GTA:SA global addresses (`0xB6F028`, `0xB74490`, etc.). Pass typed POD snapshots from `retained/`/`sim/`.
3. `src/input/` and `src/sim/` must NEVER touch DXGI or `ID3D11DeviceContext`.
4. `src/retained/` submits data through `gfx/` APIs and never calls `IDXGISwapChain::Present` or Win32 windowing.

---

## 5. Concurrency & Thread Ownership

Annotate shared non-const fields with their owning thread (`[SimThread]`, `[RenderThread]`, `[InputThread]`, `[WorkerRO]`, `[Atomic: Producer->Consumer]`).

- Never use `volatile` for synchronization; use `std::atomic<T>` with explicit memory order or Win32 `Interlocked*`.
- Strict lock order (reverse order is a deadlock bug): `1. g_deviceApiLock -> 2. g_resourceCacheLock -> 3. g_logLock`.
- `RenderThread` must NEVER acquire `g_deviceApiLock` or call blocking Win32 HWND APIs.
- Never spawn threads or block on sync primitives inside `DllMain`.

---

## 6. GTA:SA / Modpack / Hook Safety

- **Centralize 1.0 US addresses** in `src/core/gta_addrs.h` (verified against `gtasa-pc-matching`). Avoid raw hex literals scattered across `.cpp` files.
- **Never hardcode FLA-relocatable arrays or pool strides:** Read `ms_modelInfoPtrs`, model limits, and `m_nModelIndex` dynamically from patched instructions; never assume fixed `CPed` pool stride `0x7C4`.
- **Chain-friendly hooks only:** Validate prologue bytes before patching and chain existing `E8`/`E9` targets so `SilentPatch`, `CLEO`, `SAMPFUNCS`, `MoonLoader`, `crashes.asi`, and server launchers coexist regardless of load order.
- **Validate GTA pointers before dereference:** Sector/entity `PtrNode::item` and surface `LockRect` `pBits` can be `nullptr` under streaming or OOM; guard before dereferencing.
- **Single log file policy:** The game directory may contain **only** `ModernCore.ini` and `ModernCore.log`. Put temporary dumps/crash artifacts in `%TEMP%`.

---

## 7. Critical Engine Invariants (DO NOT REGRESS)

1. **C-Bug, Camera & Subtick Pacer (`camera_1000hz.*`, `camera_subtick.cpp`, `subtick_engine.cpp`, `decoupled_loop.cpp`):**
   - Keep exact cosine `transMouseGain` during `4 <-> 53` aim transitions (`~2.1 cm` bullet accuracy).
   - Never gate `useSub` on `rtDtQpc` or `nowQpc - sub.publishQpc` mid-`frameId` (causes `-4.43 deg` camera snapbacks).
   - Keep `InterpolateCameraTarget` clamped (`u >= 0.0f`) on vehicle modes `3, 18, 22` so late sim frames never pull the camera behind the car.
   - Keep `SubtickEngine::PacerWaitUntil()` `spinGuard >= 600/1400 us` and `minSleep >= 1000/2000 us`, and clear stale `m_lastPaceMs` on pace exit / focus recovery (prevents `SimHz` collapse to 35-77 Hz and false 60/75 FPS locks).
2. **Legacy FL 11.0 & Virtual GPUs (`d3d11_exec_init.cpp`, `d3d11_presenter.*`):**
   - Never force virtual-GPU `safeRet` (`m_useDefaultSrvRing` + `UpdateSubresource` + no Hi-Z) onto all `FL 11.0` hardware GPUs (`SimExec` spikes `1.66 -> 4.84 ms`); gate strictly to `m_isVirtualGpu` or targeted adapter/VRAM checks. Keep 3-buffer swapchain on FL 11.0.
   - Gate `BindCustomVsReproj` for RHW strictly to `isReplay`.
   - Always release old `m_bbRtv`/`m_bbTex` in `AcquireBackbuffer()` and auto-recreate swapchain on Optimus MUX switch (`DXGI_ERROR_DEVICE_REMOVED`/`RESET` with `reason == S_OK`).
3. **Shaders, MSAA, Fog & Prelight (`d3d11_shaders.cpp`, `retained_shaders.cpp`, `geometry_cache.*`, `leaf_capture.cpp`):**
   - Every C++ `cbuffer` struct and HLSL `b#`/`t#`/`s#` slot must match `ID3D11ShaderReflection` (verified by `tests/shader_reflection.cpp`).
   - All MSAA alpha-test paths must route to `*Msaa` shaders (`PsFfpATMsaa`, `PsFfpTexModATMsaa`, `PsRetained*Msaa`) without breaking 2D HUD sharpness or stencil masks (e.g., circular radar).
   - Keep `PrelightMode` (`Standard` / `DayNight` / `Live`) cache invalidation intact so buildings/roads never turn black when external lighting mods toggle.
   - Keep `shaderFog` intact on D3D9 custom shaders and retained/FFP passes (`fogStart`/`fogEnd` respected on Amazing and mods).
4. **Universal Modpack Visuals (`d3d11_replay_cl.cpp`, `world2d_*`):**
   - Keep `B8G8R8A8_UNORM` `pRaster` support in `CfFold` and EMA + streak hysteresis in `UpdateAdaptiveAniso`.
   - Keep `World2DReproj` active for custom ImGui/`mimgui`/Arizona 2D-projected nametags and 3D texts without shifting static HUD or leaving stale anchors after death.

---

## 8. Definition of Done

- [ ] `check.bat` passes cleanly (all `src/` files `<= 1500` LOC, `/W4 /WX` zero warnings, all `tests\*.cpp` PASS, zero FPS regressions vs `build\bench_baseline.json`).
- [ ] New bug fixes include a dedicated regression test in `tests\*.cpp`.
- [ ] `check.bat analyze` introduces zero new `C6011`/`C6385`/`C6387` critical static-analysis warnings in touched files.
- [ ] Zero forbidden cross-layer includes and zero per-frame heap allocations on hot paths.
- [ ] No remote pushes, releases, or external announcements unless explicitly requested by the maintainer.

---

## 9. Release Procedure

The workflow in `.github/workflows/release.yml` publishes on any `v*` tag. It verifies the tag before it builds anything, so the order below is the order that survives those checks.

1. **Merge everything that belongs in the release.** The release commit must be reachable from `main` (`Release commit must be reachable from main`). Anything not in `main` when the tag is pushed ships in the next release instead.
2. **Confirm the build identifies itself correctly.** `src/core/version.h` (`MC_VERSION_LABEL`) is the only place that spells the version; the tag must match it, or the workflow stops with `Build does not identify the requested release`. A tag without `alpha`/`beta`/`rc` in its name publishes as a **full release**, not a prerelease (`$pre = $tag -match '(alpha|beta|rc)'`).
3. **Check the LOC ceiling before tagging.** Every file under `src/` must be `<= 1500` LOC; the workflow counts all of them and fails after the tag exists. `tools/test_loc_budget.py` runs the same check on every PR and prints the files with less than 25 lines of headroom.
4. **Tag the release commit and push the tag.**
   ```
   git checkout main && git pull
   git tag -a v1.5 -m "ModernCore 1.5" <release-commit>
   git push origin v1.5
   ```
5. **Re-run the README tooling after the tag, as its own commit.** `AUTO:version` is filled from `git tag`, so before the tag exists it legitimately says the previous release even though the code is already bumped - that is how `main` said `v1.4` while `src/core/version.h` said `1.5 beta`.
   ```
   python tools/update_readme.py            # v1.4 -> v1.5 once the tag exists
   git commit -am "docs: sync README auto blocks for v1.5"
   python tools/update_readme.py --check    # must be green from here on
   ```
   `tools/update_readme.py` prints a `WARN:` line whenever the label and the newest tag disagree, so this step is hard to forget silently.
6. **Locally, before pushing the tag** (the workflow repeats all of it, but later and with more waiting):
   ```
   build.bat && build.bat offline
   check.bat          # Gate 1-4: LOC, release + offline, all tests\*.cpp, bench vs baseline
   ```
   `build\build_identity.h` must end up with `MC_BUILD_VERSION` equal to the tag and `MC_BUILD_STATE` `clean`; a dirty tree anywhere under `src`, `tools` or `build.bat` makes it `modified` and the release check refuses the build.
7. **After the workflow finishes**: `ModernCore.zip` and `SHA256SUMS.txt` are attached to the release, the notes are generated from the PR titles between the previous tag and this one, and the nightly index on the project site is a separate artifact - it does not update because of a release tag.

---

## 10. Automation Tools (`tools/`)

- `tools/mc_auto.py` runs the existing gates in order and keeps a history; it does not edit, commit, push or publish.
- `tools/mc_static.py` checks layers, includes, DirectX headers and the `/analyze` log against `origin/main`.
- `tools/mc_diagnose.py` separates confirmed facts from hypotheses in one forensic log; it never posts.
- `tools/regress.py` proves that a test fails on the base and passes on the fix, in temporary worktrees.
- `tools/bench_history.py` keeps benchmark runs per commit and gates a clear slowdown (Windows GPU numbers only).
- `tools/gh_sweep.py` is a read-only sweep of issues and PRs.

Their reports live under `build/automation-history/`, which is git-ignored. Do not use them as the baseline for `build\bench_baseline.json` or any other committed file.
