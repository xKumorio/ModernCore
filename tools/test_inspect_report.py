# Copyright (c) 2026 Softik Inquisitor. SPDX-License-Identifier: CC-BY-NC-SA-4.0
import re
import unittest
from pathlib import Path
from unittest.mock import patch

import inspect_report as report

ROOT = Path(__file__).resolve().parents[1]


class InspectTests(unittest.TestCase):
    def test_last_capture_only(self):
        first = "ModernCore x Forensic Debug Session (30s)\n[MC_BUILD commit=" + "a"*40 + " state=clean channel=ci]\n"
        second = first.replace("clean", "modified") + "User Note: private\n"
        with patch.object(report, "git", side_effect=AssertionError):
            result = report.summarize(first + second)
        self.assertEqual(result["build"]["relation"], "unknown")
        self.assertEqual(result["build"]["state"], "modified")
        self.assertNotIn("private", str(result))

    def test_ambiguous_pe(self):
        with patch.object(report, "archived_builds", return_value=["abcdef1", "1234567"]):
            result = report.identity("ModernCore.asi PE=12345678_12345678", True)
        self.assertEqual(result["relation"], "unknown")
        self.assertNotIn("commit", result)

    def test_reader_only_change(self):
        sha = "a" * 40
        with patch.object(report, "git", side_effect=[sha, "b" * 40, "", "1", "", ""]):
            result = report.identity(f"[MC_BUILD commit={sha} state=clean channel=local]", None)
        self.assertEqual(result["relation"], "older")
        self.assertEqual(result["runtime_sources"], "same")

    def test_metrics(self):
        text = ("[MC_LATENCY stream=render n=1001 p99Us=12345 low1=81.00 private=4321]\n"
                "[MC_TIMING_V1 units=ms]\n"
                "[MC_SIM class=over ticks=123 valid=120 gameMs=11.1 sceneMs=4.0]\n"
                "  op=sync calls=7 totalUs=12000 worstTickUs=5100 frame=4 seq=5\n"
                "  op=remotePedsFull calls=1 totalUs=642 worstTickUs=642 frame=180 seq=7\n"
                "  op=private calls=1\n[/MC_TIMING_V1]\n"
                "[MC_CPU sampler=ok samples=322 failed=0]\n"
                "[MC_INCIDENT frame=180 seq=7 syncUs=73000 remotePedsFullUs=642 private=6410]\n")
        parsed = report.summarize(text)["diagnostics"]
        self.assertEqual(parsed["render"]["low1"], 81.0)
        self.assertEqual(parsed["sim_groups"]["over"]["operations"]["sync"]["worstTickUs"], 5100)
        self.assertEqual(parsed["sim_groups"]["over"]["operations"]["remotePedsFull"]["worstTickUs"], 642)
        self.assertEqual(parsed["cpu"]["sampler"], "ok")
        self.assertEqual(parsed["incidents"], [{"frame": 180, "seq": 7, "syncUs": 73000, "remotePedsFullUs": 642}])
        self.assertNotIn("private", str(parsed))
        self.assertNotIn("sim_groups", report.summarize(text.split("[/MC_TIMING_V1]")[0])["diagnostics"])

    def test_trace(self):
        header = "[MC_TRACE_V1 total=3 kept=1 omitted=2 unmatchedExec=0]\n"
        columns = ("elapsed_us,frame,seq,work_us,game_us,scene_us,scene_valid,slot_us,readback_us,target_hz,"
                   "skin_items,skin_failed_items,skin_submitted,skin_culled,skin_rejected,direct,prep,replay,cl_reuse\n")
        line = "78260,44,53,17450,9450,8000,1,0,0,100,300,2,290,8,0,1,0,0,1\n"
        data = header + columns + line
        self.assertEqual(report.trace_summary(data)["status"], "incomplete")
        parsed = report.trace_summary(data + "[/MC_TRACE_V1]")
        detail = ("\n[MC_ACTIVITY_V1 kept=1 omitted=2 times=us]\n"
                  "frame,seq,world,sync,hud,private,remote_peds,remote_peds_full,subtick_world\n"
                  "44,53,2500,9900,200,8900,0,642,1740\n[/MC_ACTIVITY_V1]\n")
        joined = report.trace_summary(data + "[/MC_TRACE_V1]" + detail, 0.078)
        self.assertEqual(joined["slowest"][0]["activity"]["sync"], 9900)
        self.assertNotIn("private", str(joined))
        self.assertEqual(joined["within_50ms"][0]["activity"]["world"], 2500)
        self.assertEqual(joined["within_50ms"][0]["activity"]["remote_peds_full"], 642)
        self.assertEqual(joined["within_50ms"][0]["activity"]["subtick_world"], 1740)
        for broken in (detail.replace("44,53,", "44,51,"), detail[:-5], detail.replace("9900", "oops")):
            bad = report.trace_summary(data + "[/MC_TRACE_V1]" + broken)
            self.assertNotIn("activity", bad["slowest"][0])
        self.assertEqual(parsed["failed_skin_items"], 2)
        self.assertEqual(parsed["over_budget"], 1)
        self.assertEqual(parsed["slowest"][0]["seq"], 53)
        self.assertEqual(parsed["no_render_observation"], 0)
        self.assertEqual(report.trace_summary(data + "[/MC_TRACE_V1]", 0.078)["within_50ms"][0]["frame"], 44)
        self.assertEqual(report.trace_summary(data + "[/MC_TRACE_V1]", 1.078)["within_50ms"], [])
        self.assertEqual(report.trace_summary(header + columns + "[/MC_TRACE_V1]")["status"], "incomplete")

    def test_game_event_cpu(self):
        text = ("[MC_CAPTURE version=2 mode=manual elapsedMs=3000 targetMs=3000]\n"
                "[MC_INCIDENT frame=15329 seq=15332 eventUs=337680]\n"
                "[MC_GAME_EVENT frame=15329 seq=15332 entries=5 forwarded=1 simOnly=4 nested=0 "
                "totalUs=337680 peakUs=336000 peakUserUs=0 peakKernelUs=15625 stackSamples=0 samplerWallUs=-1 private=42]\n"
                "[MC_GAME_EVENT frame=15329 seq=15333 entries=27]\n")
        row = report.summarize(text)["diagnostics"]["incidents"][0]["game_event"]
        self.assertEqual((row["entries"], row["forwarded"], row["peakKernelUs"], row["samplerWallUs"]), (5, 1, 15625, -1))
        self.assertNotIn("private", row)

    def test_cadence_and_freeze(self):
        text = ("[MC_CAPTURE version=2 mode=manual elapsedMs=20000 targetMs=20000]\n"
                "[MC_CPU sampler=busy]\n"
                "[MC_CADENCE stream=render intervals=9900 short=4 long=1 kept=2 excessUs=42000]\n"
                "[MC_JITTER stream=render frame=501 dtUs=8000 baseUs=2000 prevUs=2001 nextUs=1980 "
                "replay=1 elapsedUs=9010234 private=123]\n"
                "[MC_INCIDENT frame=500 seq=12 acceptedAgeMs=3 replay=1]\n"
                "    #01 f=500 work=922.00ms (pace=0.0) | game=910.00 scene=11.00 end2pre=1.00 gap=1\n"
                "  f=500 seq=12 mode=18 vehicleStepCm=500.0 rbMs=21.3 sceneSamples=1 sameStack=1 private=77\n"
                "  f=500 seq=11 rbMs=81.3 private=123\n")
        d = report.summarize(text)["diagnostics"]
        self.assertEqual(d["capture"]["mode"], "manual")
        self.assertEqual(d["cpu"]["sampler"], "busy")
        self.assertEqual(d["cadence"]["render"]["short"], 4)
        self.assertEqual(d["jitter"][0]["nextUs"], 1980)
        self.assertEqual(d["incidents"][0]["acceptedAgeMs"], 3)
        self.assertEqual(d["incidents"][0]["timing"]["work"], 922)
        self.assertEqual(d["incidents"][0]["detail"]["rbMs"], 21.3)
        self.assertNotIn("private", str(d))

    def test_raw(self):
        data = ("[MC_RAGE_V1 times=us]\nS,1,82250,11,50000,42000,250,20,40,30,2,0\n"
                "P,2,87312,11,4000,2300,710,190,850,1300,1,1\n[/MC_RAGE_V1]\n"
                "ModernCore x Forensic Debug Session (20s)\n"
                "[MC_CAPTURE version=2 mode=rage elapsedMs=20000 targetMs=20000]\n"
                "[MC_RAGE_INDEX total=2 kept=2 omitted=0]\n")
        self.assertEqual(report.summarize(data, at=0.08)["rage"]["events"][1]["present_us"], 710)
        self.assertEqual(report.summarize(data, at=0.08)["rage"]["status"], "ok")
        tail = report.summarize(data[data.index("P,2"):], at=0.08)["rage"]
        self.assertEqual((tail["status"], tail["available"]), ("partial", 1))
        broken = data.replace(",710,", ",sensitive,")
        self.assertNotIn("sensitive", str(report.summarize(broken, at=0.08)))
        self.assertNotIn("rage", report.summarize(data + "ModernCore y Forensic Debug Session (3s)\n"))

    def test_submit_readback_phases_survive_truncated_rage_rows(self):
        data = ("[MC_RAGE_V1 times=us]\nS,1,10000,11,50000,0,0,60,0,0,1,0\n"
                "R,2,55000,11,19,512,512,1,45,300,120,2400,170,20,600,100\n"
                "P,3,56500,11,4000,2300,710,190,850,1300,1,1\n[/MC_RAGE_V1]\n"
                "ModernCore x Forensic Debug Session (20s)\n"
                "[MC_CAPTURE version=2 mode=rage elapsedMs=20000 targetMs=20000]\n"
                "[MC_RAGE_INDEX total=3 kept=3 omitted=0]\n"
                "[MC_READBACK_PHASES frame=11 seq=20 calls=1 enqueueUs=45 queueUs=300 preExecUs=120 "
                "execUs=2400 prepareUs=170 copyUs=20 mapUs=600 finishUs=100]\n")
        parsed = report.summarize(data, at=0.055)
        self.assertEqual(parsed["rage"]["status"], "ok")
        row = parsed["rage"]["events"][1]
        self.assertEqual((row["seq"], row["queue_us"], row["exec_us"], row["prepare_us"]), (19, 300, 2400, 170))
        tail = report.summarize(data[data.index("P,3"):])
        self.assertEqual(tail["diagnostics"]["readback_phases"][0]["execUs"], 2400)
        self.assertEqual(tail["rage"]["available"], 1)

    def test_map_texture_reserve_counts(self):
        prefix = "[MC_MAP_TEXTURE dxt1Miss=3220 prepared=691"
        baseline = report.diagnostics(prefix + "]\n")["map_texture_reserve"]
        self.assertEqual(baseline, {"candidates": 3220, "prepared": 691, "misses": 2529})
        current = report.diagnostics(prefix + " misses=2529 unavailable=0 unsupported=420 contended=5 "
                                     "noSlot=54 budget=50 empty=2000]\n")["map_texture_reserve"]
        self.assertEqual(sum(current[k] for k in ("unavailable", "unsupported", "contended", "noSlot", "budget", "empty")),
                         current["misses"])

    def test_drive(self):
        text = ("[MC_TRACE_V1 total=3 kept=3 omitted=0 unmatchedExec=0]\n"
                "elapsed_us,frame,seq,work_us,game_us,scene_us,scene_valid,slot_us,readback_us,target_hz,"
                "skin_items,skin_failed_items,skin_submitted,skin_culled,skin_rejected,direct,prep,replay,cl_reuse,pace_us\n")
        for i in range(1, 4):
            text += f"{50000*i},{i},{i+99},8000,6000,2000,1,0,0,20,0,0,0,0,0,1,0,1,10,42000\n"
        text += ("[/MC_TRACE_V1]\n[MC_DRIVE_V1 kept=3 omitted=0]\n"
                 "frame,seq,vehicle_flags,dx_mm,dy_mm,dz_mm,reason_mask,empty_clip,private\n"
                 "1,100,31,2500,0,0,0,0,42\n2,101,31,0,0,0,64,1,42\n3,102,31,2500,0,0,0,0,42\n[/MC_DRIVE_V1]\n")
        trace = report.trace_summary(text, 0.1)
        self.assertEqual(trace["drive"]["ticks_at_20hz"], 3)
        self.assertEqual(trace["drive"]["stops"], 1)
        self.assertEqual(trace["drive"]["reasons"]["stale"], 1)
        self.assertEqual(trace["drive"]["map_events"][0]["frame"], 2)
        self.assertEqual(trace["within_50ms"][1]["drive"]["empty_clip"], 1)
        self.assertNotIn("private", str(trace))
        for bad in (text.replace("2,101,31", "2,102,31"), text.replace("3 omitted=0]", "3 omitted=1]"), text[:-4]):
            self.assertNotIn("drive", report.trace_summary(bad, 0.1)["within_50ms"][1])
        off = text.replace("2,101,31", "2,101,15")
        self.assertEqual(report.trace_summary(off)["drive"]["stops"], 0)

    def test_refusals(self):
        text = (
            "upload of 16384x16384 fmt=0x15 needs a 1024 MB conversion copy with 512 MB of address space left, refusing\n"
            "readback of 8192x8192 fmt=0x15 needs a 256 MB conversion copy with 128 MB of address space left, refusing\n"
            "vertex buffer lock: 3584 MB CPU mirror with 512 MB of address space left, refusing\n"
            "texture refused: 20000x20000 is past the advertised 16384x16384 caps\n"
            "vertex buffer refused: len=4294967280 does not fit the 16-byte alignment\n"
            "FrameCmdBuffer::AllocArena overflow (bytes=65536, used=1048576)\n"
        )
        found = report.summarize(text)["refusals"]
        self.assertEqual(found["count"], 6)
        self.assertEqual(found["kinds"], {"address_space": 3, "caps": 1, "alignment": 1, "arena_overflow": 1})
        self.assertIn("16384x16384", found["first"])

    def test_note_that_mentions_refusing_is_not_a_refusal(self):
        text = "note: the textures kept refusing to load after the update\n"
        self.assertNotIn("refusals", report.summarize(text))

    def test_hooks_disabled(self):
        text = (
            "[22:27:18.377] [WARN] [T:22760] PatchTrampoline: 0x004A2C40 refused - prologue is E8 40 DA DD 01, expected 81 EC E8 01 00 "
            "(0x02280685 (?)) - disabled: FxPrimBP empty-emitter skip (CPU opt)\n"
            "PatchTrampoline: 0x005D9900 refused - prologue is 0F 84 11 22, expected 8B FF 55 8B "
            "(gta_sa.exe+0x1D9900) - disabled: sub-tick camera\n"
            "PatchTrampoline: 0x0072AB10 refused - prologue is E9 00 10 00 00, expected 55 8B EC "
            "(samp.dll+0x2AB10) - disabled: car envmap\n"
            "PatchTrampoline: 0x0040F100 refused - prologue is 90 90 90 90, expected 53 8B DC "
            "(d3d9.dll+0xF100)\n"
        )
        found = report.summarize(text)["hooks_disabled"]
        self.assertEqual(found["count"], 4)
        self.assertEqual(found["features"], {"FxPrimBP empty-emitter skip (CPU opt)": 1, "sub-tick camera": 1, "car envmap": 1})
        self.assertEqual(found["without_feature"], 1)
        self.assertEqual(found["sites"][0], {"address": "0x004A2C40",
                                             "owner": "0x02280685 (?)",
                                             "feature": "FxPrimBP empty-emitter skip (CPU opt)"})
        self.assertEqual(found["sites"][1], {"address": "0x005D9900",
                                             "owner": "gta_sa.exe+0x1D9900",
                                             "feature": "sub-tick camera"})
        self.assertIsNone(found["sites"][3]["feature"], "a hook refused without a feature name stays readable")

    def test_a_note_about_patchtrampoline_is_not_a_refused_hook(self):
        self.assertNotIn("hooks_disabled", report.summarize("note: PatchTrampoline keeps failing here\n"))
    def test_hook_refusal_pattern_follows_the_source(self):
        """The parser is anchored to a log format that lives in another file; if that moves, this fails."""
        patch_cpp = (ROOT / "src" / "core" / "patch.cpp").read_text(encoding="utf-8")
        self.assertIn("PatchTrampoline: 0x%08X refused", patch_cpp,
                      "the refusal line moved - HOOK_REFUSAL needs the same edit")
        note_h = (ROOT / "src" / "core" / "refusal_note.h").read_text(encoding="utf-8")
        self.assertIn('" - disabled: "', note_h,
                      "the - disabled: separator moved - HOOK_REFUSAL needs the same edit")

