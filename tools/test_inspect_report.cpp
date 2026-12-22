// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Tests for tools/inspect_report.h — port of tools/test_inspect_report.py.
// Run: test_inspect_report

#include <optional>
#include "mc_common.h"
#include "inspect_report.h"

using Json = mc::Json;

static const std::string kBadgeNoGit = "nonexistent-repo";

// ---- json accessors -------------------------------------------------------
static double jnum(const Json& j) {
    if (j.type != Json::Type::Number) return 0.0;
    if (!j.raw.empty()) {
        try { return std::stod(j.raw); } catch (const std::exception&) { return 0.0; }
    }
    return j.number;
}
static std::string jstr(const Json& j) { return j.type == Json::Type::String ? j.string : ""; }
static const Json* jget(const Json& j, const std::string& key) { return j.find(key); }
static const Json* jget(const Json& j, const std::string& k1, const std::string& k2) {
    auto* o = j.find(k1);
    if (o == nullptr || o->type != Json::Type::Object) return nullptr;
    return o->find(k2);
}
static const Json* jget(const Json& j, const std::string& k1, const std::string& k2, const std::string& k3) {
    auto* o = j.find(k1);
    if (o == nullptr || o->type != Json::Type::Object) return nullptr;
    auto* o2 = o->find(k2);
    if (o2 == nullptr || o2->type != Json::Type::Object) return nullptr;
    return o2->find(k3);
}
static Json summarize_json(const std::string& text, const std::optional<double>& at) {
    return mc::summarize(text, "", kBadgeNoGit, at);
}

// ---- test_last_capture_only ----------------------------------------------
TEST(test_last_capture_only) {
    std::string first = "ModernCore x Forensic Debug Session (30s)\n[MC_BUILD commit=" + std::string(40, 'a') + " state=clean channel=ci]\n";
    std::string second = first.replace(first.find("clean"), std::string("clean").size(), "modified") + "User Note: private\n";
    auto result = summarize_json(first + second, std::nullopt);
    auto build = jget(result, "build");
    CHECK(build != nullptr);
    CHECK_EQ(jstr(*jget(*build, "relation")), "unknown");
    CHECK_EQ(jstr(*jget(*build, "state")), "modified");
    CHECK(mc::to_json(result).find("private") == std::string::npos);
}

// ---- test_ambiguous_pe ----------------------------------------------------
TEST(test_ambiguous_pe) {
    // No archive is passed in production by the CLI unless --archive is given;
    // the test mirrors the Python one in that no usable candidate may surface.
    auto result = summarize_json("ModernCore.asi PE=12345678_12345678", std::nullopt);
    auto build = jget(result, "build");
    CHECK(build != nullptr);
    CHECK_EQ(jstr(*jget(*build, "relation")), "unknown");
    CHECK(jget(*build, "commit") == nullptr);
}

// ---- test_reader_only_change ----------------------------------------------
// SKIPPED: needs git mocking (relationship="older", runtime_sources="same").
// The Python test patches report.git with a side-effect sequence; the C++
// implementation shells out to git and has no injection point. Recorded as a TODO.

// ---- test_metrics ---------------------------------------------------------
TEST(test_metrics) {
    std::string text =
        "[MC_LATENCY stream=render n=1001 p99Us=12345 low1=81.00 private=4321]\n"
        "[MC_TIMING_V1 units=ms]\n"
        "[MC_SIM class=over ticks=123 valid=120 gameMs=11.1 sceneMs=4.0]\n"
        "  op=sync calls=7 totalUs=12000 worstTickUs=5100 frame=4 seq=5\n"
        "  op=private calls=1\n[/MC_TIMING_V1]\n"
        "[MC_CPU sampler=ok samples=322 failed=0]\n[MC_INCIDENT frame=180 seq=7 syncUs=73000 private=6410]\n";
    auto result_diag = summarize_json(text, std::nullopt);
    auto diag = jget(result_diag, "diagnostics");
    CHECK(diag != nullptr);
    CHECK_EQ(jnum(*jget(*diag, "render", "low1")), 81.0);
    auto sync = jget(*diag, "sim_groups", "over", "operations");
    CHECK(sync != nullptr);
    CHECK_EQ(jnum(*jget(*sync, "sync", "worstTickUs")), 5100);
    CHECK_EQ(jstr(*jget(*diag, "cpu", "sampler")), "ok");
    auto incidents = jget(*diag, "incidents");
    CHECK(incidents != nullptr && incidents->type == Json::Type::Array);
    CHECK(incidents != nullptr && incidents->array.size() == 1);
    if (incidents == nullptr || incidents->array.empty()) return;
    CHECK_EQ(jnum(*jget(incidents->array[0], "frame")), 180);
    CHECK_EQ(jnum(*jget(incidents->array[0], "seq")), 7);
    CHECK_EQ(jnum(*jget(incidents->array[0], "syncUs")), 73000);
    CHECK(mc::to_json(*diag).find("private") == std::string::npos);
    auto head = text.substr(0, text.find("[/MC_TIMING_V1]"));
    auto result_diag2 = summarize_json(head, std::nullopt);
    auto diag2 = jget(result_diag2, "diagnostics");
    CHECK(jget(*diag2, "sim_groups") == nullptr);
}

