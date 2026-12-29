> **Modified fork.** Based on [ModernCore by Softik Inquisitor](https://github.com/xKumorio/ModernCore), licensed under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/). Not an official build: please do not send its bugs to the author.
>
> Aimed at Arizona RP on macOS through Wine. Changes: `PedTickRescue` / `/mc rescue` (the second game tick after a slow one is off under Wine), the Arizona file and module cache also works with Wine's kernelbase, reads of small pictures (number plates) no longer wait for an extra frame, `/mc shadows off` with `/mc hdr off` lets Arizona's outdoor buildings use the fast retained path, in-between frames keep off-screen targets up to 1024x1024 on small screens instead of drawing them again and leave finished shadow maps and reflections alone (`/mc keep on|off`), and the plugin never uploads reports. A command that fails on the render thread is left out and logged with its address (`RENDER_FAULT`) instead of recreating the device, which left textures black. `CPed::ProcessControl` and the clouds run from copies that no other module writes to: SA-MP patches the first one twice per player and tick, and Rosetta translated the page again each time (`CODE_COPY` in the log). An engine sound that a car leaves behind when the server takes it away is stopped after a second instead of playing on (`ENGINE_SOUND`). Texts drawn by the Arizona client are copied on the graphics card instead of being read back (`TEXT_COPY`). Generated hook code of the client's modules is moved away from the data it writes: next to each other, Rosetta translates the code again on every call, 0.1 ms instead of 0.3 us (`HOOK_STUBS`). When SA-MP or the client has the game load a model at once, only that model is waited for and not the whole queue of the city (`SYNC_LOAD`). The client drops all unused models every 50 metres; that is skipped while less than half of the memory for models is taken (`MODEL_REMOVAL`). A model name that does not exist is no longer searched for among all 24000 models, which made loading a collision file take up to 70 ms (`MODEL_NAMES`). The picture that holds the letters of a font starts at 256 KB instead of 4 MB and grows when needed. The checksum of PNG pictures is computed eight bytes at a time. The on-foot code of the player runs from a copy, because SA-MP rewrites its page in every tick and Rosetta translates it anew each time. Models and textures are read with a faster copy. A recording also lists game code that is being rewritten and looks into hitches every 3 ms. With DXMT pictures are uploaded directly instead of through staging textures, which cost up to 5 ms each and stopped the picture for up to 370 ms.

<div align="center">

# ModernCore

**Direct3D 11.1 GPU-driven renderer & decoupled sub-tick engine for GTA: San Andreas**  
Built for **GTA:SA 1.0 US & SA-MP** (<!-- AUTO:version -->`ModernCore v1.5`<!-- /AUTO:version -->, by Softik Inquisitor)

[![Telegram](https://img.shields.io/badge/Telegram-@softik__inquisitor-26A5E4?style=for-the-badge&logo=telegram&logoColor=white)](https://t.me/softik_inquisitor)
[![YouTube](https://img.shields.io/badge/YouTube-@softikq-FF0000?style=for-the-badge&logo=youtube&logoColor=white)](https://www.youtube.com/@softikq)
[![Discord](https://img.shields.io/badge/Discord-Bugs%20%26%20Support-5865F2?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/a9tQ66UfpX)

[![Download Nightly](https://img.shields.io/badge/Nightly%20Build-Download%20Latest%20(Unreleased)-2EA043?style=for-the-badge&logo=githubactions&logoColor=white)](https://xkumorio.github.io/ModernCore/ModernCore%28tg%20%40softik_inquisitor%29.asi)

**Made by the community**

<p align="center">
  <a href="https://github.com/xKumorio"><img src="./.github/community/xKumorio.svg" alt="@xKumorio" width="104" height="94"></a>
  <a href="https://github.com/lamajey"><img src="./.github/community/lamajey.svg" alt="@lamajey" width="104" height="94"></a>
  <a href="https://github.com/arsum22"><img src="./.github/community/arsum22.svg" alt="@arsum22" width="104" height="94"></a>
  <a href="https://github.com/xxnetme"><img src="./.github/community/xxnetme.svg" alt="@xxnetme" width="104" height="94"></a>
  <a href="https://github.com/ShiroKSH"><img src="./.github/community/ShiroKSH.svg" alt="@ShiroKSH" width="104" height="94"></a>
  <a href="https://github.com/devodrag"><img src="./.github/community/devodrag.svg" alt="@devodrag" width="104" height="94"></a>
  <a href="https://github.com/mentaletion666"><img src="./.github/community/mentaletion666.svg" alt="@mentaletion666" width="104" height="94"></a>
</p>

<br>

<a href="https://www.youtube.com/watch?v=_a0-gudJoJQ">
  <img src="./.github/youtube_preview.jpg" alt="Watch ModernCore showcase on YouTube" width="760">
</a>

[**▶ Watch on YouTube**](https://www.youtube.com/watch?v=_a0-gudJoJQ)

**English** | [**Русский**](./README_RU.md)

</div>

---

## What is this

GTA: San Andreas is a 2004 single-threaded DirectX 9 game. On a modern PC in crowded areas or big PvP fights, your GPU sits at 10-15% usage while one CPU core chokes on 2,000 draw calls per frame, old DX9 driver emulation, and PS2-era CPU occlusion. Even if you somehow push 300+ FPS, physics, swimming, and car braking break because game logic is hardcoded to 1 frame = 1 tick.

**ModernCore** is a standalone x86 `.asi` plugin (<!-- AUTO:lines -->100,213 lines<!-- /AUTO:lines --> of C++20 and HLSL) for **GTA:SA 1.0 US and SA-MP** that moves the entire game onto Direct3D 11.1, splits simulation from rendering, and moves world batching and occlusion onto the GPU.

No texture downscaling, no deleted map objects, and **no frame generation**. Every frame at 1500-3000+ FPS is a real 3D frame rendered with live 1000 Hz mouse input and GPU-interpolated vehicles, wheels, peds, and particles.

---

## Numbers

Tested on normal full-quality builds (not potato/low-poly modpacks):

| Scenario / Setup | Stock GTA:SA | With ModernCore | Notes |
| :--- | :---: | :---: | :--- |
| **SA-MP PvP / Turf War (+C)** | ~200-300 FPS | **2500+ FPS** | Smooth aim transitions, consistent +C |
| **Crowded city / heavy custom map** | 220 FPS | **1500 FPS** | ~6.8x uplift on the exact same spot |
| **Low-end PC (dense city)** | ~200 FPS (drops to 50) | **500-680 FPS** (peak 824) | **1% Low: 50 -> 380 FPS**, stutters gone |
| **MacBook in Parallels VM (4 vCPU, 4 GB RAM, 2K)** | Unplayable | **160-230 FPS** | Runs on virtual GPU (FL 11.0) |
| **Engine render time vs Windows limit** | 4-15 ms | **0.05 ms engine** (~20,000 FPS) | Capped by Windows `DXGI Present` (~0.20 ms) |

---

## How it works

### DirectX 9 -> Direct3D 11.1 (`D3D9Bridge`)
Intercepts `Direct3DCreate9` at startup and runs GTA:SA, RenderWare, SA-MP, ImGui, and mods natively on D3D11.1.
- Instant Alt+Tab with DXGI `FLIP_DISCARD`, tearing support, Borderless, and optional Exclusive Fullscreen (`/mc fse`).
- Renders directly to the swapchain backbuffer whenever possible (no redundant fullscreen copies).
- On-the-fly D3D9 SM 1.x/2.0/3.0 shader transpiler to HLSL/DXBC with disk caching (keeps custom shaders and fixed-function fog working).

Texture and surface limits are enforced before the resource is created, not after:

> [!NOTE]
> `GetDeviceCaps` reports `MaxTextureWidth/Height = 16384`, the native D3D11 FL11 limit. A request above it gets
> `D3DERR_INVALIDCALL`, exactly like real D3D9, plus one log line
> (`CreateTexture refused: 20000x20000 is past the advertised 16384x16384 caps`). Such a request used to be
> accepted and fail later, while sizing the surface's CPU mirror.

> [!TIP]
> The size arithmetic is checked as well: `pitch * height` is computed in 64 bits, so `65536x65540` no longer
> wraps to 1 MB, and a vertex/index buffer length of `0xFFFFFFF1` or more answers `D3DERR_OUTOFVIDEOMEMORY`
> instead of rounding to zero. If a mod asks for a texture past the limit, the log says
> `... past the advertised 16384x16384 caps` - that is a refusal by spec, not a crash.

### Decoupled loop & GPU sub-tick motion
Works like Minecraft or CS2:
- **Sim thread (30-100 Hz, configurable):** runs GTA physics, cars, swimming, animations, and SA-MP networking at the rate the 2004 engine expects. Nothing breaks.
- **Render thread (uncapped):** renders real 3D frames between sim ticks using the latest mouse angle and GPU-interpolated vehicle/wheel/ped/particle transforms.
- **World2D reprojection:** keeps 2D-projected ImGui/`mimgui` nametags and 3D labels locked to the live camera at 1000+ FPS.

### 1000 Hz RawInput & +C (`SubtickEngine`)
- Passive RawInput thread reads mouse movement straight from the hardware sensor at 1000-8000 Hz without fighting `dinput8` or other plugins.
- Reworked `mode 4 <-> mode 53` aim transition math keeps live camera vs bullet impact within ~1-2 cm at 30 m.
- Optional high-Hz +C subtick mode (`/mc cbug 20..1000`) and adaptive GPU queue pacing so the crosshair never feels floaty on GPU-bound setups.

### GPU-driven retained renderer & Hi-Z occlusion
- **Super-Bucket Mega-Draw:** captures buildings, vehicles, skinned peds, and Im3D effects (water, shadows, coronas) straight from RenderWare hooks into a unified GPU Mega-Buffer and `Texture2DArray` pool. Turns ~2,000 draw calls into a couple dozen GPU batches.
- **2-pass GPU Hi-Z culling:** replaces GTA's slow 2004 PS2 CPU occlusion with a compute-shader depth pyramid that drops 60-80% of occluded city geometry on the GPU.
- **2D HUD cache, GPU font atlas & Command Lists:** batches SA-MP chat and 3D labels on the GPU, caches static HUD layers, and replays D3D11 driver command lists in ~0.1-0.3 ms CPU per frame.

### CPU engine fixes & SSE2
- Rewrote hot GTA:SA math (triangle/box/sphere/LOS collisions, `CMatrix`, trig, RenderWare vectors, `Slerp`/`HAnim`) in 4-wide **SSE2**.
- Replaced linear model name lookups with an O(1) hash table, added static shadow caching, dynamic `CReferences` pool expansion, and `dsound` registry caching.

### Built-in DX11 HBAO & adaptive filtering
- Native D3D11 Ambient Occlusion (`/mc ao 0|1|2`) that works on **NVIDIA, AMD, and Intel** without NVIDIA Profile Inspector hacks, respects fog, and doesn't bleed through HUD.
- Adaptive anisotropic filtering holds 8x AF on fast GPUs and steps down automatically on low-VRAM / integrated cards.

---

## Install & Usage

1. Download `ModernCore.zip` from [GitHub Releases](https://github.com/xKumorio/ModernCore/releases/latest). Close the game, remove any previous ModernCore ASI and extract **`ModernCore(tg @softik_inquisitor).asi`** next to `gta_sa.exe`. Keep only one copy of the plugin.
   All official releases are built automatically on **GitHub Actions** directly from this repository with **Immutable Releases**, **SHA-256 checksums**, and **SLSA build provenance attestations** (binaries can never be swapped after publishing and can be verified with `gh attestation verify`).
   - **Latest dev build (unreleased, from latest `main` commit):** [Direct download (`ModernCore-dev.zip`)](https://nightly.link/xKumorio/ModernCore/workflows/ci/main/ModernCore-dev.zip) or via [GitHub Actions CI](https://github.com/xKumorio/ModernCore/actions/workflows/ci.yml).
2. Launch the game. It only creates `ModernCore.ini` and `ModernCore.log` in the game folder.
3. Press **`F12`** in-game to open the settings overlay.

On supported clients, change `/mc` in the **Chat command** field next to the menu hotkey. Enter the name without `/` and press Enter. ModernCore saves it as `ChatCommand` in `ModernCore.ini`.

### Chat commands

| Command | What it does |
| :--- | :--- |
| `/mc` | Print command list in chat |
| `/mc fps <0 \| 10-10000>` | Render FPS limit (`0` = uncapped) |
| `/mc tick <0 \| 20-1000>` | World sim tickrate (`100` default, `60-100` for PvP, `0` = classic 1:1) |
| `/mc cbug <0 \| 20-1000>` | Alias of `/mc pedtick`: tick rate of the local player for on-foot `+C` input and car physics (`0` = off, the local player follows SimHz) |
| `/mc ao <0 \| 1 \| 2>` | Built-in DX11 Ambient Occlusion (`0` off, `1` med, `2` high) |
| `/mc cam [0 \| 1]` | Toggle 0 ms RawInput camera + GPU motion interpolation |
| `/mc fse [0 \| 1]` | Toggle Exclusive Fullscreen |
| `/mc hud` | Toggle overlay (`F12`) |
| `/mc lang [ru \| en]` | Switch UI/chat/INI language |
| `/mc debug [sec] [note]` | Record debug telemetry and upload report |
| `/mc reset` | Reset config to defaults |

### GPU pacing (`GpuPace`)

The render thread keeps only a few frames in flight by waiting on a GPU fence. That is what keeps a GPU-bound machine smooth — and on a fast GPU it can cost more than the frames it gates.

| `ModernCore.ini` key | Values | Effect |
| :--- | :---: | :--- |
| `GpuPace` | `1` (default) / `0` | `1` = wait for the GPU fence: shallow queue, low input latency. `0` = never wait: uncapped FPS, roughly 1-2 frames more input latency. |

> [!WARNING]
> `GpuPace=0` is a measurement switch, not a free FPS button. On an RTX 2060 SUPER at 1080p the fence wait was **67% of every frame** (`paceWait` 1.72 ms of 2.58 ms) while the GPU itself was busy 0.81 ms, so disabling it tripled the frame rate — but on a GPU-bound card or a present-bound laptop it can bring back the 13-19 ms hitches the pacing exists to prevent. A/B it on your own machine with the FPS overlay and keep whichever feels smoother.

> [!NOTE]
> Nightly builds from 25.12.2026 log the pacing state on every full-log `FRAME` line, so a bug report shows which branch was taken instead of leaving it to guesswork: `paceDepth=2 gpuBound=0`.

---

### Telemetry and reports

ModernCore sends data to the project's report server (`telemetry.3b3t.org`, port 8765, `/api/report`). The current connection is **plain HTTP, not encrypted**.

Setting `Telemetry` in `[ModernCore]` (`ModernCore.ini`) controls automatic sending. The default on `main` is `Telemetry=1`.

- **Automatic reports** (`Telemetry=1`): crash logs, performance (hitch) reports, and background diagnostics.
- **Anonymous FPS and hardware ping**: about 60 seconds after gameplay starts, then every 10 minutes while the game window is focused.
- **Manual reports** (`/mc debug`): sent whenever you run the command, even with `Telemetry=0`. They also include the description you type.
- **Opt out**: `Telemetry=0` turns off automatic reports and pings.

What a report can contain: the game and report kind, a hardware fingerprint (`system.json`), the list of loaded modules, `ModernCore.ini`, the plugin log (`ModernCore.log`), and a text diagnostic dump (`ModernCore_dump.log`) when one exists. Logs may include local file paths (such as your Windows user folder) and any note you type after `/mc debug`.

## Building

Needs **Visual Studio 2022** with the **x86 Win32 C++** toolset.

```bat
build.bat           :: online build -> build\ModernCore.asi
build.bat offline   :: offline build -> build\offline\ModernCore(tg @softik_inquisitor).asi
```

Built with `/W4 /WX /GR- /EHs-c-`.

<!-- AUTO:tree -->
```text
src/
  core/  config, logging, boot sentinel, auto-degrade (L0-L5), SA-MP hooks, profiler  (83 files, 17,636 lines)
  gfx/  D3D9Bridge, D3D11.1 executor, shader transpiler, Mega-Draw, Hi-Z, HBAO, HUD cache  (135 files, 50,106 lines)
  input/  1000 Hz RawInput thread, camera orbit & aim transition math  (9 files, 2,875 lines)
  retained/  RenderWare leaf capture (buildings, cars, skinned peds, Im3D, World2D anchors)  (41 files, 13,630 lines)
  sim/  decoupled loop, subtick engine, SSE2 math, O(1) model hash, CPU optimizations  (44 files, 11,354 lines)
  ui/  in-game F12 menu & D3D11 telemetry HUD  (10 files, 3,942 lines)
  Total: 323 files, 100,213 lines
  Tests: 276
```
<!-- /AUTO:tree -->

---

## FAQ

**What is officially supported?**  
Only **GTA: San Andreas 1.0 US** and **SA-MP (0.3.7 R1-R5, 0.3.DL)**. Third-party custom launchers and modified clients are untested/unsupported - they might work, or they might not, no guarantees. Works on NVIDIA, AMD, Intel iGPUs, and macOS Parallels/CrossOver (D3D11 FL 11.0+).

**Does high FPS break GTA:SA swimming, cars, or physics?**  
No. World physics stay at 30-100 Hz while rendering runs uncapped, so swimming, braking, and animations behave normally.

**Is this Frame Generation (DLSS / Lossless Scaling)?**  
No. Zero AI interpolation, zero blur, zero added mouse lag. Every frame is freshly rasterized in 3D on Direct3D 11.1.

**Can you get banned for this?**  
No. No speedhack, no aimbot, no animation speedup. Character movement and physics stay vanilla. Built by Softik Inquisitor (creator of [`@sampAntistealerBot`](https://t.me/sampAntistealerBot)).

**Found a bug or crash?**  
Run `/mc debug 30` in-game and drop the report number or `ModernCore.log` in our [Discord server](https://discord.gg/a9tQ66UfpX).
If the game closes before you can run the command, set `StartupDiagnostics=1` and `LogEnabled=1` under `[ModernCore]` in `ModernCore.ini`. Reproduce the problem and save `ModernCore.log` before restarting.
For hitches and other hard cases, turn on `/mc log`, reproduce the problem, turn it off with `/mc log 0`, and send `ModernCore.log`. It appends every tick, frame, resource and window event to `ModernCore.log`; chat and typed keys are left out. Turn it on only while hunting a bug.

> [!TIP]
> **A bug report answers more than it used to.** In nightly builds from 25.12.2026 the log carries the numbers that used to need a debugger: a refused hook ends with `- disabled: <feature>` (which ModernCore feature another plugin's hook took down); `SLOW_READBACK` lines end with `phasesUs=`, eight values in microseconds (enqueue / queue / pre-exec / exec / prepare / copy / map / finish), so an 18 ms readback shows whether it was waiting or copying. The split is measured only during `/mc debug rage`; otherwise it reads `phasesUs=n/a`. `SIM_GPU_IO` lines carry `burstTop=` / `burstKinds=` when a frame spike or long gap is logged (whether a load-screen burst is 2041 copies of one texture or 2041 different ones); `FRAME` lines carry `paceDepth=` / `gpuBound=` while full logging (`/mc log`) is on.

---

## License

**Copyright (c) 2026 Softik Inquisitor.** Licensed under [CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/).

You are free to use, copy, modify, and share ModernCore and your own builds or forks, as long as you:

- **Attribution:** credit *"ModernCore by Softik Inquisitor"* with a link to this repository and the license, and note what you changed;
- **NonCommercial:** do not use it for commercial purposes (paid builds, monetized servers or launchers, commercial products);
- **ShareAlike:** release anything based on ModernCore under the same CC BY-NC-SA 4.0 license.

Commercial licenses for servers, launchers, and studios are available from the author via [Telegram](https://t.me/softik_inquisitor) or [Discord](https://discord.gg/a9tQ66UfpX). See [LICENSE](./LICENSE) for full terms.

---

<div align="center">

[![Telegram](https://img.shields.io/badge/Telegram-@softik__inquisitor-26A5E4?style=for-the-badge&logo=telegram&logoColor=white)](https://t.me/softik_inquisitor)
[![YouTube](https://img.shields.io/badge/YouTube-@softikq-FF0000?style=for-the-badge&logo=youtube&logoColor=white)](https://www.youtube.com/@softikq)
[![Discord](https://img.shields.io/badge/Discord-Bugs%20%26%20Support-5865F2?style=for-the-badge&logo=discord&logoColor=white)](https://discord.gg/a9tQ66UfpX)

</div>
