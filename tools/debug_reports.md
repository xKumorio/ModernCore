# Reading a ModernCore diagnostic report

Use `/mc debug 20` to record gameplay and `/mc debug stop` to finish early. The existing upload settings still apply. In online builds the automatic session runs for 10 seconds at three-minute intervals when telemetry is enabled and the game is in the foreground. A manual capture takes priority. A background report omits the stack sampler, per-tick trace and one-frame dump.

For a comparison without CPU stack sampling, use `/mc debug nostack 20` or `/mc debug rage nostack 20`. Match the scene, camera, tick rate and duration of the normal capture. Check for `MC_CPU sampler=off`. Manual frame timing and the requested replay trace remain active. Sampled stack and process read coverage are unavailable in this mode.

For a slow tick, join `MC_GAME_EVENT` to `MC_INCIDENT` by frame and sequence. `entries` counts outer game events. `simOnly` counts suppressed simulation steps, `forwarded` counts completed calls from ModernCore to the client and `nested` counts reentries. `totalUs` covers the whole wrapper. `peakUs` measures its longest client call. `peakUserUs` and `peakKernelUs` are thread CPU deltas for that call. Windows CPU accounting is coarse for short intervals. A zero can reflect rounding. A value of -1 means unavailable.

`stackSamples` counts stack snapshots taken during the longest client call. `samplerWallUs` sums the cost of those samples on the sampling thread, including scheduling and process counter queries. Only part of this time may overlap suspension of the game thread. Neither the sample count nor the wrapper time measures individual Windows API calls.

Use the offline reader to extract numeric diagnostics for the last session. The optional time is in seconds from the start of the capture.

```sh
python tools/inspect_report.py ModernCore.log --at 8.3
```

Check `build` first. Compare clean embedded revisions with the local checkout. An older report can still identify a useful scenario. Missing fields in older reports give no evidence about the current build. A PE match alone is tentative.

## Timing and coverage

* `MC_LATENCY` summarizes focused render intervals and active full SIM ticks separately. Percentiles use nearest rank and the observed upper endpoint of each bin, with up to about 1.6% binning error after rounding to microseconds. The lows are 1,000,000 divided by p99 and p99.9 in microseconds. A low of −1 means fewer than 100 or 1,000 eligible samples. `stalls50` counts intervals of at least 50 ms. Focused SIM gaps of 500 ms or more have their own group.
* `MC_TIMING_V1` separates ticks within and over the current target, uncapped ticks and focused gaps. The comparison uses wall time excluding pacing. Only valid scene windows contribute to game, scene and post averages. Game includes preparation before the first scene. The previous Present belongs to the same start-to-start interval. Timers can overlap. Never add world, shader, readback or wait costs to their parent phases.
* `MC_CPU` gives sampler status and estimated wall cost of stack walks. The separate OS thread times include actual CPU usage. A sampled stack can show a blocked call. Sample count alone cannot establish how long it blocked.
* `MC_PRESENT` measures GPU pacing waits. `MC_GPU` uses existing asynchronous timestamps for sampled SIM executions, grouped by retained geometry, skin, custom shaders, fixed-function emulation and offscreen work. `peakSeq` is the originating sequence. Saturated and invalid sets stay out of averages. Zero samples means unavailable. GPU estimates on display spikes can be smoothed or delayed.
* `MC_MEMORY` summarizes once-per-second process snapshots. Private memory, working set, free address space and page fault counts describe different resources. Page faults include soft faults. A single increase does not establish a leak.

## Manual activity

Use `/mc debug rage` for a 20-second recording of individual events. A duration of 3 to 120 seconds and a note are optional. For example, use `/mc debug rage 30`. Both manual modes accept `/mc debug stop`. The detailed file is ModernCore.log. The reporting worker writes the history when recording ends. An abrupt exit can prevent this. The separate hang watchdog samples a non-minimized game after at least eight seconds without a heartbeat.

