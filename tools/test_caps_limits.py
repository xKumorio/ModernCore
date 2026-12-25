# Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
"""Keeps the two D3DCAPS9 paths honest about what the bridge can actually store.

GetDeviceCaps answers from two places: ApplyBridgeCapsOverrides() patches the real D3D11 caps, and
FillFallbackD3D9Caps() describes the device when the parent caps are unavailable. They drifted twice already
(the fallback advertised 8 texture blend stages while only four are recorded, and the size clamp lived in one
path only), and nothing failed until an app called into a limit the bridge silently dropped.

These checks are textual on purpose: they run on any host, without the Windows toolchain, and they compare the
advertised numbers against the storage the device class actually has.
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CAPS = ROOT / "src" / "gfx" / "d3d11_caps_fill.cpp"
DIM_LIMIT = ROOT / "src" / "gfx" / "d3d9_dim_limit.h"
STAGE_LIMIT = ROOT / "src" / "gfx" / "d3d9_stage_limit.h"
DEVICE_H = ROOT / "src" / "gfx" / "d3d11_device9.h"

ASSIGN_RE = re.compile(r"out\.(\w+)\s*=\s*([^;]+);")
CLAMP_RE = re.compile(r"if\s*\(\s*out\.(\w+)\s*>\s*(\w+)\s*\)\s*out\.\1\s*=\s*(\w+)\s*;")
CONST_RE = re.compile(r"inline\s+constexpr\s+\w+\s+(k\w+)\s*=\s*(\d+)u?\s*;")
# D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT: how many pixel samplers SamplerSlot() can hand out.
PS_SAMPLER_SLOTS = 16


def function_body(text, name):
    start = text.index(f"{name}(")
    start = text.index("{", start)
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise ValueError(f"unterminated body for {name}")


def numeric_assignments(body):
    return {name: expr.strip() for name, expr in ASSIGN_RE.findall(body)}


def clamps(body):
    return {name: limit for name, limit, _ in CLAMP_RE.findall(body)}


def resolve(expr, syms):
    expr = expr.strip().rstrip("uU")
    if re.fullmatch(r"\d+", expr):
        return int(expr)
    if re.fullmatch(r"\d+\s*\*\s*\d+(\s*\*\s*\d+)*", expr):
        product = 1
        for part in re.split(r"\s*\*\s*", expr):
            product *= int(part)
        return product
    if expr in syms:
        return syms[expr]
    return None


def storage_size(header_text, pattern):
    m = re.search(pattern, header_text)
    return int(m.group(1)) if m else None


def inconsistencies(override_src, fallback_src, syms):
    """Returns human-readable problems; empty list means the two cap paths agree and fit their storage."""
    problems = []
    over = numeric_assignments(function_body(override_src, "ApplyBridgeCapsOverrides"))
    fall = numeric_assignments(function_body(fallback_src, "FillFallbackD3D9Caps"))
    limits = clamps(function_body(override_src, "ApplyBridgeCapsOverrides"))

    for name in sorted(set(over) & set(fall)):
        advertised = resolve(over[name], syms)
        if advertised is None:
            continue
        if name in limits:
            limit = resolve(limits[name], syms)
            if limit is None:
                continue
            advertised = min(advertised, limit)
            expected = resolve(fall[name], syms)
        else:
            expected = resolve(fall[name], syms)
        if expected is None:
            if over[name] != fall[name]:
                problems.append(f"{name}: override says '{over[name]}', fallback says '{fall[name]}'")
            continue
        if advertised != expected:
            problems.append(f"{name}: GetDeviceCaps answers {advertised} with parent caps, {expected} without")
    return problems


class TestCapsLimits(unittest.TestCase):

    def setUp(self):
        self.caps = CAPS.read_text(encoding="utf-8")
        self.syms = {}
        for header in (DIM_LIMIT, STAGE_LIMIT):
            for name, value in CONST_RE.findall(header.read_text(encoding="utf-8")):
                self.syms[name] = int(value)

    def test_the_two_cap_paths_agree(self):
        self.assertEqual(inconsistencies(self.caps, self.caps, self.syms), [])

    def test_drift_is_detected(self):
        broken = self.caps.replace("out.MaxTextureBlendStages   = kTextureBlendStages;",
                                   "out.MaxTextureBlendStages   = 8;")
        self.assertNotEqual(broken, self.caps, "pattern moved, the self-test no longer proves anything")
        self.assertTrue(inconsistencies(broken, self.caps, self.syms),
                        "8 stages advertised in one path while the other says 4 must be reported")

    def test_blend_stages_match_the_recorded_table(self):
        body = function_body(self.caps, "FillFallbackD3D9Caps")
        advertised = resolve(numeric_assignments(body)["MaxTextureBlendStages"], self.syms)
        self.assertEqual(advertised, self.syms["kTextureBlendStages"])
        recorded = storage_size(DEVICE_H.read_text(encoding="utf-8"), r"m_tss\s*\[(\d+)\]")
        self.assertEqual(recorded, advertised,
                         "GetDeviceCaps advertises more blend stages than the device records")

    def test_size_cap_matches_the_creation_limit(self):
        body = function_body(self.caps, "FillFallbackD3D9Caps")
        assignments = numeric_assignments(body)
        for name in ("MaxTextureWidth", "MaxTextureHeight"):
            self.assertEqual(resolve(assignments[name], self.syms), self.syms["kMaxTextureDim"])

    def test_lights_streams_and_samplers_fit_their_storage(self):
        body = function_body(self.caps, "FillFallbackD3D9Caps")
        assignments = numeric_assignments(body)
        device = DEVICE_H.read_text(encoding="utf-8")
        limits = {
            "MaxActiveLights": storage_size(device, r"m_lights\s*\[(\d+)\]"),
            "MaxStreams": storage_size(device, r"m_vb\s*\[(\d+)\]"),
            "MaxSimultaneousTextures": PS_SAMPLER_SLOTS,
        }
        for name, storage in limits.items():
            advertised = resolve(assignments[name], self.syms)
            self.assertIsNotNone(advertised, f"{name} is no longer a plain number")
            self.assertLessEqual(advertised, storage,
                                 f"{name} = {advertised} but the device stores {storage}")


if __name__ == "__main__":
    unittest.main()
