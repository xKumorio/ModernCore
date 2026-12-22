// Copyright (c) 2026 Softik Inquisitor. SPDX-License-Identifier: CC-BY-NC-SA-4.0
// Summarize the last ModernCore session as JSON without printing notes, paths or
// player data.
//
// Python port of tools/inspect_report.py (reads the log, never touches the player).
// Read-only: no executables are loaded and no network access is needed.
#pragma once

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <set>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <iomanip>
#include <numeric>
#include <cstdlib>
#include <cmath>
#include "mc_common.h"

namespace mc {

// Python re.M semantics: ^ and $ match at line boundaries. i.e. matches also
// need the flag on std::regex (std::regex_constants::move_anchor).
inline std::regex re_m(const std::string& pattern) {
    return std::regex(pattern, std::regex_constants::multiline);
}

// ---------------------------------------------------------------------------
// SHA-256 (for the legacy archive manifest check)
// ---------------------------------------------------------------------------
namespace sha256 {

inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

constexpr uint32_t kK[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x5ac42aed,0x6ed9eba1,0x79dc5ac8,0x7a6d6d04,0x84c87814,
    0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2,0xca273ece,0xd186b8c1,0xeada7bd5,
    0xf342e2d0,0x2007e14c,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,
};

inline std::string hex_of(const std::string& data) {
    // standard SHA-256 of the whole payload as one block stream.
    uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    uint64_t bitlen = (uint64_t)data.size() * 8;
    std::vector<uint8_t> msg(data.begin(), data.end());
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back((uint8_t)(bitlen >> (8 * i)));

    for (size_t block = 0; block < msg.size(); block += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t)msg[block + i * 4] << 24 | (uint32_t)msg[block + i * 4 + 1] << 16 |
                   (uint32_t)msg[block + i * 4 + 2] << 8 | (uint32_t)msg[block + i * 4 + 3];
        }
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + s1 + ch + kK[i] + w[i];
            uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = s0 + maj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    std::ostringstream ss;
    for (uint32_t v : h) {
        char buf[9];
        std::snprintf(buf, sizeof(buf), "%08x", v);
        ss << buf;
    }
    return ss.str();
}

}  // namespace sha256

// ---------------------------------------------------------------------------
// git + PE helpers (identity/archived builds)
// ---------------------------------------------------------------------------
struct GitResult {
    bool ok = false;
    std::string output;
};

inline GitResult git_run(const std::string& repo_root, const std::vector<std::string>& args) {
    std::ostringstream cmd;
    cmd << "git -C \"" << repo_root << "\"";
    for (const auto& a : args) cmd << " \"" << a << "\"";
    cmd << " 2>/dev/null";
    auto [code, out] = popen_capture(cmd.str());
    if (code != 0) return {false, ""};
    return {true, trim(out)};
}

inline std::vector<std::string> archived_builds(const std::string& archive, const std::string& pe) {
    std::vector<std::string> out;
    namespace fs = std::filesystem;
    std::string root = archive;
    std::vector<std::string> nightly_dirs;
    if (fs::is_directory(root)) {
        for (const auto& entry : fs::directory_iterator(root)) {
            if (!entry.is_directory()) continue;
            auto name = entry.path().filename().string();
            if (name.size() > 8 && name.rfind("nightly-", 0) == 0) nightly_dirs.push_back(entry.path().string());
        }
        std::sort(nightly_dirs.begin(), nightly_dirs.end(), [](const std::string& a, const std::string& b) {
            return fs::path(a).filename() < fs::path(b).filename();
        });
    }
    for (const auto& dir : nightly_dirs) {
        std::string rev = fs::path(dir).filename().string().substr(8);
        std::regex rev_re{re_m(R"(^[0-9a-f]{7,40}$)")};
        if (!std::regex_match(rev, rev_re)) continue;
        std::ifstream data_in(dir + "/Nightly.asi", std::ios::binary | std::ios::ate);
        if (!data_in) continue;
        auto size = data_in.tellg();
        data_in.seekg(0);
        std::string data(size, '\0');
        if (size > 0) data_in.read(data.data(), size);
        std::string manifest_path = archive + "/verified-" + rev + ".txt";
        auto manifest = read_text(manifest_path);
        // strip UTF-8 BOM, matching utf-8-sig
        if (manifest.size() >= 3 && (uint8_t)manifest[0] == 0xEF && (uint8_t)manifest[1] == 0xBB && (uint8_t)manifest[2] == 0xBF) manifest.erase(0, 3);
        std::vector<std::string> fields;
        for (size_t i = 0; i < manifest.size();) {
            auto j = manifest.find_first_not_of(" \t\r\n", i);
            if (j == std::string::npos) break;
            auto k = manifest.find_first_of(" \t\r\n", j);
            if (k == std::string::npos) { fields.push_back(manifest.substr(j)); break; }
            fields.push_back(manifest.substr(j, k - j));
            i = k;
        }
        std::string sha = sha256::hex_of(data);
        std::string expected_size = std::to_string(size);
        if (fields.size() != 3 || fields[0] != rev || fields[1] != sha || fields[2] != expected_size) continue;
        if (data.size() < 64) continue;
        auto pe_offset = *reinterpret_cast<const uint32_t*>(data.data() + 60);
        if (data.size() < 2 || data[0] != 'M' || data[1] != 'Z') continue;
        if (pe_offset + 4 > data.size()) continue;
        if (data.substr(pe_offset, 4) != "PE\0\0") continue;
        if (pe_offset + 8 + 4 > data.size() || pe_offset + 80 + 4 > data.size()) continue;
        auto stamp = *reinterpret_cast<const uint32_t*>(data.data() + pe_offset + 8);
        auto pe_size = *reinterpret_cast<const uint32_t*>(data.data() + pe_offset + 80);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%08X_%08X", (unsigned int)stamp, (unsigned int)pe_size);
        if (std::string(buf) == pe) out.push_back(rev);
    }
    return out;
}

struct BuildIdentity {
    std::string source = "unknown";
    std::string relation = "unknown";
    std::string commit;
    std::string state;
    std::string channel;
    std::string pe;
    std::vector<std::string> candidates;
    std::string compared_to;
    int behind = -1;
    std::vector<std::string> newer_src_commits;
    std::string runtime_sources;
    bool has_runtime_sources = false;
};

