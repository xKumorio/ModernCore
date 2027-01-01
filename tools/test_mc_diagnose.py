# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import crash_symbols  # noqa: E402
import mc_diagnose  # noqa: E402

TABLE = (crash_symbols.Symbol("kNear", 0x00401000), crash_symbols.Symbol("kFar", 0x00500000))


class DiagnoseTests(unittest.TestCase):
    def run_text(self, text):
        return mc_diagnose.diagnose(text, symbols=TABLE)

    def test_clean_text_gives_none_and_never_publishes(self):
        result = self.run_text("nothing interesting here\n")
        self.assertEqual(result["verdict"], "none")
        self.assertFalse(result["publish"])
        self.assertEqual(result["findings"], [])

    def test_crash_close_to_a_known_name_is_confirmed(self):
        result = self.run_text("Exception At Address: 0x00401234\n")
        finding = result["findings"][0]
        self.assertEqual((finding["kind"], finding["level"]), ("crash", "confirmed"))
        self.assertIn("kNear+0x234", finding["summary"])
        self.assertEqual(result["verdict"], "confirmed")

    def test_crash_far_from_any_name_is_only_a_hypothesis(self):
        result = self.run_text("Exception At Address: 0x00480000\n")
        finding = result["findings"][0]
        self.assertEqual(finding["level"], "hypothesis")
        self.assertIn("kNear", finding["summary"])
        self.assertEqual(result["verdict"], "hypothesis")

    def test_crash_below_every_name_has_no_name(self):
        result = self.run_text("Exception At Address: 0x00300000\n")
        self.assertIn("no known name", result["findings"][0]["summary"])
        self.assertEqual(result["findings"][0]["level"], "hypothesis")

    def test_local_proxy_dll_is_a_confirmed_fact_with_test_links(self):
        text = "[05:58:12.135] [INFO] [T:1] Local d3d9.dll detected on disk -> bypassing automatically\n"
        result = self.run_text(text)
        finding = result["findings"][0]
        self.assertEqual((finding["kind"], finding["level"]), ("local-proxy", "confirmed"))
        self.assertEqual(result["verdict"], "confirmed")
        self.assertIn("boot_inject_regression.cpp", finding["tests"]["d3d9.dll"])
        self.assertIn("D3D9Bridge", finding["tests"])

    def test_refused_hook_is_confirmed_but_its_cause_is_not_claimed(self):
        text = ("[05:58:14.395] [WARN] [T:1] PatchTrampoline: 0x004A2C40 refused - prologue is E8 40 DA 86 03, "
                "expected 81 EC E8 01 00 (0x03D10685 (?)) - disabled: FxPrimBP empty-emitter skip (CPU opt)\n")
        result = self.run_text(text)
        self.assertEqual([(f["kind"], f["level"]) for f in result["findings"]], [("hook-refused", "confirmed")])
        self.assertEqual(result["verdict"], "hypothesis", "a refusal is a fact, its cause is not proven")

    def test_co_loaded_module_is_only_a_suspect(self):
        text = "[05:58:12.135] [WARN] [T:1] Env: crashes.asi + fastman92limitAdjuster co-loaded (hardcodes 0x00A9B0C8)\n"
        result = self.run_text(text)
        self.assertEqual([(f["kind"], f["level"]) for f in result["findings"]], [("co-loaded", "hypothesis")])
        self.assertEqual(result["verdict"], "hypothesis")

    def test_crlf_input_is_read(self):
        text = "Local d3d9.dll detected on disk\r\nException At Address: 0x00401000\r\n"
        result = self.run_text(text)
        self.assertEqual([f["kind"] for f in result["findings"]], ["local-proxy", "crash"])

    def test_output_is_strict_json_with_stable_ids(self):
        import json
        text = "Exception At Address: 0x00401000\nException At Address: 0x00480000\n"
        result = self.run_text(text)
        json.dumps(result, allow_nan=False)
        self.assertEqual([f["id"] for f in result["findings"]], ["F1", "F2"])

    def test_real_log_21_matches_the_manual_read_of_issue_463(self):
        path = Path(__file__).resolve().parents[1].parent / "uploads" / "ModernCore-21.log"
        if not path.exists():
            self.skipTest("the forensic log is not in this checkout")
        result = mc_diagnose.diagnose(path.read_text(encoding="utf-8", errors="replace"))
        kinds = [(f["kind"], f["level"]) for f in result["findings"]]
        self.assertEqual(kinds[0], ("local-proxy", "confirmed"))
        self.assertEqual(kinds.count(("hook-refused", "confirmed")), 3)
        self.assertEqual(result["verdict"], "confirmed")


if __name__ == "__main__":
    unittest.main()
