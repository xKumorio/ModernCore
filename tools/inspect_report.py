# Copyright (c) 2026 Softik Inquisitor. SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""Summarize the last ModernCore session as JSON without printing notes, paths or player data.

python tools/inspect_report.py ModernCore.log [--archive DIRECTORY]
An optional legacy archive contains nightly-<revision>/Nightly.asi and matching
verified-<revision>.txt files with "<revision> <SHA256> <size>". PE matches are
candidates only. No executable is loaded and no network access is needed.
"""

import argparse
import csv
import hashlib
import json
import math
import re
import statistics
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def git(*args):
    result = subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)
    return result.stdout.strip() if result.returncode == 0 else None


def archived_builds(archive, pe):
    for file in archive.glob("nightly-*/Nightly.asi"):
        rev = file.parent.name[8:]
        if not re.fullmatch("[0-9a-f]{7,40}", rev):
            continue
        try:
            manifest = (archive / f"verified-{rev}.txt").read_text(encoding="utf-8-sig").split()
            data = file.read_bytes()
            if manifest != [rev, hashlib.sha256(data).hexdigest(), str(len(data))]:
                continue
            offset = struct.unpack_from("<I", data, 60)[0]
            if data[:2] != b"MZ" or data[offset:offset+4] != b"PE\0\0":
                continue
            stamp = struct.unpack_from("<I", data, offset + 8)[0]
            size = struct.unpack_from("<I", data, offset + 80)[0]
            if f"{stamp:08X}_{size:08X}" == pe:
                yield rev
        except (OSError, UnicodeError, struct.error):
            continue


def identity(report, archive):
    result = {"source": "unknown", "relation": "unknown"}
    match = re.search(r"^\[MC_BUILD commit=([0-9a-f]{40}|unknown) state=(clean|modified|unknown) "
                      r"channel=(ci|local|unknown)\]$", report, re.M)
    if match:
        rev, state, channel = match.groups()
        result.update(source="embedded", commit=rev, state=state, channel=channel)
        if state != "clean" or rev == "unknown":
            return result
    else:
        ids = set(re.findall(r"ModernCore[^|\n]*?\bPE=([0-9A-F]{8}_[0-9A-F]{8})\b", report))
        if len(ids) != 1:
            return result
        result["pe"] = ids.pop()
        if not archive:
            return result
        candidates = sorted(archived_builds(archive, result["pe"]))
        result["candidates"] = candidates
        if len(candidates) != 1:
            return result
        rev = candidates[0]
        result["source"] = "pe_candidate"
    try:
        sha = git("rev-parse", "--verify", rev + "^{commit}")
        head = git("rev-parse", "--verify", "HEAD")
        if sha and head:
            result.update(commit=sha, compared_to=head)
            if sha == head:
                result["relation"] = "same"
                result["runtime_sources"] = "same"
            elif git("merge-base", "--is-ancestor", sha, head) is not None:
                result["relation"] = "older"
                result["behind"] = int(git("rev-list", "--count", sha + ".." + head))
                result["newer_src_commits"] = git("log", "-20", "--format=%h", sha + ".." + head, "--", "src").split()
                changed = git("diff", "--name-only", sha, head, "--", "src", "build.bat",
                              "tools/gen_shaders.cpp", "tools/write_msvc_sources.ps1")
                if changed is not None:
                    result["runtime_sources"] = "changed" if changed else "same"
    except (OSError, ValueError, TypeError):
        pass
    return result


DRIVE_FIELDS = (
    "vehicle_flags dx_mm dy_mm dz_mm turn_mrad snaps wheel_fallback remote remote_missing remote_reversed "
    "remote_still remote_max_mm execs live alpha_first alpha_last alpha_back poses applied reason_mask slots "
    "age_max_us period_us pose_first pose_last pose_back rt_step_mm rt_dt_us rt_turn_mdeg rt_reversed rt_still "
    "yaw_min_mrad yaw_max_mrad radar clip empty_clip cached_radar hiz_mask fast_cam vis_reset cpu_cut evicted "
    "tex_budget tex_fail rt_age_ms return_age_ms accepted_age_ms accepted_frame_lo31 accepted_replay").split()


def join_suffix(report, ticks, total, name):
    """Join a complete suffix on both IDs. Preserve the older trace if any row is incomplete."""
    tag = "MC_" + name.upper() + "_V1"
    units = " times=us" if name == "activity" else ""
    match = re.search(r"^\[" + tag + r" kept=(\d{1,10}) omitted=(\d{1,10})" + units + r"\]\n", report, re.M)
    if not match:
        return {"status": "absent"}
    body, end, _ = report[match.end():].partition("[/" + tag + "]")
    n = int(match[1])
    if not end or n > len(ticks) or n + int(match[2]) != total:
        return {"status": "incomplete"}
    allowed = ("world", "pre_render", "hud", "subtick", "sync", "submit", "main_pause", "game_event", "pads",
               "shader_hit", "shader_miss", "vb", "ib", "failed", "before_copy", "vehicle_step_mm", "cut_mask",
               "move_x", "move_y", "input_mask", "shader_key", "shader_max", "cf_mode", "cf_r", "cf_g", "cf_b",
               "remote_peds", "remote_peds_full", "subtick_world", "subtick_audio")
    try:
        parsed = []
        if name == "drive":
            allowed = DRIVE_FIELDS
        reader = csv.DictReader(body.splitlines())
        if not reader.fieldnames or len(set(reader.fieldnames)) != len(reader.fieldnames):
            return {"status": "invalid"}
        for row in reader:
            if len(parsed) >= n or None in row or any(not re.fullmatch(r"-?\d{1,20}", v or "") for v in row.values()):
                return {"status": "invalid"}
            tick = ticks[len(ticks) - n + len(parsed)]
            if (int(row["frame"]), int(row["seq"])) != (tick["frame"], tick["seq"]):
                return {"status": "mismatch"}
            parsed.append({key: int(row[key]) for key in allowed if key in row})
        if len(parsed) != n:
            return {"status": "incomplete"}
        for tick, row in zip(ticks[len(ticks)-n:], parsed):
            tick[name] = row
        return {"status": "ok", "kept": n, "omitted": int(match[2])}
    except (KeyError, ValueError, csv.Error):
        return {"status": "invalid"}


def drive_summary(rows, status):
    if status["status"] != "ok":
        return status
    reason_names = ("no_live no_snapshot wrong_seq no_vehicle no_anchor bad_slots stale camera_fallback "
                    "no_previous camera_snap interpolation_rejected upload_failed invalid_slot no_period tracker_gap").split()
    reasons, stops, reversals, events, maps = {}, 0, 0, [], []
    stats = dict(ticks_at_20hz=0, local_ticks=0, remote_reversals=0, missing_pose=0, no_exec=0)
    previous = None
    for tick in rows:
        if "drive" not in tick:
            continue
        d = tick["drive"]
        flags = d.get("vehicle_flags", 0)
        stats["ticks_at_20hz"] += tick["target_hz"] == 20
        stats["remote_reversals"] += d.get("remote_reversed", 0)
        stats["no_exec"] += d.get("execs") == 0
        marks = []
        if flags & 2:
            stats["local_ticks"] += 1
            if d.get("live") and not d.get("poses"):
                stats["missing_pose"] += 1
            for bit, label in enumerate(reason_names):
                if d.get("reason_mask", 0) & (1 << bit):
                    reasons[label] = reasons.get(label, 0) + 1
                    marks.append(label)
        delta = tuple(d.get(axis) for axis in ("dx_mm", "dy_mm", "dz_mm"))
        if flags & 8 and None not in delta and -2147483648 not in delta:
            length = math.hypot(*delta)
            dt = tick["work_us"] + tick.get("pace_us", 0)
            if dt and "pace_us" in tick:
                d["step_speed_m_s"] = round(1000 * length / dt, 2)
            if previous and flags & 16 and previous[0] + 1 == tick["frame"] and not tick.get("gap"):
                last = previous[2]
                if last > 20 and length == 0:
                    stops += 1
                    marks.append("zero_after_motion")
                if min(length, last) > 20 and sum(a*b for a, b in zip(delta, previous[1])) < -0.5 * length * last:
                    reversals += 1
                    marks.append("direction_reversal")
            previous = (tick["frame"], delta, length) if not tick.get("gap") else None
        else:
            previous = None
        for k in ("rt_reversed", "remote_reversed", "alpha_back", "pose_back", "snaps"):
            if d.get(k):
                marks.append(k)
        context = {k: tick[k] for k in ("frame", "seq", "elapsed_us", "target_hz", "work_us", "pace_us",
                   "camera", "gap", "rigid", "replay", "cl_reuse", "activity", "drive") if k in tick}
        if marks:
            events.append(dict(context, signals=marks))
        if any(d.get(k) for k in ("empty_clip", "tex_fail", "tex_budget", "vis_reset", "cpu_cut", "evicted")):
            maps.append(context)
    def rank(row):
        d = row["drive"]
        return (bool(set(row["signals"]) & {"zero_after_motion", "direction_reversal", "rt_reversed",
                                            "interpolation_rejected", "stale", "upload_failed"}),
                d.get("rt_step_mm", 0), row["work_us"])
    maps.sort(key=lambda row: (row["drive"].get("empty_clip", 0), row["drive"].get("tex_fail", 0),
                               row["drive"].get("cpu_cut", 0)), reverse=True)
    return dict(status, **stats, reasons=reasons, stops=stops, reversals=reversals, flagged_ticks=len(events),
                events=sorted(events, key=rank, reverse=True)[:10], map_ticks=len(maps), map_events=maps[:5])


def diagnostics(report):
    def numbers(line, names):
        pairs = re.findall(r"\b(\w+)=(-?\d{1,20}(?:\.\d{1,8})?)(?=[ \]]|$)", line)
        return {k: float(v) if "." in v else int(v) for k, v in pairs if k in names.split()}

    result = {}
    capture = re.search(r"^\[MC_CAPTURE version=(\d+) mode=(auto|manual|rage) (.*)\]$", report, re.M)
    if capture:
        result["capture"] = dict(numbers(capture[3], "elapsedMs targetMs"), mode=capture[2], version=int(capture[1]))
    for stream, line in re.findall(r"^\[MC_CADENCE stream=(render|sim) (.*)\]$", report, re.M):
        result.setdefault("cadence", {})[stream] = numbers(
            line, "intervals short long kept excessUs window minHistory minExtraUs minExtraPct")
    result["jitter"] = sorted(
        (dict(numbers(line, "frame dtUs baseUs prevUs nextUs execUs presentUs paceUs elapsedUs ordinal target replay"),
              stream=stream) for stream, line in re.findall(r"^\[MC_JITTER stream=(render|sim) (.*)\]$", report, re.M)[:96]),
        key=lambda r: r.get("elapsedUs", 0))
    for stream, line in re.findall(r"^\[MC_LATENCY stream=(render|sim) (.*)\]$", report, re.M):
        result[stream] = numbers(line, "n skipped p50Us p95Us p99Us p999Us maxUs low1 low01 stalls50 stallUs totalUs")
    cpu = re.search(r"^\[MC_CPU sampler=(ok|off|idle|empty|busy|open_failed|create_failed)(.*?)\]$", report, re.M)
    if cpu:
        result["cpu"] = dict(numbers(cpu[2], "samples idle failed capped sampleWallMs maxSampleMs"), sampler=cpu[1])
    for key, names in (("PRESENT", "focused gpuPaceMs peakGpuPaceMs peakFrame"),
                       ("MEMORY", "n privateStartMB privateEndMB privatePeakMB wsPeakMB freeVaMinMB pageFaults"),
                       ("GPU", "samples invalid saturated")):
        row = re.search(r"^\[MC_" + key + r" (.*)\]$", report, re.M)
        if row:
            result[key.lower()] = numbers(row[1], names)
    if "gpu" in result:
        for name, line in re.findall(r"^  pass=(retained|skin|custom|ffp|offscreen) (.*)$", report, re.M):
            result["gpu"][name] = numbers(line, "meanMs peakMs peakSeq")
    reserve = re.search(r"^\[MC_MAP_TEXTURE (.*)\]$", report, re.M)
    if reserve:
        counts = numbers(reserve[1], "dxt1Miss prepared misses unavailable unsupported contended noSlot budget empty")
        candidates = counts.pop("dxt1Miss", 0)
        if 0 <= counts.get("prepared", -1) <= candidates:
            counts["misses"] = candidates - counts["prepared"]
            result["map_texture_reserve"] = dict(candidates=candidates, **counts)
    incident_fields = ("frame seq syncUs submitUs pauseUs worldUs preUs hudUs subUs eventUs padsUs shaderKey "
                       "shaderMaxUs hitUs missUs vb ib failed skin bones empty pass target rtAgeMs returnAgeMs "
                       "acceptedAgeMs frameLo31 replay remotePedsUs remotePedsFullUs subtickWorldUs subtickAudioUs")
    result["incidents"] = [numbers(line, incident_fields)
                           for line in re.findall(r"^\[MC_INCIDENT (.*)\]$", report, re.M)[:10]]
    readback_phases = re.findall(r"^\[MC_READBACK_PHASES (.*)\]$", report, re.M)[:10]
    if readback_phases:
        fields = "frame seq calls enqueueUs queueUs preExecUs execUs prepareUs copyUs mapUs finishUs"
        result["readback_phases"] = [numbers(line, fields) for line in readback_phases]
    details = {(int(f), int(seq)): numbers(line, "mode vehicleStepCm prevCm prevTickMs cutVeh cutCam rbCount rbMs "
                "rbBeforeCopyMs rbMapMs rbWorstMs sceneSamples sameStack")
               for f, seq, line in re.findall(r"^  f=(\d{1,20}) seq=(\d{1,10}) (.*)$", report, re.M)[:10]}
    event_fields = ("entries forwarded simOnly nested totalUs peakUs peakUserUs peakKernelUs "
                    "stackSamples samplerWallUs")
    game_events = {(int(f), int(seq)): numbers(line, event_fields)
                   for f, seq, line in re.findall(r"^\[MC_GAME_EVENT frame=(\d{1,20}) seq=(\d{1,10}) (.*)\]$", report, re.M)[:10]}
    timings = re.findall(r"^    #\d\d f=(\d{1,20}) (work=.*)$", report, re.M)[:10]
    for i, event in enumerate(result["incidents"]):
        pair = (event.get("frame"), event.get("seq"))
        if pair in game_events:
            event["game_event"] = game_events[pair]
        if pair in details:
            event["detail"] = details[pair]
        if i < len(timings) and int(timings[i][0]) == pair[0]:
            line = timings[i][1].replace("ms ", " ").replace(")", " ")
            event["timing"] = numbers(line, "work pace game scene end2pre pres wait texCr texUp r p gap sceneStartMs")
    _, start, tail = report.partition("[MC_TIMING_V1 ")
    body, end, _ = tail.partition("[/MC_TIMING_V1]")
    if start and end:
        groups = result["sim_groups"] = {}
        current = None
        for line in body.splitlines():
            if line.startswith("[MC_SIM "):
                current = None
                match = re.match(r"\[MC_SIM class=(within|over|uncapped|gap) ", line)
                if match:
                    current = groups[match[1]] = numbers(line, "ticks valid workMs gameMs sceneMs postMs budgetMs paceMs slotMs textureMs")
                continue
            if current is None:
                continue
            if line.startswith("  reads "):
                current["reads"] = numbers(line, "surface vb ib failed untimedMap totalMs beforeCopyMs mapMs")
            if line.startswith("  mean "):
                current["mean"] = numbers(line, "rigid skin bones pass im3d worldText")
            op = re.match(r"  op=(world|preRender|hud|subtick|sync|submit|mainPause|gameEvent|pads|shaderHit|shaderMiss|"
                          r"remotePeds|remotePedsFull|subtickWorld|subtickAudio) ", line)
            if op:
                current.setdefault("operations", {})[op[1]] = numbers(line, "calls totalUs worstTickUs frame seq meanUsPerTick")
    return result


def trace_summary(report, at=None):
    header = re.search(r"^\[MC_TRACE_V1 (.+?)\]\n", report, re.M)
    if not header:
        return {"status": "absent"}
    if header[1] == "error=allocation":
        return {"status": "allocation_failed"}
    body, end, _ = report[header.end():].partition("[/MC_TRACE_V1]")
    if not end:
        return {"status": "incomplete"}
    meta = {k: int(v) for k, v in re.findall(r"(total|kept|omitted|unmatchedExec)=(\d{1,10})\b", header[1])}
    try:
        rows = []
        reader = csv.DictReader(body.splitlines())
        for row in reader:
            if len(rows) >= 8192 or None in row or any(not re.fullmatch(r"-?\d{1,20}", v or "") for v in row.values()):
                return {"status": "invalid"}
            rows.append({k: int(v) for k, v in row.items()})
        if len(rows) != meta["kept"] or meta["total"] != len(rows) + meta["omitted"]:
            return {"status": "incomplete"}
        # Only numeric fields from a fixed allowlist may leave the parser.
        fields = ("elapsed_us", "frame", "seq", "work_us", "game_us", "scene_us", "scene_valid",
                  "slot_us", "readback_us", "target_hz", "skin_items", "skin_failed_items",
                  "skin_submitted", "skin_culled", "skin_rejected", "direct", "prep", "replay", "cl_reuse")
        if any(not all(k in r for k in fields) for r in rows):
            return {"status": "invalid"}
        activity_status = join_suffix(report, rows, meta["total"], "activity")
        drive = drive_summary(rows, join_suffix(report, rows, meta["total"], "drive"))
        top = sorted(rows, key=lambda r: r["work_us"], reverse=True)[:5]
        skin_fields = ("skin_accepted", "skin_native", "skin_empty", "alpha_zero", "no_indices",
                       "geometry_fallback", "pose_fallback", "texture_fallback", "offscreen_native")
        fields += ("post_us", "pace_us", "present_us", "create_us", "upload_us", "map_us", "gap", "camera",
                   "rt_w", "rt_h", "cl_abort", "activity", "drive")
        result = dict(meta, status="ok", activity=activity_status, drive=drive,
                      slowest=[{k: r[k] for k in fields if k in r} for r in top],
                      no_render_observation=sum(not (r["direct"] or r["replay"] or r["cl_reuse"]) for r in rows),
                      failed_skin_items=sum(r["skin_failed_items"] for r in rows),
                      rejected_skin_instances=sum(r["skin_rejected"] for r in rows),
                      over_budget=sum(r["work_us"] * r["target_hz"] > 1_000_000 for r in rows))
        if rows:
            result["skin_counts"] = {k: sum(r[k] for r in rows) for k in skin_fields if k in rows[0]}
        if at is not None:
            target = at * 1_000_000
            context = fields + skin_fields + ("empty_verts", "empty_bones", "rigid", "pass", "hud_spans", "activity")
            result["within_50ms"] = [{k: r[k] for k in context if k in r}
                                     for r in rows if abs(r["elapsed_us"] - target) <= 50_000]
        return result
    except (KeyError, ValueError, csv.Error):
        return {"status": "invalid"}


RAGE_COLUMNS = {
    "S": "frame dt_us pace_us present_us target_hz create_us upload_us readbacks fonts".split(),
    "P": "frame dt_us exec_us present_us gpu_pace_us gpu_estimate_us bytes replay focused".split(),
    "R": ("frame seq width height ok enqueue_us queue_us pre_exec_us exec_us prepare_us copy_us map_us finish_us").split(),
    "E": ("seq flags width height draws hud_spans skin_submitted skin_culled skin_rejected cf_mode observed "
          "live pose slots_applied reasons age_us step_dt_us step_mm reversed radar empty_clip hiz_mask cpu_cut "
          "alpha_milli yaw_mrad pose_milli").split(),
}


def rage_summary(prefix, report, at):
    index = re.search(r"^\[MC_RAGE_INDEX total=(\d{1,10}) kept=(\d{1,10}) omitted=(\d{1,10})\]$", report, re.M)
    if not index:
        return {"status": "missing_index"}
    total, kept, omitted = map(int, index.groups())
    if kept > 65536 or total != kept + omitted:
        return {"status": "invalid_index"}
    result = dict(total=total, kept=kept, omitted=omitted, available=0)
    body, end, trailer = prefix.rpartition("[/MC_RAGE_V1]")
    if not end or trailer.strip("=\n\r \t") or "[MC_RAGE_ERROR" in report:
        return dict(result, status="missing_rows")
    _, header, data = body.rpartition("[MC_RAGE_V1 times=us]\n")
    # A server report can begin in the middle of a row. Recover only a verified contiguous suffix.
    lines = (data if header else body).splitlines()
    counts = dict.fromkeys(RAGE_COLUMNS, 0)
    target = at * 1e6 if at is not None else None
    selected, peak, previous_time = [], None, None
    for line in reversed(lines):
        if result["available"] == kept:
            break
        if len(line) > 384:
            continue
        parts = line.split(",")
        kind = parts[0]
        if kind not in RAGE_COLUMNS:
            continue
        if len(parts) != len(RAGE_COLUMNS[kind]) + 3 or any(
                not re.fullmatch(r"-?\d{1,20}", value) for value in parts[1:]):
            break
        ordinal, us, *values = map(int, parts[1:])
        if ordinal != total - result["available"] or us < 0 or (previous_time is not None and us > previous_time):
            break
        previous_time = us
        counts[kind] += 1
        result["available"] += 1
        if kind == "P" and values[-1] and (not peak or values[1] > peak["dt_us"]):
            peak = dict(zip(RAGE_COLUMNS[kind], values), elapsed_us=us)
        if target is not None and abs(us - target) <= 50000:
            selected.append(dict(zip(RAGE_COLUMNS[kind], values), elapsed_us=us, ordinal=ordinal, kind=kind))
    result.update(status="ok" if kept == result["available"] else "partial", counts=counts, worst_focused_present=peak)
    if target is not None:
        selected.sort(key=lambda row: abs(row["elapsed_us"] - target))
        result["events"] = sorted(selected[:128], key=lambda row: row["ordinal"])
        result["context_omitted"] = max(len(selected) - 128, 0)
    return result


# The bridge declines allocations with a plain warning, not with an [MC_*] block, and it usually does so before
# the forensic session marker - so the reason a mod stopped drawing is invisible in the rest of this summary.
REFUSAL_KINDS = (
    ("caps", "past the advertised"),
    ("address_space", "address space left"),
    ("cpu_size", "no representable CPU size"),
    ("alignment", "does not fit the 16-byte alignment"),
    ("arena_overflow", "AllocArena overflow"),
    ("cef_cap", "two matches of the clamp"),
)
# Every line that means "the bridge declined to do this" starts with one of these; the arena overflow is worded
# differently because it is a drop, not a refusal, and it still explains a command that never reached the GPU.
REFUSAL_TRIGGERS = ("refusing", "refused:", "AllocArena overflow")
# A line only counts when it carries a size, format, length or CPU mirror detail, so a reporter's note ("textures
# kept refusing to load") cannot end up in the summary that promises not to print notes.
REFUSAL_DETAIL = re.compile(r"fmt=0x[0-9A-Fa-f]+|\b\d{1,5}x\d{1,5}\b|\b\d+ MB CPU mirror\b"
                            r"|\blen=\d+|\bbytes=\d+")


def refusals(text):
    """Count the refusals in a log, by kind, with the first one verbatim (sizes and formats only)."""
    kinds = {}
    first = None
    for line in (text or "").splitlines():
        if not any(trigger in line for trigger in REFUSAL_TRIGGERS):
            continue
        if not REFUSAL_DETAIL.search(line):
            continue
        for kind, needle in REFUSAL_KINDS:
            if needle in line:
                kinds[kind] = kinds.get(kind, 0) + 1
                break
        else:
            kinds["other"] = kinds.get("other", 0) + 1
        if first is None:
            first = line.strip()[:200]
    return {"count": sum(kinds.values()), "kinds": kinds, "first": first} if kinds else {}


# A refused hook is one line - "PatchTrampoline: 0x... refused - prologue is ..., expected ... (owner) - disabled:
# <feature>" - and it is logged at boot, long before the forensic session marker, so the rest of this summary never
# sees it. The README already advertises the "- disabled: <feature>" suffix as the answer to "which feature did
# another plugin take down"; this is the code that reads it.
HOOK_REFUSAL = re.compile(
    r"^(?:\[\d\d:\d\d:\d\d\.\d+\]\s+\[WARN\]\s+\[T:\d+\]\s+)?"
    r"PatchTrampoline: 0x([0-9A-Fa-f]{8}) refused - prologue is [^,]+, expected [0-9A-Fa-f ]+ \((.+?)\)(?: - disabled: (.+?))?$",
    re.M,
)
MAX_HOOK_SITES = 16


def hooks_disabled(text):
    """Which features a refused hook turned off, at which site, and who owns the bytes instead."""
    text = text or ""
    sites = []
    features = {}
    without_feature = 0
    for match in HOOK_REFUSAL.finditer(text):
        address, owner, feature = match.group(1), match.group(2).strip(), (match.group(3) or "").strip()
        if feature:
            features[feature] = features.get(feature, 0) + 1
        else:
            without_feature += 1
        if len(sites) < MAX_HOOK_SITES:
            sites.append({"address": "0x" + address.upper(), "owner": owner, "feature": feature or None})
    if not sites:
        return {}
    return {"count": len(HOOK_REFUSAL.findall(text)), "features": features,
            "without_feature": without_feature, "sites": sites}


# The watchdog prints one line per hitch: how long the frame really took next to the running average,
# plus the split that says which side spent the time. A hitch whose sim share is the whole frame is CPU
# (scripts, CEF, streaming), not the presenter - that is the difference between "lower the resolution"
# and "some plugin eats the tick".
AUTO_HITCH = re.compile(r"AUTO_HITCH #\d+ detected: dt=([0-9.]+)ms \(avg=([0-9.]+)ms\) "
                        r"exec=([0-9.]+)ms pres=([0-9.]+)ms sim=([0-9.]+)ms", re.M)
# A hitch is called sim-bound when the sim share alone already blows a 60 Hz budget.
SIM_BOUND_MS = 16.7


def hitches(text):
    """Hitches over the session, worst first, with the side that spent the time."""
    rows = [{"dt_ms": float(dt), "avg_ms": float(avg), "exec_ms": float(exec_ms),
             "present_ms": float(pres), "sim_ms": float(sim)}
            for dt, avg, exec_ms, pres, sim in AUTO_HITCH.findall(text or "")]
    if not rows:
        return {}
    return {"count": len(rows),
            "worst": max(rows, key=lambda row: row["dt_ms"]),
            "sim_bound": sum(1 for row in rows if row["sim_ms"] >= SIM_BOUND_MS)}


# Camera continuity is printed in section 7m for both streams. PURE_REP carrying a bigger jerk than
# NEW_SIM means the interpolation between two sim frames is the rough one, not the physics step.
CAM_CONTINUITY = re.compile(r"^\s+(NEW_SIM|PURE_REP)\(st\)\s*n=\s*(\d+) \| maxDYaw=\s*([0-9.]+)deg "
                            r"\| maxJerk=\s*([0-9.]+)deg", re.M)
JUDDER_RING = re.compile(r"\[JUDDER_RING Worst True Jerk\] \(score=([0-9.]+)\)")


def camera_judder(text):
    """Worst camera yaw step and jerk per stream, plus the ring score for the worst stretch."""
    streams = {name.lower(): {"n": int(count), "max_dyaw_deg": float(yaw), "max_jerk_deg": float(jerk)}
               for name, count, yaw, jerk in CAM_CONTINUITY.findall(text or "")}
    if not streams:
        return {}
    score = JUDDER_RING.search(text or "")
    if score:
        streams["worst_score"] = float(score.group(1))
    return streams


# SLOW_READBACK is printed from d3d11_device_res.cpp with the phases only while a RAGE REC capture is on; otherwise
# the field reads "n/a". The eight values come in the order of ReadbackPhaseTicks::Part (readback_profile.h).
# The caller= field is deliberately not parsed: it is a module address, and the summary prints no addresses.
SLOW_READBACK = re.compile(r"SLOW_READBACK: (\d+(?:\.\d+)?)ms \[[^\]]*\] (\d{1,5})x(\d{1,5}) fmt=0x([0-9A-Fa-f]{1,8}) "
                           r"pool=\d+ path=\d+ frame=(\d+) slow=(\d+) phasesUs=(n/a|\d+(?:/\d+){7})(?=\s|$)", re.M)
PHASE_NAMES = ("enqueue", "queue", "pre_exec", "exec", "prepare", "copy", "map", "finish")


def slow_readbacks(text):
    """The slowest readback in the log, and how its time split when the RAGE REC capture measured the split."""
    rows = []
    for m in SLOW_READBACK.finditer(text or ""):
        phases = None if m[7] == "n/a" else dict(zip(PHASE_NAMES, (int(v) for v in m[7].split("/"))))
        rows.append({"ms": float(m[1]), "size": f"{m[2]}x{m[3]}", "format": "0x" + m[4].upper(),
                     "frame": int(m[5]), "slow": int(m[6]), "phases_us": phases})
    if not rows:
        return {}
    return {"count": len(rows), "measured": sum(1 for row in rows if row["phases_us"]),
            "worst": max(rows, key=lambda row: row["ms"])}


# SIM_GPU_IO is printed only on a frame spike or a long gap (main.cpp), and burstTop is "n/a" when no texture was
# created in that tick. burstTop holds only size, format and mip count, never a name.
SIM_GPU_IO = re.compile(r"SIM_GPU_IO: frame=(\d+) .*? creates=(\d+) .*? burstTop=(.+?) burstKinds=(\d+) "
                        r"burstUntracked=(\d+)\s*$", re.M)


def sim_gpu_io(text):
    """The load-screen burst with the most distinct texture kinds: one texture copied 2041 times, or 2041 kinds."""
    rows = [{"frame": int(m[1]), "creates": int(m[2]), "burst_top": m[3].strip(), "burst_kinds": int(m[4]),
             "burst_untracked": int(m[5])} for m in SIM_GPU_IO.finditer(text or "")]
    if not rows:
        return {}
    return {"count": len(rows), "worst": max(rows, key=lambda row: (row["burst_kinds"], row["creates"]))}


# FRAME is printed only while full logging is on (/mc log). gpuBound=1 means the presenter was waiting on the GPU.
FRAME_PACE = re.compile(r"FRAME id=\d+ replay=[01] .*? paceDepth=(\d+) gpuBound=([01])(?=\s|$)", re.M)


def frame_pace(text):
    depths = []
    gpu_bound = 0
    for m in FRAME_PACE.finditer(text or ""):
        depths.append(int(m[1]))
        gpu_bound += m[2] == "1"
    if not depths:
        return {}
    return {"frames": len(depths), "pace_depth_max": max(depths), "gpu_bound_frames": gpu_bound}


# FRAME carries focus= only with full logging on (/mc log). Time is the running sum of dt, so the result does not
# depend on wall-clock time or on midnight. An episode is a run of frames with focus=0 (the game window is not active).
FRAME_FOCUS = re.compile(r"FRAME id=\d+ replay=[01] dt=([\d.]+) .*? focus=([01])(?= |$)", re.M)


def focus_fps(text):
    """Average FPS while the game window is active and while it is not, and how long the inactive stretches last."""
    focused, unfocused = [0.0, 0], [0.0, 0]
    episodes, run, longest = 0, 0.0, 0.0
    for m in FRAME_FOCUS.finditer(text or ""):
        dt, active = float(m[1]), m[2] == "1"
        if not 0.0 < dt < 500.0:
            continue
        bucket = focused if active else unfocused
        bucket[0] += dt
        bucket[1] += 1
        if active:
            longest = max(longest, run)
            run = 0.0
        else:
            if run == 0.0:
                episodes += 1
            run += dt
    longest = max(longest, run)
    if not focused[1] and not unfocused[1]:
        return {}
    result = {"episodes": episodes, "longest_unfocused_s": round(longest / 1000.0, 2),
              "unfocused_s": round(unfocused[0] / 1000.0, 2)}
    if focused[1]:
        result["focused_fps"] = round(1000.0 * focused[1] / focused[0], 1)
    if unfocused[1]:
        result["unfocused_fps"] = round(1000.0 * unfocused[1] / unfocused[0], 1)
    return result


def summarize(text, archive=None, at=None):
    # The engine writes CRLF (log.cpp). Read from a file, Python already turns it into LF; from a zip or bytes it does
    # not, and then every ^...$ pattern in this file (MC_*, SLOW_READBACK, FRAME) silently misses its line.
    text = (text or "").replace("\r\n", "\n")
    starts = list(re.finditer(r"^ModernCore [^\n]*Forensic Debug Session \(", text, re.M))
    report = text[starts[-1].start():] if starts else text
    result = {"build": identity(report, archive), "trace": trace_summary(report, at)}
    result["diagnostics"] = diagnostics(report)
    if result["diagnostics"].get("capture", {}).get("mode") == "rage":
        result["rage"] = rage_summary(text[:starts[-1].start()] if starts else "", report, at)
    totals = re.search(r"^  Totals: (.+)$", report, re.M)
    if totals:
        result["totals"] = {key: float(value) for key, value in re.findall(
            r"\b(AvgSimHz|AvgFPS|AvgGpu|SimFrames|RepFrames|MinFreeVA)=([0-9]+(?:\.[0-9]+)?)", totals[1])}
    samples = []
    for line in report.splitlines():
        parts = line.split("|")
        if len(parts) == 8 and re.fullmatch(r"\s*\d+s\s*", parts[0]):
            try:
                hz = float(parts[2].split()[0])
                if math.isfinite(hz):
                    samples.append((int(parts[4].split()[0]), hz))
            except (IndexError, ValueError):
                continue
    found = refusals(text)
    if found:
        result["refusals"] = found
    disabled = hooks_disabled(text)
    if disabled:
        result["hooks_disabled"] = disabled
    # Whole text, not the last session: these lines are printed before the forensic marker, like the refusals.
    for key, found in (("slow_readback", slow_readbacks(text)), ("sim_gpu_io", sim_gpu_io(text)),
                       ("frame_pace", frame_pace(text)), ("hitches", hitches(text)),
                       ("camera_judder", camera_judder(text))):
        if found:
            result[key] = found
    focus = focus_fps(text)
    if focus:
        result["focus_fps"] = focus
    if samples:
        # The count is a snapshot, whereas SimHz covers the preceding interval.
        result["rigid_snapshots"] = {}
        for label, group in (("under_200", [hz for rigid, hz in samples if rigid < 200]),
                             ("over_1500", [hz for rigid, hz in samples if rigid > 1500])):
            if group:
                result["rigid_snapshots"][label] = dict(n=len(group), median_hz=round(statistics.median(group), 2))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--at", type=float, help="show ticks within 50 ms of this second from capture start")
    args = parser.parse_args()
    print(json.dumps(summarize(args.log.read_text(encoding="utf-8", errors="replace"), args.archive, args.at),
                     indent=2, allow_nan=False))