inline BuildIdentity identity(const std::string& report, const std::string& archive, const std::string& repo_root) {
    BuildIdentity result;
    // The CLI calls with archive as an empty string for "no archive".
    bool has_archive = !archive.empty();
    std::regex embed_re{re_m(R"(^\[MC_BUILD commit=([0-9a-f]{40}|unknown) state=(clean|modified|unknown) channel=(ci|local|unknown)\]$)")};
    std::smatch rex;
    bool found = std::regex_search(report, rex, embed_re);
    std::string rev;
    if (found) {
        rev = rex[1].str();
        auto state = rex[2].str();
        auto channel = rex[3].str();
        result.source = "embedded";
        result.commit = rev;
        result.state = state;
        result.channel = channel;
        if (state != "clean" || rev == "unknown") return result;
    } else {
        std::regex pe_re{re_m(R"(ModernCore[^|\n]*?\bPE=([0-9A-F]{8}_[0-9A-F]{8})\b)")};
        std::set<std::string> ids;
        auto search_begin = std::regex_iterator<std::string::const_iterator>(report.begin(), report.end(), pe_re);
        auto search_end = std::regex_iterator<std::string::const_iterator>();
        for (auto it = search_begin; it != search_end; ++it) ids.insert(it->str(1));
        if (ids.size() != 1) return result;
        result.pe = *ids.begin();
        if (!has_archive) return result;
        result.candidates = archived_builds(archive, result.pe);
        if (result.candidates.size() != 1) return result;
        rev = result.candidates[0];
        result.source = "pe_candidate";
    }
    // shared tail — mirrors the Python finally-block semantics
    std::string rev_commit_str;
    {
        auto r = git_run(repo_root, {"rev-parse", "--verify", rev + "^{commit}"});
        if (r.ok) rev_commit_str = r.output;
    }
    auto head_r = git_run(repo_root, {"rev-parse", "--verify", "HEAD"});
    std::string head = head_r.ok ? head_r.output : "";
    if (!rev_commit_str.empty() && !head.empty()) {
        result.commit = rev_commit_str;
        result.compared_to = head;
        if (rev_commit_str == head) {
            result.relation = "same";
            result.runtime_sources = "same";
            result.has_runtime_sources = true;
        } else {
            auto ancestor = git_run(repo_root, {"merge-base", "--is-ancestor", rev_commit_str, head});
            if (ancestor.ok) {
                result.relation = "older";
                auto behind = git_run(repo_root, {"rev-list", "--count", rev_commit_str + ".." + head});
                if (behind.ok) {
                    try { result.behind = std::stoi(behind.output); } catch (const std::exception&) { result.behind = -1; }
                } else {
                    result.behind = -1;
                }
                auto log = git_run(repo_root, {"log", "-20", "--format=%h", rev_commit_str + ".." + head, "--", "src"});
                if (log.ok) {
                    for (const auto& line : splitlines(log.output)) {
                        auto t = trim(line);
                        if (!t.empty()) result.newer_src_commits.push_back(t);
                    }
                }
                auto changed = git_run(repo_root, {"diff", "--name-only", rev_commit_str, head, "--", "src", "build.bat", "tools/gen_shaders.cpp", "tools/write_msvc_sources.ps1"});
                if (changed.ok) {
                    result.runtime_sources = trim(changed.output).empty() ? "same" : "changed";
                    result.has_runtime_sources = true;
                }
            }
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// numeric fields and CSV parsing
// ---------------------------------------------------------------------------
struct Quantity {
    double value = 0.0;
    bool is_float = false;
};

// Insertion-ordered fields container (preserves Python's dict semantics for
// JSON output key order). Behaves like std::map for read access but keeps
// the first-seen insertion order, last-wins on duplicate keys.
struct Fields {
    struct Entry { std::string first; Quantity second; };
    std::vector<Entry> data;

    size_t size() const { return data.size(); }
    bool empty() const { return data.empty(); }
    void clear() { data.clear(); }
    bool contains(const std::string& k) const {
        for (const auto& e : data) if (e.first == k) return true;
        return false;
    }
    size_t count(const std::string& k) const { return contains(k) ? 1 : 0; }
    const Quantity* find(const std::string& k) const {
        for (const auto& e : data) if (e.first == k) return &e.second;
        return nullptr;
    }
    Quantity* find(const std::string& k) {
        for (auto& e : data) if (e.first == k) return &e.second;
        return nullptr;
    }
    Quantity& at(const std::string& k) {
        for (auto& e : data) if (e.first == k) return e.second;
        throw std::out_of_range("Fields::at: " + k);
    }
    const Quantity& at(const std::string& k) const {
        for (const auto& e : data) if (e.first == k) return e.second;
        throw std::out_of_range("Fields::at: " + k);
    }
    Quantity& operator[](const std::string& k) {
        for (auto& e : data) if (e.first == k) return e.second;
        data.push_back({k, {}});
        return data.back().second;
    }
    const Quantity& operator[](const std::string& k) const {
        for (const auto& e : data) if (e.first == k) return e.second;
        static const Quantity sentinel{};
        return sentinel;
    }
    // Insert or overwrite (keeping original position).
    void set(const std::string& k, const Quantity& v) {
        for (auto& e : data) if (e.first == k) { e.second = v; return; }
        data.push_back({k, v});
    }
    void insert(const std::string& k, const Quantity& v) { set(k, v); }
    std::vector<Entry>::iterator begin() { return data.begin(); }
    std::vector<Entry>::iterator end() { return data.end(); }
    std::vector<Entry>::const_iterator begin() const { return data.begin(); }
    std::vector<Entry>::const_iterator end() const { return data.end(); }
    void clear_existing() { data.clear(); }
};

inline const Quantity* fields_get(const Fields& f, const std::string& k) {
    for (const auto& e : f.data) if (e.first == k) return &e.second;
    return nullptr;
}



struct Tick {
    Fields fields;
    Fields activity;
    Fields drive;
    bool has_activity = false;
    bool has_drive = false;
    std::vector<std::string> signals;
};

static const std::vector<std::string> kAllowedActivity = {
    "world", "pre_render", "hud", "subtick", "sync", "submit", "main_pause", "game_event", "pads",
    "shader_hit", "shader_miss", "vb", "ib", "failed", "before_copy", "vehicle_step_mm", "cut_mask",
    "move_x", "move_y", "input_mask", "shader_key", "shader_max", "cf_mode", "cf_r", "cf_g", "cf_b"};

static const std::vector<std::string> kDriveFields = {
    "vehicle_flags", "dx_mm", "dy_mm", "dz_mm", "turn_mrad", "snaps", "wheel_fallback", "remote",
    "remote_missing", "remote_reversed", "remote_still", "remote_max_mm", "execs", "live",
    "alpha_first", "alpha_last", "alpha_back", "poses", "applied", "reason_mask", "slots",
    "age_max_us", "period_us", "pose_first", "pose_last", "pose_back", "rt_step_mm", "rt_dt_us",
    "rt_turn_mdeg", "rt_reversed", "rt_still", "yaw_min_mrad", "yaw_max_mrad", "radar", "clip",
    "empty_clip", "cached_radar", "hiz_mask", "fast_cam", "vis_reset", "cpu_cut", "evicted",
    "tex_budget", "tex_fail", "rt_age_ms", "return_age_ms", "accepted_age_ms", "accepted_frame_lo31",
    "accepted_replay"};

static const std::vector<std::string> kReasonNames = {
    "no_live", "no_snapshot", "wrong_seq", "no_vehicle", "no_anchor", "bad_slots", "stale",
    "camera_fallback", "no_previous", "camera_snap", "interpolation_rejected", "upload_failed",
    "invalid_slot", "no_period", "tracker_gap"};

static const std::vector<std::string> kSkinFields = {
    "skin_accepted", "skin_native", "skin_empty", "alpha_zero", "no_indices",
    "geometry_fallback", "pose_fallback", "texture_fallback", "offscreen_native"};

static const std::vector<std::string> kGridFields = {
    "elapsed_us", "frame", "seq", "work_us", "game_us", "scene_us", "scene_valid",
    "slot_us", "readback_us", "target_hz", "skin_items", "skin_failed_items",
    "skin_submitted", "skin_culled", "skin_rejected", "direct", "prep", "replay", "cl_reuse"};

static const std::vector<std::string> kAppendedFields = {
    "post_us", "pace_us", "present_us", "create_us", "upload_us", "map_us", "gap", "camera",
    "rt_w", "rt_h", "cl_abort", "activity", "drive"};

static const std::vector<std::string> kExtraFields = {
    "empty_verts", "empty_bones", "rigid", "pass", "hud_spans", "activity"};

static std::vector<std::string> context_fields() {
    auto v = kGridFields;
    v.insert(v.end(), kAppendedFields.begin(), kAppendedFields.end());
    return v;
}

// Replicates Python's re.findall(r"\b(\w+)=(-?\d{1,20}(?:\.\d{1,8})?)(?=[ \]]|$)", line),
// retaining int/float distinction. Keys not in `names` are dropped.
inline Fields numbers(const std::string& line, const std::string& names) {
    std::vector<std::string> name_list;
    for (const auto& w : split(trim(names), " ")) if (!w.empty()) name_list.push_back(w);
    std::regex re{re_m(R"(\b([A-Za-z0-9_]+)=(-?[0-9]{1,20}(\.[0-9]{1,8})?)([ \]]|$))")};
    Fields out;
    std::vector<std::string> keys_in_line;
    auto begin = std::regex_iterator<std::string::const_iterator>(line.begin(), line.end(), re);
    auto end = std::regex_iterator<std::string::const_iterator>();
    for (auto it = begin; it != end; ++it) {
        auto key = it->str(1);
        auto val = it->str(2);
        if (std::find(name_list.begin(), name_list.end(), key) == name_list.end()) continue;
        bool is_float = val.find('.') != std::string::npos;
        double v = 0.0;
        try { v = std::stod(val); } catch (const std::exception&) { continue; }
        out[key] = {v, is_float};
    }
    (void)keys_in_line;
    return out;
}

inline bool all_int(const std::string& value) {
    std::regex re{re_m(R"(^-?[0-9]{1,20}$)")};
    return std::regex_match(value, re);
}

// Simple CSV reader for the [MC_ACTIVITY_V1]/[MC_DRIVE_V1]/[MC_TRACE_V1]/[MC_RAGE_V1] bodies.
// Mirrors Python's csv.DictReader for integer-only rows:
//   - first row is the header (duplicates are invalid)
//   - a row with more fields than the header is invalid
//   - a row with missing trailing fields is invalid
//   - every value must match -?\d{1,20}
struct CsvBody {
    std::vector<std::string> header;
    std::vector<std::map<std::string, std::string>> rows;
    bool valid = true;
};

inline CsvBody parse_csv(const std::string& body) {
    CsvBody out;
    std::vector<std::string> lines;
    for (const auto& line : splitlines(body)) {
        auto t = trim(line);
        if (t.empty()) continue;
        lines.push_back(t);
    }
    if (lines.empty()) return out;
    auto split_line = [](const std::string& line) {
        if (line.empty()) return std::vector<std::string>{};
        auto parts = split(line, ",");
        return parts;
    };
    auto header = split_line(lines[0]);
    if (header.empty()) return out;
    {
        std::set<std::string> seen_hdr;
        for (const auto& h : header) if (!seen_hdr.emplace(h).second) return {header, {}, false};
    }
    out.header = header;
    for (size_t i = 1; i < lines.size(); ++i) {
        auto parts = split_line(lines[i]);
        if (parts.size() > header.size()) return {header, {}, false};
        std::map<std::string, std::string> row;
        for (size_t j = 0; j < header.size(); ++j) {
            if (j < parts.size()) row[header[j]] = parts[j];
            else row[header[j]] = "";
        }
        if (parts.size() < header.size()) {
            // missing trailing fields: present as None — invalid downstream
            row["__MISSING__"] = "1";
            // mark as invalid: a None value anywhere fails the value check
            out.valid = false;
            // still return a best-effort row for diagnostics
            break;
        }
        out.rows.push_back(row);
    }
    if (!out.valid) return {header, {}, false};
    return out;
}

inline bool row_values_valid(const std::map<std::string, std::string>& row) {
    for (const auto& kv : row) {
        if (kv.first == "__MISSING__") return false;
        if (kv.second.empty()) return false;
        if (!all_int(kv.second)) return false;
    }
    return true;
}


// ---------------------------------------------------------------------------
// tag header helpers + uppercase
// ---------------------------------------------------------------------------
inline std::string upper_ascii(const std::string& s) {
    std::string out;
    for (unsigned char c : s) out.push_back((c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : (char)c);
    return out;
}

struct TagHeader {
    int kept = -1;
    int omitted = -1;
    size_t body_start = 0;
};

inline std::optional<TagHeader> find_tag_header(const std::string& report, const std::string& tag,
                                                const std::string& units) {
    std::string pattern = "^\\[" + tag + " kept=([0-9]{1,10}) omitted=([0-9]{1,10})" + units + "\\]$";
    std::regex re(pattern);
    size_t pos = 0;
    while (pos < report.size()) {
        auto nl = report.find('\n', pos);
        size_t end = nl == std::string::npos ? report.size() : nl;
        if (end > pos) {
            std::string line = report.substr(pos, end - pos);
            std::smatch m;
            if (std::regex_search(line, m, re) && !m[1].str().empty() && !m[2].str().empty()) {
                return TagHeader{std::stoi(m[1].str()), std::stoi(m[2].str()), end + 1};
            }
        }
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return std::nullopt;
}

// Joins a complete suffix onto the given ticks (mutated in place).
// Returns the status map; the filtered rows are applied to the ticks directly.
inline std::map<std::string, std::string> join_suffix_apply(const std::string& report,
                                                             std::vector<Tick>& ticks,
                                                             int total, const std::string& name) {
    std::string tag = "MC_" + upper_ascii(name) + "_V1";
    std::string units = (name == "activity") ? " times=us" : "";
    auto header = find_tag_header(report, tag, units);
    if (!header) return {{"status", "absent"}};
    std::string body;
    {
        auto tail = report.substr(header->body_start);
        auto close_pos = tail.find("[/" + tag + "]");
        if (close_pos == std::string::npos) return {{"status", "incomplete"}};
        body = tail.substr(0, close_pos);
    }
    int kept = header->kept;
    int omitted = header->omitted;
    if (kept > (int)ticks.size() || kept + omitted != total) return {{"status", "incomplete"}};
    auto allowed = (name == "drive") ? kDriveFields : kAllowedActivity;
    auto csv = parse_csv(body);
    if (!csv.valid) return {{"status", "invalid"}};
    std::vector<Fields> parsed;
    parsed.reserve(kept);
    std::regex val_re{re_m(R"(^-?[0-9]{1,20}$)")};
    for (const auto& row : csv.rows) {
        if ((int)parsed.size() >= kept) return {{"status", "invalid"}};
        for (const auto& kv : row) {
            if (kv.second.empty()) return {{"status", "invalid"}};
            if (!std::regex_match(kv.second, val_re)) return {{"status", "invalid"}};
        }
        auto tick = ticks[ticks.size() - kept + parsed.size()];
        auto frame_it = row.find("frame");
        auto seq_it = row.find("seq");
        if (frame_it == row.end() || seq_it == row.end()) return {{"status", "invalid"}};
        auto tick_frame = tick.fields.count("frame") ? tick.fields.at("frame").value : 0.0;
        auto tick_seq = tick.fields.count("seq") ? tick.fields.at("seq").value : 0.0;
        if (std::stod(frame_it->second) != tick_frame || std::stod(seq_it->second) != tick_seq) {
            return {{"status", "mismatch"}};
        }
        Fields filtered;
        for (const auto& key : allowed) {
            auto it = row.find(key);
            if (it == row.end()) continue;
            filtered[key] = {std::stod(it->second), false};
        }
        parsed.push_back(filtered);
    }
    if ((int)parsed.size() != kept) return {{"status", "incomplete"}};
    for (size_t i = 0; i < parsed.size(); ++i) {
        auto& tick = ticks[ticks.size() - kept + i];
        if (name == "activity") { tick.activity = parsed[i]; tick.has_activity = true; }
        else { tick.drive = parsed[i]; tick.has_drive = true; }
    }
    return {{"status", "ok"}, {"kept", std::to_string(kept)}, {"omitted", std::to_string(omitted)}};
}

inline Json json_quantity(const Quantity& q) {
    if (q.is_float) return Json::num_raw(python_repr_float(q.value));
    return Json::num(q.value);
}

inline Json json_fields(const Fields& fields) {
    Json j = Json::obj();
    for (const auto& kv : fields) j.set(kv.first, json_quantity(kv.second));
    return j;
}

inline Json json_tick(const Tick& tick, const std::vector<std::string>& names) {
    Json j = Json::obj();
    for (const auto& k : names) {
        if (k == "activity" && tick.has_activity) {
            j.set("activity", json_fields(tick.activity));
            continue;
        }
        if (k == "drive" && tick.has_drive) {
            j.set("drive", json_fields(tick.drive));
            continue;
        }
        auto it = tick.fields.find(k);
        if (it != nullptr) j.set(k, json_quantity(*it));
    }
    return j;
}

// ---------------------------------------------------------------------------
// drive summary (pure)
// ---------------------------------------------------------------------------
static const std::set<std::string> kHighPrioritySignals = {
    "zero_after_motion", "direction_reversal", "rt_reversed",
    "interpolation_rejected", "stale", "upload_failed"};

struct DriveContext {
    Fields fields;
    Fields activity;
    Fields drive;
    bool has_activity = false;
    bool has_drive = false;
};

struct DriveEvent {
    int frame = 0;
    DriveContext context;
    std::vector<std::string> signals;
    int rt_step_mm = 0;
    int work_us = 0;
    bool high_priority = false;
};

struct DriveOutcome {
    std::string status = "absent";
    int ticks_at_20hz = 0;
    int local_ticks = 0;
    int remote_reversals = 0;
    int missing_pose = 0;
    int no_exec = 0;
    std::map<std::string, int> reasons;
    int stops = 0;
    int reversals = 0;
    int flagged_ticks = 0;
    std::vector<DriveEvent> events;
    std::vector<DriveContext> map_events;
    int map_ticks = 0;
};

inline DriveOutcome drive_summary(std::vector<Tick>& ticks) {
    DriveOutcome out;
    struct Previous {
        int frame = 0;
        double delta[3] = {0.0, 0.0, 0.0};
        double length = 0.0;
    };
    Previous prev{0, {0.0, 0.0, 0.0}, 0.0};
    bool prev_valid = false;
    bool any_drive = false;

    for (const auto& tick : ticks) {
        if (!tick.has_drive) continue;
        any_drive = true;
        auto it_tgt = tick.fields.find("target_hz");
        if (it_tgt != nullptr && it_tgt->value == 20.0) out.ticks_at_20hz++;
        auto get = [&tick](const std::string& k, double fallback = 0.0) {
            auto it = tick.drive.find(k);
            return it == nullptr ? fallback : it->value;
        };
        auto get_opt = [&tick](const std::string& k) -> std::optional<double> {
            auto it = tick.drive.find(k);
            if (it == nullptr) return std::nullopt;
            return it->value;
        };
        int flags = (int)get("vehicle_flags");
        if (auto remote_rev = get_opt("remote_reversed")) out.remote_reversals += (int)*remote_rev;
        if (auto execs = get_opt("execs")) { if (*execs == 0.0) out.no_exec++; }
        std::vector<std::string> marks;
        if (flags & 2) {
            out.local_ticks++;
            if (get("live") && !get("poses")) out.missing_pose++;
            auto reason_mask = (int)get("reason_mask");
            for (size_t bit = 0; bit < kReasonNames.size(); ++bit) {
                if (reason_mask & (1 << bit)) {
                    out.reasons[kReasonNames[bit]]++;
                    marks.push_back(kReasonNames[bit]);
                }
            }
        }
        // delta
        auto dx = get_opt("dx_mm");
        auto dy = get_opt("dy_mm");
        auto dz = get_opt("dz_mm");
        bool delta_valid = dx && dy && dz;
        double delta[3] = {0.0, 0.0, 0.0};
        if (delta_valid) {
            delta[0] = (double)(int)std::round(*dx);
            delta[1] = (double)(int)std::round(*dy);
            delta[2] = (double)(int)std::round(*dz);
            if (delta[0] == -2147483648.0 || delta[1] == -2147483648.0 || delta[2] == -2147483648.0) delta_valid = false;
        }
        double length = 0.0;
        auto it_frame = tick.fields.find("frame");
        int frame_now = it_frame != nullptr ? (int)it_frame->value : 0;
        auto it_gap = tick.fields.find("gap");
        bool gap = it_gap != nullptr && it_gap->value != 0.0;
        auto it_work = tick.fields.find("work_us");
        auto it_pace = tick.fields.find("pace_us");
        double work_us = it_work != nullptr ? it_work->value : 0.0;
        double pace_us = it_pace != nullptr ? it_pace->value : 0.0;
        if (flags & 8 && delta_valid) {
            length = std::sqrt(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
            double dt = work_us + pace_us;
            if (dt > 0 && it_pace != nullptr) {
                double speed = 1000.0 * length / dt;
                const_cast<Fields&>(tick.drive)["step_speed_m_s"] = {speed, true};
            }
            if (prev_valid && flags & 16 && prev.frame + 1 == frame_now && !gap) {
                double last = prev.length;
                if (last > 20.0 && length == 0.0) {
                    out.stops++;
                    marks.push_back("zero_after_motion");
                }
                double m_min = std::min(length, last);
                if (m_min > 20.0) {
                    double dot = delta[0] * prev.delta[0] + delta[1] * prev.delta[1] + delta[2] * prev.delta[2];
                    if (dot < -0.5 * length * last) {
                        out.reversals++;
                        marks.push_back("direction_reversal");
                    }
                }
            }
            if (!gap) {
                prev = {frame_now, {delta[0], delta[1], delta[2]}, length};
                prev_valid = true;
            } else {
                prev_valid = false;
            }
        } else {
            prev_valid = false;
        }
        for (const auto& k : {"rt_reversed", "remote_reversed", "alpha_back", "pose_back", "snaps"}) {
            if (get(k) != 0.0) marks.push_back(k);
        }

        Fields ctx_fields;
        for (const auto& k : {"frame", "seq", "elapsed_us", "target_hz", "work_us", "pace_us", "camera", "gap", "rigid", "replay", "cl_reuse"}) {
            auto it = tick.fields.find(k);
            if (it != nullptr) ctx_fields[k] = *it;
        }
        DriveContext dctx;
        dctx.fields = ctx_fields;
        dctx.has_activity = tick.has_activity; dctx.activity = tick.activity;
        dctx.has_drive = tick.has_drive; dctx.drive = tick.drive;
        if (!marks.empty()) {
            DriveEvent ev;
            ev.frame = frame_now;
            ev.context = dctx;
            ev.signals = marks;
            ev.rt_step_mm = (int)get("rt_step_mm");
            ev.work_us = (int)work_us;
            for (const auto& s : marks) if (kHighPrioritySignals.count(s)) { ev.high_priority = true; break; }
            out.events.push_back(ev);
        }
        if (get("empty_clip") > 0 || get("tex_fail") > 0 || get("tex_budget") > 0 ||
            get("vis_reset") > 0 || get("cpu_cut") > 0 || get("evicted") > 0) {
            out.map_events.push_back(dctx);
        }
    }
    if (!any_drive) return out;
    out.flagged_ticks = (int)out.events.size();
    out.map_ticks = (int)out.map_events.size();
    std::stable_sort(out.events.begin(), out.events.end(), [&](const DriveEvent& x, const DriveEvent& y) {
        if (x.high_priority != y.high_priority) return x.high_priority > y.high_priority;
        if (x.rt_step_mm != y.rt_step_mm) return x.rt_step_mm > y.rt_step_mm;
        return x.work_us > y.work_us;
    });
    std::stable_sort(out.map_events.begin(), out.map_events.end(), [&](const DriveContext& x, const DriveContext& y) {
        auto g = [](const DriveContext& c, const std::string& k) {
            auto it = c.drive.find(k);
            return it == nullptr ? 0.0 : it->value;
        };
        auto a = std::pair<double, double>{g(x, "empty_clip"), 0.0}; // placeholder
        (void)a;
        auto e1 = g(x, "empty_clip"); auto f1 = g(x, "tex_fail"); auto c1 = g(x, "cpu_cut");
        auto e2 = g(y, "empty_clip"); auto f2 = g(y, "tex_fail"); auto c2 = g(y, "cpu_cut");
        if (e1 != e2) return e1 > e2;
        if (f1 != f2) return f1 > f2;
        return c1 > c2;
    });
    return out;
}

// JSON output helpers (Python json.dumps with indent=2)
// diagnostics
// ---------------------------------------------------------------------------
struct JitterEvent {
    std::string stream;
    Fields fields;
};

struct Incident {
    Fields fields;
    Fields game_event;
    Fields detail;
    Fields timing;
    bool has_game_event = false;
    bool has_detail = false;
    bool has_timing = false;
};

struct SimGroup {
    Fields numbers;
    Fields reads;
    Fields mean;
    std::map<std::string, Fields> operations;
    bool has_reads = false;
    bool has_mean = false;
};

struct DiagnosticsResult {
    bool has_capture = false;
    Fields capture_fields;
    std::string capture_mode;
    int capture_version = 0;
    std::map<std::string, Fields> cadence;
    std::vector<JitterEvent> jitter;
    std::map<std::string, Fields> stream_latency;
    bool has_cpu = false;
    std::string cpu_sampler;
    Fields cpu_fields;
    std::map<std::string, Fields> rows;      // present/memory/gpu
    std::vector<std::pair<std::string, Fields>> gpu_passes;   // retained/skin/custom/ffp/offscreen
    std::vector<Incident> incidents;
    std::map<std::pair<int, int>, Fields> details;
    std::map<std::pair<int, int>, Fields> game_events;
    std::map<std::string, SimGroup> sim_groups;
    bool has_sim_groups = false;
};

inline DiagnosticsResult diagnostics(const std::string& report) {
    DiagnosticsResult result;
    static const std::set<std::string> kCapModes = {"auto", "manual", "rage"};
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_CAPTURE version=([0-9]+) mode=(auto|manual|rage) (.*)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            result.capture_fields = numbers(m[3].str(), "elapsedMs targetMs");
            result.capture_mode = m[2].str();
            result.capture_version = std::stoi(m[1].str());
            result.has_capture = true;
            break;
        }
    }
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_CADENCE stream=(render|sim) (.*)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            result.cadence[m[1].str()] = numbers(m[2].str(), "intervals short long kept excessUs window minHistory minExtraUs minExtraPct");
        }
    }
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_JITTER stream=(render|sim) (.*)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            JitterEvent evt{m[1].str(), numbers(m[2].str(), "frame dtUs baseUs prevUs nextUs execUs presentUs paceUs elapsedUs ordinal target replay")};
            result.jitter.push_back(evt);
        }
        if ((int)result.jitter.size() >= 96) break;
    }
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_LATENCY stream=(render|sim) (.*)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            result.stream_latency[m[1].str()] = numbers(m[2].str(), "n skipped p50Us p95Us p99Us p999Us maxUs low1 low01 stalls50 stallUs totalUs");
        }
    }
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_CPU sampler=(ok|off|idle|empty|busy|open_failed|create_failed)(.*?)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            result.cpu_sampler = m[1].str();
            result.cpu_fields = numbers(m[2].str(), "samples idle failed capped sampleWallMs maxSampleMs");
            result.has_cpu = true;
            break;
        }
    }
    for (const auto& pair : {std::pair<std::string, std::string>{"PRESENT", "focused gpuPaceMs peakGpuPaceMs peakFrame"},
                             std::pair<std::string, std::string>{"MEMORY", "n privateStartMB privateEndMB privatePeakMB wsPeakMB freeVaMinMB pageFaults"},
                             std::pair<std::string, std::string>{"GPU", "samples invalid saturated"}}) {
        std::regex re(re_m("^\\[MC_" + pair.first + " (.*)\\]$"));
        for (const auto& line : splitlines(report)) {
            std::smatch m;
            if (std::regex_match(line, m, re)) {
                std::string key = pair.first;
                std::transform(key.begin(), key.end(), key.begin(), ::tolower);
                result.rows[key] = numbers(m[1].str(), pair.second);
                break;
            }
        }
    }
    // gpu per-pass sub-fields (only when the "gpu" row exists)
    if (result.rows.count("gpu")) {
        for (const auto& line : splitlines(report)) {
            std::regex re{re_m(R"(^  pass=(retained|skin|custom|ffp|offscreen) (.*)$)")};
            std::smatch m;
            if (std::regex_match(line, m, re)) {
                auto fields = numbers(m[2].str(), "meanMs peakMs peakSeq");
                result.gpu_passes.emplace_back(m[1].str(), fields);
            }
        }
    }
    // incidents
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_INCIDENT (.*)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            Incident inc;
            inc.fields = numbers(m[1].str(), "frame seq syncUs submitUs pauseUs worldUs preUs hudUs subUs eventUs padsUs shaderKey shaderMaxUs hitUs missUs vb ib failed skin bones empty pass target rtAgeMs returnAgeMs acceptedAgeMs frameLo31 replay");
            result.incidents.push_back(inc);
        }
        if ((int)result.incidents.size() >= 10) break;
    }
    // details
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^  f=([0-9]{1,20}) seq=([0-9]{1,10}) (.*)$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            auto key = std::pair<int, int>{std::stoi(m[1].str()), std::stoi(m[2].str())};
            result.details[key] = numbers(m[3].str(), "mode vehicleStepCm prevCm prevTickMs cutVeh cutCam rbCount rbMs rbBeforeCopyMs rbMapMs rbWorstMs sceneSamples sameStack");
        }
        if ((int)result.details.size() >= 10) break;
    }
    // game events
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^\[MC_GAME_EVENT frame=([0-9]{1,20}) seq=([0-9]{1,10}) (.*)\]$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            auto key = std::pair<int, int>{std::stoi(m[1].str()), std::stoi(m[2].str())};
            result.game_events[key] = numbers(m[3].str(), "entries forwarded simOnly nested totalUs peakUs peakUserUs peakKernelUs stackSamples samplerWallUs");
        }
        if ((int)result.game_events.size() >= 10) break;
    }
    // timings
    std::vector<std::pair<int, std::string>> timings;
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^    #[0-9]{2} f=([0-9]{1,20}) (work=.*)$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            timings.push_back({std::stoi(m[1].str()), m[2].str()});
        }
        if ((int)timings.size() >= 10) break;
    }
    // augment incidents with game_event / detail / timing
    for (size_t i = 0; i < result.incidents.size(); ++i) {
        auto& inc = result.incidents[i];
        auto frame_it = inc.fields.find("frame");
        auto seq_it = inc.fields.find("seq");
        if (frame_it == nullptr) continue;
        int frame = (int)frame_it->value;
        int seq = seq_it != nullptr ? (int)seq_it->value : -1;
        auto jkey = std::pair<int, int>{frame, seq};
        auto g_it = result.game_events.find(jkey);
        if (g_it != result.game_events.end()) {
            inc.game_event = g_it->second;
            inc.has_game_event = true;
        }
        auto d_it = result.details.find(jkey);
        if (d_it != result.details.end()) {
            inc.detail = d_it->second;
            inc.has_detail = true;
        }
        if ((int)i < (int)timings.size() && timings[i].first == frame) {
            auto line = timings[i].second;
            // replace "ms " with " " and ")" with " "
            std::string out;
            size_t pos = 0;
            while (pos < line.size()) {
                if (line.substr(pos, 3) == "ms ") { out += " "; pos += 3; }
                else if (line[pos] == ')') { out += " "; ++pos; }
                else { out += line[pos]; ++pos; }
            }
            inc.timing = numbers(out, "work pace game scene end2pre pres wait texCr texUp r p gap sceneStartMs");
            inc.has_timing = true;
        }
    }
    // sim groups
    auto marker_pos = report.find("[MC_TIMING_V1 ");
    if (marker_pos != std::string::npos) {
        auto tail_start = marker_pos + std::string("[MC_TIMING_V1 ").size();
        auto tail = report.substr(tail_start);
        auto close_pos = tail.find("[/MC_TIMING_V1]");
        if (close_pos != std::string::npos) {
            auto body = tail.substr(0, close_pos);
            result.has_sim_groups = true;
            SimGroup* current = nullptr;
            std::string current_class;
            for (const auto& line : splitlines(body)) {
                if (line.rfind("[MC_SIM ", 0) == 0) {
                    std::regex re{re_m("^\\[MC_SIM class=(within|over|uncapped|gap)")};
                    std::smatch m;
                    if (std::regex_search(line, m, re)) {
                        current_class = m[1].str();
                        current = &result.sim_groups[current_class];
                        current->numbers = numbers(line, "ticks valid workMs gameMs sceneMs postMs budgetMs paceMs slotMs textureMs");
                    } else {
                        current = nullptr;
                    }
                    continue;
                }
                if (current == nullptr) continue;
                if (line.rfind("  reads ", 0) == 0) {
                    current->reads = numbers(line, "surface vb ib failed untimedMap totalMs beforeCopyMs mapMs");
                    current->has_reads = true;
                }
                if (line.rfind("  mean ", 0) == 0) {
                    current->mean = numbers(line, "rigid skin bones pass im3d worldText");
                    current->has_mean = true;
                }
                std::regex op_re{re_m("^  op=(world|preRender|hud|subtick|sync|submit|mainPause|gameEvent|pads|shaderHit|shaderMiss)")};
                std::smatch opm;
                if (std::regex_search(line, opm, op_re)) {
                    current->operations[opm[1].str()] = numbers(line, "calls totalUs worstTickUs frame seq meanUsPerTick");
                }
            }
        }
    }
    // jitter ordering — sorted by elapsedUs ascending
    std::stable_sort(result.jitter.begin(), result.jitter.end(), [&](const JitterEvent& a, const JitterEvent& b) {
        auto get_elapsed = [](const JitterEvent& j) {
            auto it = j.fields.find("elapsedUs");
            return it == nullptr ? 0.0 : it->value;
        };
        return get_elapsed(a) < get_elapsed(b);
    });
    return result;
}