class ReadbackBurstPaceTests(unittest.TestCase):
    """Each format is checked against the source line that prints it, so a changed printf fails here, not in a report."""

    def source(self, relative):
        return (ROOT / relative).read_text(encoding="utf-8", errors="replace")

    def test_source_prints_the_formats_the_parser_reads(self):
        device = self.source("src/gfx/d3d11_device_res.cpp")
        self.assertIn('"SLOW_READBACK: %.1fms [%s] %ux%u fmt=0x%X pool=%u path=%u frame=%llu slow=%u phasesUs=%s caller=%s"',
                      device)
        self.assertIn('phaseUs[0] ? phaseUs : "n/a"', device, "the n/a fallback moved - sim_gpu_io and slow_readback need it")
        main = self.source("src/main.cpp")
        self.assertIn('"SIM_GPU_IO: frame=%llu texCrMs=%.2f creates=%u', main)
        self.assertIn('"burstTop=%s burstKinds=%u burstUntracked=%u"', main)
        pace = self.source("src/gfx/d3d11_presenter_pace.cpp")
        self.assertIn('"FRAME id=%llu replay=%d dt=%.2f exec=%.2f pres=%.2f gpu=%.2f cmd=%uKB paceWait=%.2f focus=%d '
                      'paceDepth=%u gpuBound=%d"', pace)

    def test_phase_names_match_the_source_enum(self):
        profile = self.source("src/core/readback_profile.h")
        members = [m.strip() for m in re.search(r"enum Part \{([^}]*)\}", profile)[1].split(",")]
        self.assertEqual(members[-1], "Count")
        self.assertEqual(len(members) - 1, len(report.PHASE_NAMES),
                         "ReadbackPhaseTicks::Part gained or lost a phase - PHASE_NAMES must follow it")

    def test_slow_readback_split_and_na(self):
        measured = ("SLOW_READBACK: 18.5ms [wait] 512x512 fmt=0x15 pool=1 path=2 frame=900 slow=3 "
                    "phasesUs=10/20/30/40/50/60/70/80 caller=gta_sa.exe+0x1D9900")
        plain = ("SLOW_READBACK: 9.0ms [wait] 256x256 fmt=0x15 pool=1 path=2 frame=901 slow=4 "
                 "phasesUs=n/a caller=gta_sa.exe+0x1")
        found = report.slow_readbacks(measured + "\n" + plain)
        self.assertEqual((found["count"], found["measured"]), (2, 1))
        self.assertEqual(found["worst"]["ms"], 18.5)
        self.assertEqual(found["worst"]["phases_us"]["map"], 70)
        self.assertEqual(found["worst"]["phases_us"]["enqueue"], 10)
        self.assertNotIn("caller", str(found))
        self.assertNotIn("gta_sa", str(found))
        only_plain = report.slow_readbacks(plain)
        self.assertEqual((only_plain["measured"], only_plain["worst"]["phases_us"]), (0, None))

    def test_slow_readback_rejects_a_truncated_split(self):
        self.assertEqual(report.slow_readbacks("SLOW_READBACK: 18.5ms [wait] 512x512 fmt=0x15 pool=1 path=2 frame=9 "
                                               "slow=3 phasesUs=10/20/30 caller=x"), {})

    def test_sim_gpu_io_burst(self):
        head = ("SIM_GPU_IO: frame=4411 texCrMs=2.10 creates=2041 peakCrMs=0.40 size=2048x2048 fmt=0x15 mips=1 "
                "rbAll=0 rbSim=0 rbMs=0.00 beforeCopyMs=0.00 mapMs=0.00 worstMs=0.00 failed=0 untimedMap=0 front=0 "
                "isolated=0 submit=0 direct=0 vb=0 ib=0 peakSurface=0x0 peakSurfaceMs=0.00 ")
        one_texture = head + "burstTop=256x256 fmt=0x15 mips=1 x2041 burstKinds=1 burstUntracked=0"
        many = head + "burstTop=512x512 fmt=0x15 mips=1 x3 burstKinds=900 burstUntracked=2"
        found = report.sim_gpu_io(one_texture + "\n" + many)
        self.assertEqual(found["count"], 2)
        self.assertEqual(found["worst"]["burst_kinds"], 900)
        self.assertEqual(found["worst"]["burst_top"], "512x512 fmt=0x15 mips=1 x3")
        self.assertEqual(found["worst"]["burst_untracked"], 2)
        self.assertEqual(found["worst"]["creates"], 2041)
        self.assertEqual(report.sim_gpu_io(head + "burstTop=n/a burstKinds=0 burstUntracked=0")["worst"]["burst_top"], "n/a")

    def test_frame_pace(self):
        text = ("FRAME id=10 replay=0 dt=16.67 exec=1.00 pres=0.50 gpu=0.81 cmd=12KB paceWait=1.72 focus=1 "
                "paceDepth=0 gpuBound=0\n"
                "FRAME id=11 replay=1 dt=16.70 exec=1.10 pres=0.40 gpu=0.90 cmd=12KB paceWait=1.00 focus=1 "
                "paceDepth=2 gpuBound=1\n"
                "FRAME id=12 replay=0 dt=16.60 exec=1.00 pres=0.50 gpu=0.80 cmd=12KB paceWait=0.10 focus=1 "
                "paceDepth=1 gpuBound=1\n")
        self.assertEqual(report.frame_pace(text), {"frames": 3, "pace_depth_max": 2, "gpu_bound_frames": 2})
        self.assertEqual(report.frame_pace(text.replace("\n", "\r\n")),
                         {"frames": 3, "pace_depth_max": 2, "gpu_bound_frames": 2})
        self.assertEqual(report.frame_pace("FRAME id=1 replay=0 dt=1 paceDepth=1 gpuBound=0x"), {})

    def test_fields_before_the_forensic_marker_are_read(self):
        before = ("[10:00:00.000] [T:1] SLOW_READBACK: 18.5ms [wait] 512x512 fmt=0x15 pool=1 path=2 frame=9 slow=3 "
                  "phasesUs=10/20/30/40/50/60/70/80 caller=x\n")
        text = before + "ModernCore x Forensic Debug Session (30s)\n[MC_BUILD commit=" + "a" * 40 + " state=clean channel=ci]\n"
        with patch.object(report, "identity", return_value={}):
            result = report.summarize(text)
        self.assertEqual(result["slow_readback"]["count"], 1)

    def test_crlf_text_summarizes_like_lf(self):
        # The engine writes CRLF. Every line of this corpus must be read the same way with either ending.
        lines = [
            "[10:00:00.100] [WARN] [T:4] PatchTrampoline: 0x005D9900 refused - prologue is 0F 84 11 22 33, "
            "expected 8B FF 55 8B EC (gta_sa.exe+0x1D9900) - disabled: sub-tick camera",
            "[10:00:01.000] [WARN] [T:4] upload of 16384x16384 fmt=0x15 needs a 1024 MB conversion copy with "
            "512 MB of address space left, refusing",
            "ModernCore 1.5 beta Forensic Debug Session (30s)",
            "[MC_BUILD commit=" + "a" * 40 + " state=clean channel=ci]",
            "[MC_CAPTURE version=2 mode=manual elapsedMs=30000 targetMs=30000]",
            "[MC_INCIDENT frame=180 seq=7 syncUs=73000 remotePedsFullUs=642 private=6410]",
            "[10:00:05.000] [T:9] SLOW_READBACK: 18.5ms [wait] 512x512 fmt=0x15 pool=1 path=2 frame=900 slow=3 "
            "phasesUs=10/20/30/40/50/60/70/80 caller=gta_sa.exe+0x1D9900",
            "[10:00:07.000] [T:9] SIM_GPU_IO: frame=4411 texCrMs=2.10 creates=2041 peakCrMs=0.40 size=2048x2048 "
            "fmt=0x15 mips=1 burstTop=256x256 fmt=0x15 mips=1 x2041 burstKinds=1 burstUntracked=0",
            "[10:00:08.000] [T:9] FRAME id=10 replay=0 dt=16.67 exec=1.00 pres=0.50 gpu=0.81 cmd=12KB paceWait=1.72 "
            "focus=1 paceDepth=2 gpuBound=1",
        ]
        lf = "\n".join(lines) + "\n"
        with patch.object(report, "identity", return_value={}):
            self.assertEqual(report.summarize(lf.replace("\n", "\r\n")), report.summarize(lf))
        self.assertEqual(report.summarize(lf)["slow_readback"]["count"], 1)
        self.assertEqual(report.summarize(lf)["frame_pace"]["gpu_bound_frames"], 1)

    def test_absent_fields_add_no_keys(self):
        with patch.object(report, "identity", return_value={}):
            result = report.summarize("ModernCore x Forensic Debug Session (30s)\n")
        for key in ("slow_readback", "sim_gpu_io", "frame_pace"):
            self.assertNotIn(key, result)


