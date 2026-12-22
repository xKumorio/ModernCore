// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
// Summarize the last ModernCore session as JSON without printing notes, paths or player data.
//
//   inspect_report.exe ModernCore.log [--archive DIRECTORY] [--at SECONDS]
//
// Prints the summary to stdout. An optional legacy archive contains
// nightly-<revision>/Nightly.asi and matching verified-<revision>.txt files with
// "<revision> <SHA256> <size>". PE matches are candidates only. No executable is
// loaded and no network access is needed.

#include <cstring>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "mc_common.h"
#include "inspect_report.h"

namespace {

bool parse_at(const std::string& s, double& out) {
    try {
        size_t idx = 0;
        double v = std::stod(s, &idx);
        if (idx != s.size()) return false;
        out = v;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}

int main(int argc, char** argv) {
    std::string log_path;
    std::string archive;
    std::optional<double> at;

    auto usage = []() -> int {
        std::cerr << "usage: inspect_report <log> [--archive <dir>] [--at <seconds>]\n";
        return 2;
    };

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--archive") {
            if (i + 1 >= argc) return usage();
            archive = argv[++i];
        } else if (arg == "--at") {
            if (i + 1 >= argc) return usage();
            std::string v = argv[++i];
            double d = 0.0;
            if (!parse_at(v, d)) {
                std::cerr << "invalid --at value: " << v << "\n";
                return 2;
            }
            at = d;
        } else if (arg.rfind("--archive=", 0) == 0) {
            archive = arg.substr(10);
        } else if (arg.rfind("--at=", 0) == 0) {
            std::string v = arg.substr(5);
            double d = 0.0;
            if (!parse_at(v, d)) {
                std::cerr << "invalid --at value: " << v << "\n";
                return 2;
            }
            at = d;
        } else if (!arg.empty() && arg[0] == '-') {
            return usage();
        } else {
            if (!log_path.empty()) return usage();
            log_path = arg;
        }
    }

    if (log_path.empty()) return usage();

    std::string error;
    auto text = mc::read_text(log_path, &error);
    if (error.empty() && text.empty()) {
        // read_text returns "" both for empty files and failures; checkable via error output
        std::cerr << "cannot read " << log_path << "\n";
        return 2;
    }
    if (!error.empty()) {
        std::cerr << error << "\n";
        return 2;
    }

    auto result = mc::summarize(text, archive, mc::find_repo_root(), at);
    std::cout << mc::to_json(result) << "\n";
    return 0;
}