inline Json json_jitter_event(const JitterEvent& j) {
    Json j_out = Json::obj();
    for (const auto& kv : j.fields) j_out.set(kv.first, json_quantity(kv.second));
    j_out.set("stream", Json::str(j.stream));
    return j_out;
}

inline Json json_gpu_pass(const std::pair<std::string, Fields>& p) {
    Json j = Json::obj();
    for (const auto& kv : p.second) j.set(kv.first, json_quantity(kv.second));
    return j;
}

inline Json json_sim_group(const SimGroup& g) {
    Json j = Json::obj();
    for (const auto& kv : g.numbers) j.set(kv.first, json_quantity(kv.second));
    if (g.has_reads) j.set("reads", json_fields(g.reads));
    if (g.has_mean) j.set("mean", json_fields(g.mean));
    if (!g.operations.empty()) {
        Json ops = Json::obj();
        for (const auto& kv : g.operations) ops.set(kv.first, json_fields(kv.second));
        j.set("operations", ops);
    }
    return j;
}

inline Json json_incident(const Incident& inc) {
    Json j = Json::obj();
    for (const auto& kv : inc.fields) j.set(kv.first, json_quantity(kv.second));
    if (inc.has_game_event) j.set("game_event", json_fields(inc.game_event));
    if (inc.has_detail) j.set("detail", json_fields(inc.detail));
    if (inc.has_timing) j.set("timing", json_fields(inc.timing));
    return j;
}

