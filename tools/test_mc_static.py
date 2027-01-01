"""Tests for tools/mc_static.py. Each rule has a case that must fire and one that must stay quiet."""
import io
import json
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import mc_static


def write(root: Path, rel: str, text: str) -> None:
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def rules(findings, hard_only=True):
    return sorted((f["rule"], f["file"]) for f in findings if f["hard"] or not hard_only)


class StripCommentsTests(unittest.TestCase):
    def test_line_and_block_comments_are_removed(self):
        text = "int a; // IDXGISwapChain\n/* ID3D11DeviceContext\n still comment */ int b;\n"
        kept = [line for _, line in mc_static.strip_comments(text)]
        self.assertNotIn("IDXGISwapChain", "".join(kept))
        self.assertNotIn("ID3D11DeviceContext", "".join(kept))
        self.assertIn("int b;", "".join(kept))


class RuleTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def scan(self):
        return mc_static.scan_tree(self.root)

    def test_core_may_not_include_any_dx_header(self):
        write(self.root, "src/core/config.cpp", "#include <d3d9.h>\n")
        self.assertIn(("core-dx-include", "src/core/config.cpp"), rules(self.scan()))

    def test_input_may_not_include_d3d11_but_d3d9_is_allowed(self):
        write(self.root, "src/input/cam.cpp", "#include <d3d11.h>\n")
        write(self.root, "src/input/ok.cpp", "#include <d3d9.h>\n")
        found = rules(self.scan())
        self.assertIn(("dx-include", "src/input/cam.cpp"), found)
        self.assertNotIn(("dx-include", "src/input/ok.cpp"), found)

    def test_sim_may_not_name_the_device_context(self):
        write(self.root, "src/sim/loop.cpp", "void f(ID3D11DeviceContext *c);\n")
        self.assertIn(("device-token", "src/sim/loop.cpp"), rules(self.scan()))

    def test_token_in_a_comment_does_not_fire(self):
        write(self.root, "src/sim/loop.cpp", "// ID3D11DeviceContext is not used here\nint x;\n")
        self.assertEqual(rules(self.scan()), [])

    def test_retained_may_not_present_or_create_windows(self):
        write(self.root, "src/retained/leaf.cpp", "void f(){ swap->Present(1, 0); }\n")
        write(self.root, "src/retained/win.cpp", "void g(){ CreateWindowExW(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); }\n")
        found = rules(self.scan())
        self.assertIn(("retained-present-or-window", "src/retained/leaf.cpp"), found)
        self.assertIn(("retained-present-or-window", "src/retained/win.cpp"), found)

    def test_oversize_file_is_hard(self):
        write(self.root, "src/gfx/big.cpp", "int x;\n" * 20)
        found = mc_static.scan_tree(self.root, limit=10)
        self.assertTrue(any(f["rule"] == "loc-limit" and f["file"] == "src/gfx/big.cpp" for f in found))
        self.assertTrue(all(f["hard"] for f in found if f["rule"] == "loc-limit"))

    def test_include_cycle_is_hard(self):
        write(self.root, "src/gfx/a.h", '#include "b.h"\n')
        write(self.root, "src/gfx/b.h", '#include "a.h"\n')
        self.assertTrue(any(f["rule"] == "include-cycle" for f in self.scan()))

    def test_layer_include_from_core_is_hard(self):
        write(self.root, "src/core/log.h", '#include "../gfx/renderer.h"\n')
        write(self.root, "src/gfx/renderer.h", "int r;\n")
        self.assertTrue(any(f["rule"] == "layer-include" and f["file"] == "src/core/log.h" for f in self.scan()))

    def test_advisory_never_counts_as_hard(self):
        write(self.root, "src/gfx/x.cpp", "std::shared_ptr<int> p;\n")
        found = self.scan()
        advisory = [f for f in found if f["rule"] == "std_shared_ptr"]
        self.assertTrue(advisory)
        self.assertFalse(advisory[0]["hard"])

    def test_no_src_directory_gives_no_findings(self):
        self.assertEqual(mc_static.scan_tree(self.root), [])