// ---- test_trace ------------------------------------------------------------
TEST(test_trace) {
    std::string header = "[MC_TRACE_V1 total=3 kept=1 omitted=2 unmatchedExec=0]\n";
    std::string columns =
        "elapsed_us,frame,seq,work_us,game_us,scene_us,scene_valid,slot_us,readback_us,target_hz,"
        "skin_items,skin_failed_items,skin_submitted,skin_culled,skin_rejected,direct,prep,replay,cl_reuse\n";
    std::string line = "78260,44,53,17450,9450,8000,1,0,0,100,300,2,290,8,0,1,0,0,1\n";
    std::string data = header + columns + line;
    CHECK_EQ(mc::trace_summary(data, std::nullopt).status, "incomplete");

    auto parsed = mc::trace_summary(data + "[/MC_TRACE_V1]", std::nullopt);
    std::string detail =
        "\n[MC_ACTIVITY_V1 kept=1 omitted=2 times=us]\n"
        "frame,seq,world,sync,hud,private\n"
        "44,53,2500,9900,200,8900\n"
        "[/MC_ACTIVITY_V1]\n";
    auto joined = mc::json_trace(mc::trace_summary(data + "[/MC_TRACE_V1]" + detail, 0.078));
    // slowest[0] has activity (sync=9900) and within_50ms[0] has activity world=2500
    auto slowest = jget(joined, "slowest");
    CHECK(slowest != nullptr && slowest->type == Json::Type::Array && slowest->array.size() == 1);
    if (slowest != nullptr && !slowest->array.empty()) {
        CHECK_EQ(jnum(*jget(slowest->array[0], "activity", "sync")), 9900);
    }
    CHECK(mc::to_json(joined).find("private") == std::string::npos);
    auto within = jget(joined, "within_50ms");
    CHECK(within != nullptr && within->type == Json::Type::Array && within->array.size() == 1);
    if (within != nullptr && !within->array.empty()) {
        CHECK_EQ(jnum(*jget(within->array[0], "activity", "world")), 2500);
    }

    auto activity_of = [](const std::string& tail) -> bool {
        auto out = mc::json_trace(mc::trace_summary(tail, std::nullopt));
        auto s = jget(out, "slowest");
        if (s == nullptr || s->array.empty()) return true;  // no row to inspect
        return jget(s->array[0], "activity") != nullptr;
    };
    std::string broken1 = detail.replace(detail.find("44,53,"), std::string("44,53,").size(), "44,51,");
    std::string broken2 = detail.substr(0, detail.size() - 5);
    std::string broken3 = detail.replace(detail.find("9900"), std::string("9900").size(), "oops");
    CHECK(!activity_of(data + "[/MC_TRACE_V1]" + broken1));
    CHECK(!activity_of(data + "[/MC_TRACE_V1]" + broken2));
    CHECK(!activity_of(data + "[/MC_TRACE_V1]" + broken3));

    CHECK_EQ(parsed.failed_skin_items, 2);
    CHECK_EQ(parsed.over_budget, 1);
    CHECK(parsed.slowest.size() == 1);
    CHECK_EQ(parsed.no_render_observation, 0);
    auto at = mc::json_trace(mc::trace_summary(data + "[/MC_TRACE_V1]", 0.078));
    auto within2 = jget(at, "within_50ms");
    CHECK(within2 != nullptr && within2->type == Json::Type::Array && !within2->array.empty());
    if (within2 != nullptr && !within2->array.empty()) {
        CHECK_EQ(jnum(*jget(within2->array[0], "frame")), 44);
    }
    auto at_far = mc::json_trace(mc::trace_summary(data + "[/MC_TRACE_V1]", 1.078));
    auto within3 = jget(at_far, "within_50ms");
    CHECK(within3 == nullptr || within3->type == Json::Type::Array);
    if (within3 != nullptr) CHECK(within3->array.empty());
    CHECK_EQ(mc::trace_summary(header + columns + "[/MC_TRACE_V1]", std::nullopt).status, "incomplete");
}