inline Json json_diagnostics(const DiagnosticsResult& d) {
    Json j = Json::obj();
    if (d.has_capture) {
        Json cap = Json::obj();
        for (const auto& kv : d.capture_fields) cap.set(kv.first, json_quantity(kv.second));
        cap.set("mode", Json::str(d.capture_mode));
        cap.set("version", Json::num(d.capture_version));
        j.set("capture", cap);
    }
    if (!d.cadence.empty()) {
        Json cad = Json::obj();
        for (const auto& kv : d.cadence) cad.set(kv.first, json_fields(kv.second));
        j.set("cadence", cad);
    }
    {
        Json arr = Json::arr();
        for (const auto& e : d.jitter) arr.array.push_back(json_jitter_event(e));
        j.set("jitter", arr);
    }
    for (const auto& kv : d.stream_latency) j.set(kv.first, json_fields(kv.second));
    if (d.has_cpu) {
        Json cpu = Json::obj();
        for (const auto& kv : d.cpu_fields) cpu.set(kv.first, json_quantity(kv.second));
        cpu.set("sampler", Json::str(d.cpu_sampler));
        j.set("cpu", cpu);
    }
    for (const auto& kv : d.rows) {
        if (kv.first == "gpu") {
            Json gpu = Json::obj();
            for (const auto& kv2 : kv.second) gpu.set(kv2.first, json_quantity(kv2.second));
            for (const auto& p : d.gpu_passes) gpu.set(p.first, json_gpu_pass(p));
            j.set("gpu", gpu);
        } else {
            j.set(kv.first, json_fields(kv.second));
        }
    }
    {
        Json arr = Json::arr();
        for (const auto& inc : d.incidents) arr.array.push_back(json_incident(inc));
        j.set("incidents", arr);
    }
    if (d.has_sim_groups) {
        Json j_groups = Json::obj();
        for (const auto& kv : d.sim_groups) j_groups.set(kv.first, json_sim_group(kv.second));
        j.set("sim_groups", j_groups);
    }
    return j;
}

