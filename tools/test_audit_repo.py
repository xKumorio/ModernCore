import io
import os
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import audit_repo as ar


def write(root: Path, rel: str, text: str) -> None:
    p = root / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text, encoding="utf-8")


class AuditRepoTests(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def run_audit(self, limit=1500):
        return ar.audit(self.root, limit)

    def test_clean_tree_has_no_findings(self):
        write(self.root, "src/core/a.h", "#pragma once\n")
        write(self.root, "src/core/a.cpp", '#include "a.h"\nint x;\n')
        write(self.root, "src/gfx/g.cpp", '#include "../core/a.h"\n')
        r = self.run_audit()
        self.assertEqual(r["oversize"], [])
        self.assertEqual(r["cycles"], [])
        self.assertEqual(r["layer"], [])

    def test_oversize_counts_only_non_blank_lines(self):
        write(self.root, "src/gfx/big.cpp", "x;\n\n" * 1600)
        write(self.root, "src/gfx/small.cpp", "x;\n\n" * 100)
        r = self.run_audit()
        self.assertEqual([p for p, _ in r["oversize"]], ["src/gfx/big.cpp"])
        self.assertEqual(r["oversize"][0][1], 1600)

    def test_include_cycle_detected(self):
        write(self.root, "src/sim/a.h", '#include "b.h"\n')
        write(self.root, "src/sim/b.h", '#include "a.h"\n')
        r = self.run_audit()
        self.assertEqual(len(r["cycles"]), 1)
        self.assertEqual(set(r["cycles"][0]), {"src/sim/a.h", "src/sim/b.h"})

    def test_core_including_higher_layer_is_flagged(self):
        write(self.root, "src/gfx/g.h", "#pragma once\n")
        write(self.root, "src/core/c.cpp", '#include "../gfx/g.h"\n')
        r = self.run_audit()
        self.assertEqual(r["layer"], [("src/core/c.cpp", "../gfx/g.h")])

    def test_gfx_including_core_is_allowed(self):
        write(self.root, "src/core/c.h", "#pragma once\n")
        write(self.root, "src/gfx/g.cpp", '#include "../core/c.h"\n')
        self.assertEqual(self.run_audit()["layer"], [])

    def test_unresolved_system_includes_are_ignored(self):
        write(self.root, "src/core/c.cpp", "#include <windows.h>\n#include \"missing.h\"\n")
        r = self.run_audit()
        self.assertEqual(r["cycles"], [])
        self.assertEqual(r["layer"], [])

    def test_relative_includes_outside_src_are_ignored(self):
        write(self.root, "build/generated.h", "#pragma once\n")
        write(self.root, "src/gfx/g.cpp", '#include "../../build/generated.h"\n')
        r = self.run_audit()
        self.assertEqual(r["cycles"], [])
        self.assertEqual(r["layer"], [])

    def test_raw_addresses_reported_except_in_gta_header(self):
        write(self.root, "src/core/gta_addrs.h", "constexpr uintptr_t kX = 0x00B73458u;\n")
        write(self.root, "src/sim/s.cpp", "auto p = 0x00B73458u + 0x10E;\n")
        r = self.run_audit()
        self.assertEqual(r["addresses"], [("src/sim/s.cpp", 1)])

    def test_main_exit_codes(self):
        write(self.root, "src/core/c.cpp", "int x;\n")
        buf = io.StringIO()
        with redirect_stdout(buf):
            self.assertEqual(ar.main(["--root", str(self.root)]), 0)
        self.assertIn("[hard] include cycles: 0", buf.getvalue())
        write(self.root, "src/sim/a.h", '#include "b.h"\n')
        write(self.root, "src/sim/b.h", '#include "a.h"\n')
        with redirect_stdout(io.StringIO()):
            self.assertEqual(ar.main(["--root", str(self.root)]), 1)

    def test_missing_src_is_an_error(self):
        with self.assertRaises(SystemExit):
            self.run_audit()


if __name__ == "__main__":
    unittest.main()