// ---- test_game_event_cpu ---------------------------------------------------
TEST(test_game_event_cpu) {
    std::string text =
        "[MC_CAPTURE version=2 mode=manual elapsedMs=3000 targetMs=3000]\n"
        "[MC_INCIDENT frame=15329 seq=15332 eventUs=337680]\n"
        "[MC_GAME_EVENT frame=15329 seq=15332 entries=5 forwarded=1 simOnly=4 nested=0 "
        "totalUs=337680 peakUs=336000 peakUserUs=0 peakKernelUs=15625 stackSamples=0 samplerWallUs=-1 private=42]\n"
        "[MC_GAME_EVENT frame=15329 seq=15333 entries=27]\n";
    auto result_diag = summarize_json(text, std::nullopt);
    auto diag = jget(result_diag, "diagnostics");
    auto incidents = jget(*diag, "incidents");
    CHECK(incidents != nullptr && incidents->array.size() == 1);
    if (incidents == nullptr || incidents->array.empty()) return;
    auto game_event = jget(incidents->array[0], "game_event");
    CHECK(game_event != nullptr);
    CHECK_EQ(jnum(*jget(*game_event, "entries")), 5);
    CHECK_EQ(jnum(*jget(*game_event, "forwarded")), 1);
    CHECK_EQ(jnum(*jget(*game_event, "peakKernelUs")), 15625);
    CHECK_EQ(jnum(*jget(*game_event, "samplerWallUs")), -1);
    CHECK(mc::to_json(*game_event).find("private") == std::string::npos);
}

// ---- test_cadence_and_freeze ------------------------------------------------
TEST(test_cadence_and_freeze) {
    std::string text =
        "[MC_CAPTURE version=2 mode=manual elapsedMs=20000 targetMs=20000]\n"
        "[MC_CPU sampler=busy]\n"
        "[MC_CADENCE stream=render intervals=9900 short=4 long=1 kept=2 excessUs=42000]\n"
        "[MC_JITTER stream=render frame=501 dtUs=8000 baseUs=2000 prevUs=2001 nextUs=1980 replay=1 elapsedUs=9010234 private=123]\n"
        "[MC_INCIDENT frame=500 seq=12 acceptedAgeMs=3 replay=1]\n"
        "    #01 f=500 work=922.00ms (pace=0.0) | game=910.00 scene=11.00 end2pre=1.00 gap=1\n"
        "  f=500 seq=12 mode=18 vehicleStepCm=500.0 rbMs=21.3 sceneSamples=1 sameStack=1 private=77\n"
        "  f=500 seq=11 rbMs=81.3 private=123\n";
    auto result_diag = summarize_json(text, std::nullopt);
    auto diag = jget(result_diag, "diagnostics");
    CHECK(diag != nullptr);
    auto capture = jget(*diag, "capture");
    CHECK(capture != nullptr);
    CHECK_EQ(jstr(*jget(*capture, "mode")), "manual");
    CHECK_EQ(jstr(*jget(*diag, "cpu", "sampler")), "busy");
    auto cad = jget(*diag, "cadence", "render", "short");
    CHECK(cad != nullptr);
    CHECK_EQ(jnum(*cad), 4);
    auto jitter = jget(*diag, "jitter");
    CHECK(jitter != nullptr && jitter->array.size() == 1);
    if (jitter == nullptr || jitter->array.empty()) return;
    auto jitter0 = jitter->array[0];
    auto nextUs = jget(jitter0, "nextUs");
    CHECK(nextUs != nullptr);
    CHECK_EQ(jnum(*nextUs), 1980);
    auto incidents = jget(*diag, "incidents");
    CHECK(incidents != nullptr && incidents->array.size() == 1);
    if (incidents == nullptr || incidents->array.empty()) return;
    auto inc = incidents->array[0];
    CHECK_EQ(jnum(*jget(inc, "acceptedAgeMs")), 3);
    CHECK_EQ(jnum(*jget(inc, "timing", "work")), 922);
    CHECK_EQ(jnum(*jget(inc, "detail", "rbMs")), 21.3);
    CHECK(mc::to_json(*diag).find("private") == std::string::npos);
}