// ---------------------------------------------------------------------------
// rage summary
// ---------------------------------------------------------------------------
static const std::map<std::string, std::vector<std::string>> kRageColumns{
    {"S", {"frame", "dt_us", "pace_us", "present_us", "target_hz", "create_us", "upload_us", "readbacks", "fonts"}},
    {"P", {"frame", "dt_us", "exec_us", "present_us", "gpu_pace_us", "gpu_estimate_us", "bytes", "replay", "focused"}},
    {"E", {"seq", "flags", "width", "height", "draws", "hud_spans", "skin_submitted", "skin_culled", "skin_rejected", "cf_mode", "observed", "live", "pose", "slots_applied", "reasons", "age_us", "step_dt_us", "step_mm", "reversed", "radar", "empty_clip", "hiz_mask", "cpu_cut", "alpha_milli", "yaw_mrad", "pose_milli"}}};

struct RageEvent {
    std::string kind;
    int elapsed_us = 0;
    int ordinal = 0;
    Fields values;  // col order = kRageColumns[kind]
};

struct RageOutcome {
    std::string status = "missing_index";
    int total = 0;
    int kept = 0;
    int omitted = 0;
    int available = 0;
    Fields counts;  // S/P/E in stable order
    Fields peak;    // only set when has_peak
    bool has_peak = false;
    std::vector<RageEvent> events;
    int context_omitted = 0;
    bool has_events = false;
};