class FocusFpsTests(unittest.TestCase):
    def frame(self, dt, focus):
        return (f"[00:00:00.000] [T:9] FRAME id=1 replay=0 dt={dt:.2f} exec=1.00 pres=0.50 gpu=0.81 cmd=12KB "
                f"paceWait=0.10 focus={focus} paceDepth=0 gpuBound=0\n")

    def test_fps_inside_and_outside_focus(self):
        text = self.frame(10, 1) * 3 + self.frame(20, 0) * 2 + self.frame(10, 1)
        found = report.focus_fps(text)
        self.assertEqual(found["focused_fps"], 100.0)
        self.assertEqual(found["unfocused_fps"], 50.0)
        self.assertEqual((found["episodes"], found["longest_unfocused_s"], found["unfocused_s"]), (1, 0.04, 0.04))

    def test_two_episodes_are_counted_separately(self):
        text = self.frame(20, 0) + self.frame(10, 1) + self.frame(20, 0) + self.frame(20, 0)
        self.assertEqual(report.focus_fps(text)["episodes"], 2)

    def test_source_still_prints_focus(self):
        pace = (ROOT / "src/gfx/d3d11_presenter_pace.cpp").read_text(encoding="utf-8", errors="replace")
        self.assertIn("paceWait=%.2f focus=%d paceDepth=%u gpuBound=%d", pace)

    def test_no_focus_field_adds_no_key(self):
        with patch.object(report, "identity", return_value={}):
            result = report.summarize("ModernCore x Forensic Debug Session (30s)\n")
        self.assertNotIn("focus_fps", result)

    def test_hitch_names_the_side_that_spent_the_time(self):
        text = ("[06:07:20.385] [WARN] [T:25072] AUTO_HITCH #2 detected: dt=75.19ms (avg=23.66ms) "
                "exec=3.90ms pres=0.19ms sim=24.39ms cmd=237KB dRB=0 dFull=12 dNoow=134 dFnt=0\n"
                "[05:58:37.342] [WARN] [T:25072] AUTO_HITCH #1 detected: dt=63.32ms (avg=11.21ms) "
                "exec=2.68ms pres=0.14ms sim=6.92ms cmd=117KB dRB=26 dFull=9 dNoow=110 dFnt=0\n")
        found = report.hitches(text)
        self.assertEqual(found["count"], 2)
        self.assertEqual(found["worst"]["dt_ms"], 75.19)
        self.assertEqual(found["worst"]["sim_ms"], 24.39)
        # Only the second one spent more than a 60 Hz budget inside the sim step alone.
        self.assertEqual(found["sim_bound"], 1)
        self.assertEqual(report.hitches("no hitches here\n"), {})

    def test_camera_judder_separates_replay_from_sim(self):
        text = ("[7m. ULTRA-DEEP CAMERA / SUBTICK / PACING / INPUT FORENSICS]\n"
                "    NEW_SIM(st)  n=  1496 | maxDYaw= 5.87deg | maxJerk= 5.87deg (>0.25: 297 >0.50: 177) | maxPos=30.1cm\n"
                "    PURE_REP(st) n=  8579 | maxDYaw=10.26deg | maxJerk=62.27deg (>0.25: 646 >0.50: 265) | maxPos=59.9cm\n"
                "  [JUDDER_RING Worst True Jerk] (score=62.27):\n")
        found = report.camera_judder(text)
        self.assertEqual(found["pure_rep"]["n"], 8579)
        self.assertEqual(found["pure_rep"]["max_jerk_deg"], 62.27)
        self.assertEqual(found["new_sim"]["max_jerk_deg"], 5.87)
        self.assertEqual(found["worst_score"], 62.27)
        self.assertEqual(report.camera_judder("nothing measured\n"), {})



if __name__ == "__main__":
    unittest.main()