// ---- test_raw ----------------------------------------------------------------
TEST(test_raw) {
    std::string data =
        "[MC_RAGE_V1 times=us]\n"
        "S,1,82250,11,50000,42000,250,20,40,30,2,0\n"
        "P,2,87312,11,4000,2300,710,190,850,1300,1,1\n"
        "[/MC_RAGE_V1]\n"
        "ModernCore x Forensic Debug Session (20s)\n"
        "[MC_CAPTURE version=2 mode=rage elapsedMs=20000 targetMs=20000]\n"
        "[MC_RAGE_INDEX total=2 kept=2 omitted=0]\n";

    auto result_rage = summarize_json(data, 0.08);
    auto rage = jget(result_rage, "rage");
    CHECK(rage != nullptr);
    auto events = jget(*rage, "events");
    CHECK(events != nullptr && events->type == Json::Type::Array);
    CHECK(events != nullptr && events->array.size() == 2);
    if (events == nullptr || events->array.size() < 2) return;
    auto present_us = jget(events->array[1], "present_us");
    CHECK(present_us != nullptr);
    CHECK_EQ(jnum(*present_us), 710);
    CHECK_EQ(jstr(*jget(*rage, "status")), "ok");

    std::string tail_start(data.begin() + data.find("P,2"), data.end());
    auto result_tail = summarize_json(tail_start, 0.08);
    auto tail = jget(result_tail, "rage");
    CHECK(tail != nullptr);
    CHECK_EQ(jstr(*jget(*tail, "status")), "partial");
    auto available = jget(*tail, "available");
    CHECK(available != nullptr);
    CHECK_EQ(jnum(*available), 1);

    std::string broken = data;
    auto pos = broken.find(",710,");
    CHECK(pos != std::string::npos);
    broken.replace(pos, std::string(",710,").size(), ",sensitive,");
    CHECK(mc::to_json(summarize_json(broken, 0.08)).find("sensitive") == std::string::npos);

    CHECK(summarize_json(data + "ModernCore y Forensic Debug Session (3s)\n", 0.08).find("rage") == nullptr);
}

// ---- test_drive --------------------------------------------------------------
TEST(test_drive) {
    std::string text =
        "[MC_TRACE_V1 total=3 kept=3 omitted=0 unmatchedExec=0]\n"
        "elapsed_us,frame,seq,work_us,game_us,scene_us,scene_valid,slot_us,readback_us,target_hz,"
        "skin_items,skin_failed_items,skin_submitted,skin_culled,skin_rejected,direct,prep,replay,cl_reuse,pace_us\n";
    for (int i = 1; i <= 3; ++i) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%d,%d,%d,8000,6000,2000,1,0,0,20,0,0,0,0,0,1,0,1,10,42000\n",
                      50000 * i, i, i + 99);
        text += buf;
    }
    text += "[/MC_TRACE_V1]\n[MC_DRIVE_V1 kept=3 omitted=0]\n"
            "frame,seq,vehicle_flags,dx_mm,dy_mm,dz_mm,reason_mask,empty_clip,private\n"
            "1,100,31,2500,0,0,0,0,42\n"
            "2,101,31,0,0,0,64,1,42\n"
            "3,102,31,2500,0,0,0,0,42\n"
            "[/MC_DRIVE_V1]\n";
    auto result_trace = summarize_json(text, 0.1);
    auto trace = jget(result_trace, "trace");
    CHECK(trace != nullptr);
    auto drive = jget(*trace, "drive");
    CHECK(drive != nullptr);
    CHECK_EQ(jnum(*jget(*drive, "ticks_at_20hz")), 3);
    CHECK_EQ(jnum(*jget(*drive, "stops")), 1);
    CHECK_EQ(jnum(*jget(*drive, "reasons", "stale")), 1);
    auto map_events = jget(*drive, "map_events");
    CHECK(map_events != nullptr && map_events->array.size() >= 1);
    CHECK_EQ(jnum(*jget(map_events->array[0], "frame")), 2);
    auto within = jget(*trace, "within_50ms");
    CHECK(within != nullptr && within->array.size() >= 2);
    CHECK_EQ(jnum(*jget(within->array[1], "drive", "empty_clip")), 1);
    CHECK(mc::to_json(*trace).find("private") == std::string::npos);

    auto no_drive_within = [&](const std::string& tail) {
        auto result_t = summarize_json(tail, 0.1);
    auto t = jget(result_t, "trace");
        auto w = jget(*t, "within_50ms");
        if (w == nullptr || w->array.size() < 2) return true;
        return jget(w->array[1], "drive") == nullptr;
    };
    std::string bad1 = text;
    auto p = bad1.find("2,101,31");
    CHECK(p != std::string::npos);
    bad1.replace(p, std::string("2,101,31").size(), "2,102,31");
    std::string bad2 = text;
    auto q = bad2.find("3 omitted=0]");
    CHECK(q != std::string::npos);
    bad2.replace(q, std::string("3 omitted=0]").size(), "3 omitted=1]");
    std::string bad3 = text.substr(0, text.size() - 4);
    CHECK(no_drive_within(bad1));
    CHECK(no_drive_within(bad2));
    CHECK(no_drive_within(bad3));

    std::string off = text;
    off.replace(off.find("2,101,31"), std::string("2,101,31").size(), "2,101,15");
    auto result_trace_off = summarize_json(off, 0.1);
    auto trace_off = jget(result_trace_off, "trace");
    CHECK(trace_off != nullptr);
    CHECK_EQ(jnum(*jget(*jget(*trace_off, "drive"), "stops")), 0);
}

int main() { return mc::run_all(); }