static std::string strip_chars(const std::string& s, const std::string& set) {
    size_t begin = 0;
    size_t end = s.size();
    while (begin < end && set.find(s[begin]) != std::string::npos) begin++;
    while (end > begin && set.find(s[end - 1]) != std::string::npos) end--;
    return s.substr(begin, end - begin);
}

inline RageOutcome rage_summary(const std::string& prefix, const std::string& report,
                                const std::optional<double>& at) {
    RageOutcome out;
    out.counts["S"] = {0, false};
    out.counts["P"] = {0, false};
    out.counts["E"] = {0, false};
    bool found_index = false;
    int total = 0, kept = 0, omitted = 0;
    std::regex idx_re{re_m(R"(^\[MC_RAGE_INDEX total=([0-9]{1,10}) kept=([0-9]{1,10}) omitted=([0-9]{1,10})\]$)")};
    for (const auto& line : splitlines(report)) {
        std::smatch m;
        if (std::regex_match(line, m, idx_re)) {
            found_index = true;
            total = std::stoi(m[1].str());
            kept = std::stoi(m[2].str());
            omitted = std::stoi(m[3].str());
            break;
        }
    }
    if (!found_index) return out;
    out.total = total; out.kept = kept; out.omitted = omitted;
    if (kept > 65536 || total != kept + omitted) {
        out.status = "invalid_index";
        return out;
    }
    const std::string sep = "[/MC_RAGE_V1]";
    auto sep_pos = prefix.rfind(sep);
    std::string body;
    bool has_sep = false;
    if (sep_pos != std::string::npos) {
        has_sep = true;
        body = prefix.substr(0, sep_pos);
        auto trailer = prefix.substr(sep_pos + sep.size());
        if (!strip_chars(trailer, "=\n\r \t").empty()) {
            out.status = "missing_rows";
            return out;
        }
    }
    if (!has_sep || (report.find("[MC_RAGE_ERROR") != std::string::npos)) {
        out.status = "missing_rows";
        return out;
    }
    const std::string v1 = "[MC_RAGE_V1 times=us]\n";
    auto marker_pos = body.rfind(v1);
    std::string data;
    if (marker_pos != std::string::npos) {
        data = body.substr(marker_pos + v1.size());
    } else {
        data = body;
    }
    std::vector<std::string> lines;
    for (const auto& l : splitlines(data)) {
        auto t = trim(l);
        if (!t.empty()) lines.push_back(t);
    }

    bool has_target = at.has_value();
    double target = has_target ? (*at) * 1e6 : 0.0;
    std::vector<RageEvent> selected;
    std::optional<int> previous_time;
    int available = 0;
    std::regex int_re{re_m(R"(^-?[0-9]{1,20}$)")};
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (available == kept) break;
        const auto& line = *it;
        if (line.size() > 384) continue;
        auto parts = split(line, ",");
        std::string kind = parts[0];
        if (kRageColumns.count(kind) == 0) continue;
        const auto& cols = kRageColumns.at(kind);
        if ((int)parts.size() != (int)cols.size() + 3) break;
        bool all_int = true;
        std::vector<int> values_strip;
        for (size_t i = 1; i < parts.size(); ++i) {
            if (!std::regex_match(parts[i], int_re)) { all_int = false; break; }
            values_strip.push_back(std::stoi(parts[i]));
        }
        if (!all_int) break;
        int ordinal = values_strip[0];
        int us = values_strip[1];
        std::vector<int> values(values_strip.begin() + 2, values_strip.end());
        if (ordinal != total - available) break;
        if (us < 0) break;
        if (previous_time.has_value() && us > *previous_time) break;
        previous_time = us;
        out.counts[kind] = {out.counts[kind].value + 1.0, false};
        available++;
        if (kind == "P" && !values.empty() && values.back() != 0) {
            double current_dt = (double)values[1];
            bool better = !out.has_peak
                || current_dt > out.peak["dt_us"].value;
            if (better) {
                out.peak.clear();
                for (size_t i = 0; i < cols.size(); ++i) out.peak[cols[i]] = {(double)values[i], false};
                out.peak["elapsed_us"] = {(double)us, false};
                out.has_peak = true;
            }
        }
        if (has_target && std::abs(us - target) <= 50000.0) {
            RageEvent ev;
            ev.kind = kind;
            ev.elapsed_us = us;
            ev.ordinal = ordinal;
            for (size_t i = 0; i < cols.size(); ++i) ev.values[cols[i]] = {(double)values[i], false};
            selected.push_back(ev);
        }
    }
    out.available = available;
    out.status = (kept == available) ? "ok" : "partial";
    if (has_target) {
        int total_before_cap = (int)selected.size();
        std::stable_sort(selected.begin(), selected.end(), [target](const RageEvent& a, const RageEvent& b) {
            double da = std::abs(a.elapsed_us - target);
            double db = std::abs(b.elapsed_us - target);
            if (da != db) return da < db;
            return a.ordinal < b.ordinal;
        });
        if ((int)selected.size() > 128) selected.resize(128);
        std::stable_sort(selected.begin(), selected.end(), [](const RageEvent& a, const RageEvent& b) {
            return a.ordinal < b.ordinal;
        });
        out.events = selected;
        out.has_events = true;
        out.context_omitted = std::max(total_before_cap - 128, 0);
    }
    return out;
}

inline Json json_rage_event(const RageEvent& ev) {
    Json j = Json::obj();
    for (const auto& kv : ev.values) j.set(kv.first, Json::num(kv.second.value));
    j.set("elapsed_us", Json::num(ev.elapsed_us));
    j.set("ordinal", Json::num(ev.ordinal));
    j.set("kind", Json::str(ev.kind));
    return j;
}

inline Json json_rage_outcome(const RageOutcome& out) {
    Json j = Json::obj();
    j.set("total", Json::num(out.total));
    j.set("kept", Json::num(out.kept));
    j.set("omitted", Json::num(out.omitted));
    j.set("available", Json::num(out.available));
    j.set("status", Json::str(out.status));
    Json counts = Json::obj();
    for (const auto& kv : out.counts) counts.set(kv.first, Json::num(kv.second.value));
    j.set("counts", counts);
    if (out.has_peak) {
        Json peak = Json::obj();
        for (const auto& kv : out.peak) peak.set(kv.first, Json::num(kv.second.value));
        j.set("worst_focused_present", peak);
    } else {
        j.set("worst_focused_present", Json{});
    }
    if (out.has_events) {
        Json arr = Json::arr();
        for (const auto& ev : out.events) arr.array.push_back(json_rage_event(ev));
        j.set("events", arr);
        j.set("context_omitted", Json::num(out.context_omitted));
    }
    return j;
}


// ---------------------------------------------------------------------------
// trace summary
// trace summary
// ---------------------------------------------------------------------------
struct TraceOutcome {
    std::string status = "absent";
    int total = 0, kept = 0, omitted = 0, unmatchedExec = 0;
    std::map<std::string, std::string> activity_status;
    std::map<std::string, std::string> drive_status;
    int no_render_observation = 0;
    int failed_skin_items = 0;
    int rejected_skin_instances = 0;
    int over_budget = 0;
    std::map<std::string, int> skin_counts;
    std::vector<Tick> slowest;
    std::vector<Tick> within_50ms;
    bool has_within = false;
    bool has_slowest = false;
    DriveOutcome drive_out;
};

static std::vector<std::string> skin_fields_vector() {
    return {"skin_accepted", "skin_native", "skin_empty", "alpha_zero", "no_indices", "geometry_fallback", "pose_fallback", "texture_fallback", "offscreen_native"};
}