* MC_CADENCE compares each interval to the preceding nine, starting with five samples. MC_JITTER records an increase of at least 25% and 500 microseconds. Each stream keeps up to 24 largest increases below its old threshold (12 ms render, 15 ms simulation), plus 24 longer events. Totals cover every qualifying interval. The history resets across focus loss on render, missing SIM frames and target changes. A zero nextUs means no adjacent interval was seen. A sustained slowdown can settle into a new baseline. Check the full distribution too.
* MC_DRIVE_V1 joins simulation and renderer work by frame and submission sequence. Its 192 KiB suffix has independent loss counts. A 20 Hz target means 50 ms per tick. Compare pace, work, step length and repeated executions before interpreting a pause. An accepted replay may still use an older simulation frame. RT, Present return and accepted ages describe progress at the end of the tick. A negative age means unavailable.
* Vehicle flags 1, 2, 4, 8, 16, 32 indicate tracker observation, local root, local snapshot, valid displacement, continuous history and full snapshot table. Displacement is in millimetres and turn in milliradians. Speed in the reader is computed from observed displacement and interval. A stop or reversal is evidence to inspect, including ordinary braking. Remote counts cover tracked snapshots only. The report omits vehicle identities.
* Divide alpha and pose values by 1000. The reason mask follows DebugDriveExec in src/core/debug_drive.h. Tracker gap means the measurement history was reset after more than 50 ms. It does not establish that interpolation stopped. The renderer baseline uses submitted command data. Reused lists lack per-draw visibility results. Radar and clipping counters cover instrumented radar commands. Hi-Z paths, cuts, texture evictions and failures help inspect world geometry. These signals cannot establish the final appearance of a pixel.
* MC_RAGE_V1 holds the last 65,536 events. Each starts with kind, ordinal, elapsed microseconds and frame (S for simulation and P for accepted presentation) or sequence (E for executor). The numeric layouts are defined in RAGE_COLUMNS in tools/inspect_report.py. Executor flag bits 1 through 256 represent replay, prepare only, list recording, list execution, aborted list, direct backbuffer, reused offscreen target, main as shader resource and overwriting main first. GPU times on P are estimates. Use the frame and sequence pair in MC_TRACE_V1 to relate streams. Adjacent rows can come from different threads.
* MC_RAGE_INDEX counts ring omissions. The remote attachment uses the last 2 MiB, so long raw histories can arrive partially. The reader reports available rows and extracts up to 128 events closest to the requested time within 50 ms. Use the local file for earlier events. Build comparison uses committed runtime sources and build inputs. It excludes uncommitted files and does not certify binary identity.

`MC_TRACE_V1` keeps up to 8,192 ticks and 1 MiB of CSV. `MC_ACTIVITY_V1` uses 160 to 512 KiB of associated details. Both retain a chronological suffix. Check `omitted` and `unmatchedExec`. The reader joins the two tables only when both frame and sequence match throughout the suffix. Full-session group totals and the ten worst work ticks survive wrapping. The manual `MC_INCIDENT` rows include their timing, readback, shader and model context.

* Activity durations are in microseconds. The sync, submit and main pause columns time message-pumping waits. The free-slot wait is measured separately. Readback includes surfaces and vertex and index buffers. `before_copy` includes queueing and setup. Map can overlap the caller's wait.
* `shader_key` identifies the slowest observed shader request on the presenting thread. `shader_max` measures its full duration. A first lookup miss can include waiting for prewarm, a second lookup, compilation and shader creation.
* `input_mask` uses bits 1, 2, 4 and 8 for observed game movement state, disabled controls, aim and a renderless tick. `move_x` and `move_y` are the last game movement axes. A zero mask means no observation. `vehicle_step_mm` uses −1 when unavailable. `cut_mask` uses 1 for vehicle and 2 for camera discontinuities.
* `cf_mode` records the last observed colour filter mode for the command sequence. −1 means no observation, 0 no active filter, 1 folded pass and 2 in-shader. Divide `cf_r`, `cf_g` and `cf_b` by 10,000. Skin counts cover capture and observed draw submission. They cannot prove that a particular model was visible on screen.

The reader limits its output to known fields. Treat the original log and attachments as private when sharing results.

## First answer to a new report

Every new bug report goes through `.github/workflows/triage.yml` before a human reads it. The workflow never guesses a cause. It checks the form for the project, a usable description, and either a report number or an attached `ModernCore.log`, labels the issue `needs-report` or `needs-info` when one of them is missing, names an open report with the same crash address, and posts the list once. The marker label `triage-asked` keeps later edits from repeating the comment. The rules are plain text and covered by `tools/test_triage_rules.py`; run `python3 tools/triage_issue.py --dry-run --body-file report.md --number 42` to see what it would say about one body.

A pasted crash log gets its faulting address named from `src/core/gta_addrs.h`: `0x007580A0` reads as `kD3D9DefaultInstance + 0x7E0`, and a symbol ModernCore hooks is called out as such. `tools/crash_symbols.py` does the lookup and `tools/test_crash_symbols.py` covers the parsing, including the offset limit that keeps a distant name from being read as a match.

`python3 tools/triage_sweep.py --out triage-report.md` reads every open report once and groups them: how many carry a report number or a log, which ones have no usable description, which share a fault address, and which symbols dominate the crash reports. It is read-only and meant for a single pass over the tracker rather than for the workflow.