class BaseComparisonTests(unittest.TestCase):
    def finding(self, rule, file, detail, line=1):
        return {"rule": rule, "file": file, "line": line, "detail": detail, "hard": True}

    def test_existing_debt_is_not_new(self):
        old = [self.finding("dx-include", "src/input/a.cpp", "#include <d3d11.h>")]
        head = [self.finding("dx-include", "src/input/a.cpp", "#include <d3d11.h>", line=40)]
        self.assertEqual(mc_static.new_hard(head, old), [], "moved lines are the same finding")

    def test_a_new_violation_is_new(self):
        old = []
        head = [self.finding("dx-include", "src/input/b.cpp", "#include <dxgi.h>")]
        self.assertEqual(len(mc_static.new_hard(head, old)), 1)

    def test_no_base_counts_everything(self):
        head = [self.finding("loc-limit", "src/x.cpp", "9 lines")]
        self.assertEqual(len(mc_static.new_hard(head, None)), 1)


class MsvcTests(unittest.TestCase):
    def test_critical_codes_in_changed_files_fail(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            log = root / "static_analysis.log"
            log.write_text(
                "src\\gfx\\a.cpp(10,5): warning C6011: dereferencing NULL pointer 'p'\n"
                "src\\gfx\\a.cpp(11): warning C4100: unused parameter\n"
                "src\\core\\b.cpp(3): warning C6385: invalid data access\n",
                encoding="utf-8")
            with mock.patch.object(mc_static, "changed_files", return_value=["src/gfx/a.cpp"]), \
                 mock.patch.object(mc_static, "read_base", return_value=(None, "no base")):
                report = mc_static.run(root, "origin/main", log, 1500)
            self.assertEqual(report["verdict"], "failed")
            critical = report["msvc"]["critical_in_changed"]
            self.assertEqual([d["code"] for d in critical], ["C6011"], "only the changed file, only critical codes")

    def test_missing_log_is_reported_not_passed_silently(self):
        with tempfile.TemporaryDirectory() as tmp:
            report = mc_static.run(Path(tmp), None, Path(tmp) / "nope.log", 1500)
        self.assertEqual(report["msvc"]["status"], "no analyze log")
        self.assertEqual(report["verdict"], "passed", "advisory step; the absence is shown, not hidden")


class ArchiveTests(unittest.TestCase):
    def test_extraction_refuses_paths_outside_the_folder(self):
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w") as tar:
            data = b"x"
            info = tarfile.TarInfo("../evil.txt")
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        with mock.patch.object(mc_static.subprocess, "run",
                               return_value=subprocess.CompletedProcess([], 0, stdout=buf.getvalue(), stderr=b"")):
            with self.assertRaises(SystemExit):
                mc_static.read_base(Path("."), "origin/main")

    def test_unknown_ref_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["git", "init", "-q", tmp], check=True)
            tmp_path, err = mc_static.read_base(Path(tmp), "no-such-ref")
        self.assertIsNone(tmp_path)
        self.assertTrue(err)


class CliTests(unittest.TestCase):
    def test_exit_code_and_json_for_a_violation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            write(root, "src/input/cam.cpp", "#include <dxgi.h>\n")
            out = root / "report.json"
            with mock.patch("builtins.print"):
                code = mc_static.main(["--root", str(root), "--base", "", "--json", str(out)])
            self.assertEqual(code, 1)
            report = json.loads(out.read_text(encoding="utf-8"))
            self.assertEqual(report["verdict"], "failed")
            self.assertEqual(report["hard_new"][0]["rule"], "dx-include")

    def test_clean_tree_passes(self):
        with tempfile.TemporaryDirectory() as tmp:
            write(Path(tmp), "src/core/ok.cpp", "int x;\n")
            with mock.patch("builtins.print"):
                self.assertEqual(mc_static.main(["--root", tmp, "--base", ""]), 0)


if __name__ == "__main__":
    unittest.main()