inline TraceOutcome trace_summary(const std::string& report, const std::optional<double>& at) {
    TraceOutcome out;
    std::string header_text;
    std::regex header_re{re_m(R"(^\[MC_TRACE_V1 (.+?)\]$)")};
    for (const auto& line : splitlines(report)) {
        std::smatch m;
        if (std::regex_match(line, m, header_re) && !m[1].str().empty()) {
            header_text = m[1].str();
            break;
        }
    }
    if (header_text.empty()) return out;
    if (header_text == "error=allocation") {
        out.status = "allocation_failed";
        return out;
    }
    // body extraction after the header line
    size_t pos = 0;
    size_t line_end_before_body = 0;
    for (const auto& line : splitlines(report)) {
        std::smatch m;
        if (std::regex_match(line, m, header_re) && !m[1].str().empty()) {
            // body starts right after this line
            auto line_start = report.find(line, pos);
            line_end_before_body = line_start + line.size() + 1; // after the newline
            if (line_end_before_body > report.size()) line_end_before_body = report.size();
            break;
        }
        pos = line.size() + 1;
    }
    auto tail = report.substr(line_end_before_body);
    auto close_pos = tail.find("[/MC_TRACE_V1]");
    if (close_pos == std::string::npos) {
        out.status = "incomplete";
        return out;
    }
    auto body = tail.substr(0, close_pos);
    // meta
    std::regex meta_re{R"((total|kept|omitted|unmatchedExec)=([0-9]{1,10})\b)"};
    std::map<std::string, int> meta;
    for (auto it = std::regex_iterator<std::string::const_iterator>(header_text.begin(), header_text.end(), meta_re); it != std::regex_iterator<std::string::const_iterator>(); ++it) {
        meta[it->str(1)] = std::stoi(it->str(2));
    }
    if (meta.count("kept") == 0 || meta.count("total") == 0) {
        out.status = "invalid";
        return out;
    }
    out.total = meta.at("total");
    out.kept = meta.at("kept");
    out.omitted = meta.count("omitted") ? meta.at("omitted") : 0;
    out.unmatchedExec = meta.count("unmatchedExec") ? meta.at("unmatchedExec") : 0;

    // parse rows (Python DictReader semantics — duplicates collapse last-wins)
    std::vector<Tick> rows;
    {
        auto lines = splitlines(body);
        std::vector<std::string> data_lines;
        for (const auto& l : lines) {
            auto t = trim(l);
            if (!t.empty()) data_lines.push_back(t);
        }
        if (data_lines.empty()) {
            out.status = "invalid";
            return out;
        }
        // header row (first line)
        auto header_row = split(data_lines[0], ",");
        // duplicates collapse — build a deduplicated list, last wins
        std::map<std::string, int> field_index;
        for (size_t i = 0; i < header_row.size(); ++i) field_index[header_row[i]] = (int)i;
        for (size_t i = 1; i < data_lines.size(); ++i) {
            if ((int)rows.size() >= 8192) { out.status = "invalid"; return out; }
            auto parts = split(data_lines[i], ",");
            std::map<std::string, std::string> row;
            for (size_t j = 0; j < parts.size(); ++j) {
                // find the field for this column — first match wins for index collisions? No — last wins like Python
                // find by field index from header position
                if (j < header_row.size()) {
                    row[header_row[j]] = parts[j];  // last-wins for duplicate header names
                }
                // extra fields beyond header — Python puts them in the None key → invalid
                if (j >= header_row.size()) {
                    out.status = "invalid";
                    return out;
                }
            }
            // missing trailing fields → missing values
            Tick tick;
            bool missing = false;
            for (const auto& kv : field_index) {
                auto it = row.find(kv.first);
                if (it == row.end()) { missing = true; break; }
                if (it->second.empty()) { missing = true; break; }
            }
            if (missing) { out.status = "invalid"; return out; }
            for (const auto& kv : row) {
                if (kv.first == "__DUP__") continue;
                std::regex val_re{re_m(R"(^-?[0-9]{1,20}$)")};
                if (!std::regex_match(kv.second, val_re)) { out.status = "invalid"; return out; }
                tick.fields[kv.first] = {std::stod(kv.second), false};
            }
            rows.push_back(tick);
        }
    }
    if (out.status == "invalid") return out;
    if ((int)rows.size() != out.kept || out.total != (int)rows.size() + out.omitted) {
        out.status = "incomplete";
        return out;
    }
    // required fields present in every row
    for (const auto& r : rows) {
        for (const auto& k : kGridFields) {
            if (r.fields.count(k) == 0) { out.status = "invalid"; return out; }
        }
    }

    // join suffixes (mutates rows)
    out.activity_status = join_suffix_apply(report, rows, out.total, "activity");
    // drive must still be joined even if activity failed? Python: drive = drive_summary(rows, join_suffix(...)) — the join mutates rows in place; drive_summary reads them.
    out.drive_status = join_suffix_apply(report, rows, out.total, "drive");

    out.slowest.assign(rows.begin(), rows.end());
    std::stable_sort(out.slowest.begin(), out.slowest.end(), [&](const Tick& a, const Tick& b) {
        auto wa = a.fields.count("work_us") ? a.fields.at("work_us").value : 0.0;
        auto wb = b.fields.count("work_us") ? b.fields.at("work_us").value : 0.0;
        return wa > wb;
    });
    if ((int)out.slowest.size() > 5) out.slowest.resize(5);
    out.has_slowest = true;

    out.no_render_observation = 0;
    out.failed_skin_items = 0;
    out.rejected_skin_instances = 0;
    out.over_budget = 0;
    for (const auto& r : rows) {
        auto it_direct = r.fields.find("direct");
        auto it_replay = r.fields.find("replay");
        auto it_cl_reuse = r.fields.find("cl_reuse");
        bool direct = it_direct != nullptr && it_direct->value != 0.0;
        bool replay = it_replay != nullptr && it_replay->value != 0.0;
        bool cl_reuse = it_cl_reuse != nullptr && it_cl_reuse->value != 0.0;
        if (!direct && !replay && !cl_reuse) out.no_render_observation++;
        if (r.fields.count("skin_failed_items")) out.failed_skin_items += (int)r.fields.at("skin_failed_items").value;
        if (r.fields.count("skin_rejected")) out.rejected_skin_instances += (int)r.fields.at("skin_rejected").value;
        auto it_work = r.fields.find("work_us");
        auto it_tgt = r.fields.find("target_hz");
        if (it_work != nullptr && it_tgt != nullptr) {
            if (it_work->value * it_tgt->value > 1000000.0) out.over_budget++;
        }
    }
    // skin counts — only keys present in the first row
    if (!rows.empty()) {
        auto skin_fields = skin_fields_vector();
        for (const auto& k : skin_fields) {
            if (rows[0].fields.count(k) == 0) continue;
            int total = 0;
            for (const auto& r : rows) {
                auto it = r.fields.find(k);
                if (it == nullptr) { out.status = "invalid"; return out; }
                total += (int)it->value;
            }
            out.skin_counts[k] = total;
        }
    }
    // drive summary
    out.drive_out = drive_summary(rows);
    out.status = "ok";

    // within_50ms
    if (at.has_value()) {
        double target = (*at) * 1e6;
        out.within_50ms.clear();
        for (const auto& r : rows) {
            auto it_elapsed = r.fields.find("elapsed_us");
            if (it_elapsed == nullptr) continue;
            if (std::abs(it_elapsed->value - target) <= 50000.0) {
                out.within_50ms.push_back(r);
            }
        }
        out.has_within = true;
    }
    return out;
}

inline Json json_trace_slowest(const Tick& tick) {
    Json j = Json::obj();
    auto names = context_fields();
    for (const auto& k : names) {
        if (k == "activity" && tick.has_activity) { j.set("activity", json_fields(tick.activity)); continue; }
        if (k == "drive" && tick.has_drive) { j.set("drive", json_fields(tick.drive)); continue; }
        auto it = tick.fields.find(k);
        if (it != nullptr) j.set(k, json_quantity(*it));
    }
    return j;
}

inline Json json_tick_within(const Tick& tick) {
    Json j = Json::obj();
    auto names = context_fields();
    names.insert(names.end(), kSkinFields.begin(), kSkinFields.end());
    names.insert(names.end(), kExtraFields.begin(), kExtraFields.end());
    for (const auto& k : names) {
        if (k == "activity" && tick.has_activity) { j.set("activity", json_fields(tick.activity)); continue; }
        if (k == "drive" && tick.has_drive) { j.set("drive", json_fields(tick.drive)); continue; }
        auto it = tick.fields.find(k);
        if (it != nullptr) j.set(k, json_quantity(*it));
    }
    return j;
}

inline Json json_drive_event(const DriveEvent& ev) {
    Json j = Json::obj();
    for (const auto& kv : ev.context.fields) j.set(kv.first, json_quantity(kv.second));
    if (ev.context.has_activity) j.set("activity", json_fields(ev.context.activity));
    if (ev.context.has_drive) j.set("drive", json_fields(ev.context.drive));
    Json sig = Json::arr();
    for (const auto& s : ev.signals) sig.array.push_back(Json::str(s));
    j.set("signals", sig);
    return j;
}

inline Json json_drive_context(const DriveContext& ctx) {
    Json j = Json::obj();
    for (const auto& kv : ctx.fields) j.set(kv.first, json_quantity(kv.second));
    if (ctx.has_activity) j.set("activity", json_fields(ctx.activity));
    if (ctx.has_drive) j.set("drive", json_fields(ctx.drive));
    return j;
}

inline Json json_drive(const std::map<std::string, std::string>& status, const DriveOutcome& out) {
    Json j = Json::obj();
    auto status_it = status.find("status");
    if (status_it == status.end()) {
        j.set("status", Json::str("absent"));
        return j;
    }
    j.set("status", Json::str(status_it->second));
    if (status_it->second != "ok") return j;
    auto kept_it = status.find("kept");
    if (kept_it != status.end()) {
        try { j.set("kept", Json::num(std::stoi(kept_it->second))); } catch (const std::exception&) {}
    }
    auto omitted_it = status.find("omitted");
    if (omitted_it != status.end()) {
        try { j.set("omitted", Json::num(std::stoi(omitted_it->second))); } catch (const std::exception&) {}
    }
    j.set("ticks_at_20hz", Json::num(out.ticks_at_20hz));
    j.set("local_ticks", Json::num(out.local_ticks));
    j.set("remote_reversals", Json::num(out.remote_reversals));
    j.set("missing_pose", Json::num(out.missing_pose));
    j.set("no_exec", Json::num(out.no_exec));
    Json reasons = Json::obj();
    for (const auto& kv : out.reasons) reasons.set(kv.first, Json::num(kv.second));
    j.set("reasons", reasons);
    j.set("stops", Json::num(out.stops));
    j.set("reversals", Json::num(out.reversals));
    j.set("flagged_ticks", Json::num(out.flagged_ticks));
    Json events = Json::arr();
    for (size_t i = 0; i < std::min<size_t>(out.events.size(), 10); ++i) events.array.push_back(json_drive_event(out.events[i]));
    j.set("events", events);
    j.set("map_ticks", Json::num(out.map_ticks));
    Json map_events = Json::arr();
    for (size_t i = 0; i < std::min<size_t>(out.map_events.size(), 5); ++i) map_events.array.push_back(json_drive_context(out.map_events[i]));
    j.set("map_events", map_events);
    return j;
}

inline Json json_trace(const TraceOutcome& out) {
    Json j = Json::obj();
    if (out.status != "ok") {
        j.set("status", Json::str(out.status));
        return j;
    }
    j.set("total", Json::num(out.total));
    j.set("kept", Json::num(out.kept));
    j.set("omitted", Json::num(out.omitted));
    j.set("unmatchedExec", Json::num(out.unmatchedExec));
    j.set("status", Json::str(out.status));
    auto activity = Json::obj();
    auto activity_status_it = out.activity_status.find("status");
    if (activity_status_it != out.activity_status.end()) activity.set("status", Json::str(activity_status_it->second));
    auto activity_kept_it = out.activity_status.find("kept");
    if (activity_kept_it != out.activity_status.end()) {
        try { activity.set("kept", Json::num(std::stoi(activity_kept_it->second))); } catch (const std::exception&) {}
    }
    auto activity_omitted_it = out.activity_status.find("omitted");
    if (activity_omitted_it != out.activity_status.end()) {
        try { activity.set("omitted", Json::num(std::stoi(activity_omitted_it->second))); } catch (const std::exception&) {}
    }
    j.set("activity", activity);
    j.set("drive", json_drive(out.drive_status, out.drive_out));
    Json slowest = Json::arr();
    for (const auto& t : out.slowest) slowest.array.push_back(json_trace_slowest(t));
    j.set("slowest", slowest);
    j.set("no_render_observation", Json::num(out.no_render_observation));
    j.set("failed_skin_items", Json::num(out.failed_skin_items));
    j.set("rejected_skin_instances", Json::num(out.rejected_skin_instances));
    j.set("over_budget", Json::num(out.over_budget));
    if (!out.skin_counts.empty()) {
        Json sc = Json::obj();
        for (const auto& kv : out.skin_counts) sc.set(kv.first, Json::num(kv.second));
        j.set("skin_counts", sc);
    }
    if (out.has_within) {
        Json w = Json::arr();
        for (const auto& t : out.within_50ms) w.array.push_back(json_tick_within(t));
        j.set("within_50ms", w);
    }
    return j;
}

inline Json json_identity(const BuildIdentity& id) {
    Json j = Json::obj();
    j.set("source", Json::str(id.source));
    // Python inserts source and relation first, so they lead the object.
    j.set("relation", Json::str(id.relation));
    if (!id.commit.empty()) j.set("commit", Json::str(id.commit));
    if (!id.state.empty()) j.set("state", Json::str(id.state));
    if (!id.channel.empty()) j.set("channel", Json::str(id.channel));
    if (!id.pe.empty()) j.set("pe", Json::str(id.pe));
    if (!id.candidates.empty()) {
        Json arr = Json::arr();
        for (const auto& c : id.candidates) arr.array.push_back(Json::str(c));
        j.set("candidates", arr);
    }
    if (!id.compared_to.empty()) j.set("compared_to", Json::str(id.compared_to));
    if (id.behind >= 0) j.set("behind", Json::num(id.behind));
    if (!id.newer_src_commits.empty()) {
        Json arr = Json::arr();
        for (const auto& c : id.newer_src_commits) arr.array.push_back(Json::str(c));
        j.set("newer_src_commits", arr);
    }
    if (id.has_runtime_sources) j.set("runtime_sources", Json::str(id.runtime_sources));
    return j;
}

inline Json summarize(const std::string& text, const std::string& archive, const std::string& repo_root,
                      const std::optional<double>& at) {
    // "ModernCore ... Forensic Debug Session (" — last marker
    std::vector<size_t> starts;
    std::regex marker_re{re_m(R"(^ModernCore [^\n]*Forensic Debug Session \()")};
    for (auto it = std::regex_iterator<std::string::const_iterator>(text.begin(), text.end(), marker_re);
         it != std::regex_iterator<std::string::const_iterator>(); ++it) {
        auto& m = *it;
        starts.push_back((size_t)std::distance(text.begin(), m[0].first));
    }
    auto last_start = starts.empty() ? (size_t)0 : starts.back();
    auto report = starts.empty() ? text : text.substr(last_start);

    auto build = identity(report, archive, repo_root);
    auto trace = trace_summary(report, at);
    auto diagnostics_result = diagnostics(report);

    auto result = Json::obj();
    result.set("build", json_identity(build));
    result.set("trace", json_trace(trace));
    result.set("diagnostics", json_diagnostics(diagnostics_result));

    if (diagnostics_result.has_capture && diagnostics_result.capture_mode == "rage") {
        std::string prefix;
        if (!starts.empty()) prefix = text.substr(0, last_start);
        auto rage = rage_summary(prefix, report, at);
        result.set("rage", json_rage_outcome(rage));
    }

    // totals
    // Python: re.search(r"^  Totals: (.+)$", report, re.M)
    for (const auto& line : splitlines(report)) {
        std::regex re{re_m(R"(^  Totals: (.+)$)")};
        std::smatch m;
        if (std::regex_match(line, m, re)) {
            std::regex totals_re{R"(\b(AvgSimHz|AvgFPS|AvgGpu|SimFrames|RepFrames|MinFreeVA)=([0-9]+(?:\.[0-9]+)?))"};
            Json totals = Json::obj();
            for (auto it = std::regex_iterator<std::string::const_iterator>(m[1].str().begin(), m[1].str().end(), totals_re); it != std::regex_iterator<std::string::const_iterator>(); ++it) {
                auto key = it->str(1);
                auto val = it->str(2);
                double v = 0.0;
                try { v = std::stod(val); } catch (const std::exception&) { continue; }
                totals.set(key, Json::num_raw(python_repr_float(v)));
            }
            result.set("totals", totals);
            break;
        }
    }

    // rigid_snapshots
    struct Sample { int rigid; double hz; };
    std::vector<Sample> samples;
    for (const auto& line : splitlines(report)) {
        auto parts = split(line, "|");
        if ((int)parts.size() == 8) {
            std::regex re{R"(\s*[0-9]+s\s*)"};
            if (std::regex_match(parts[0], re)) {
                try {
                    auto hz_token = split_ws(parts[2]).empty() ? std::string("") : split_ws(parts[2]).front();
                    double hz = std::stod(hz_token);
                    if (std::isfinite(hz)) {
                        auto rigid_token = split_ws(parts[4]).empty() ? std::string("") : split_ws(parts[4]).front();
                        int rigid = std::stoi(rigid_token);
                        samples.push_back({rigid, hz});
                    }
                } catch (const std::exception&) {}
            }
        }
    }
    if (!samples.empty()) {
        auto median = [](std::vector<double> v) {
            if (v.empty()) return 0.0;
            std::sort(v.begin(), v.end());
            auto n = v.size();
            if (n % 2 == 1) return v[n / 2];
            return (v[n / 2 - 1] + v[n / 2]) / 2.0;
        };
        auto round2 = [](double x) { return std::nearbyint(x * 100.0) / 100.0; };
        std::vector<double> under, over;
        for (const auto& s : samples) {
            if (s.rigid < 200) under.push_back(s.hz);
            if (s.rigid > 1500) over.push_back(s.hz);
        }
        Json snapshots = Json::obj();
        auto add_group = [&](const std::string& label, const std::vector<double>& group) {
            if (group.empty()) return;
            Json g = Json::obj();
            g.set("n", Json::num((int)group.size()));
            g.set("median_hz", Json::num_raw(python_repr_float(round2(median(group)))));
            snapshots.set(label, g);
        };
        add_group("under_200", under);
        add_group("over_1500", over);
        result.set("rigid_snapshots", snapshots);
    }
    return result;
}

}  // namespace mc
