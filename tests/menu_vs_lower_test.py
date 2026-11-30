#!/usr/bin/env python3
"""Focused regressions for the `nrm` (0x24) and `lrp` (0x12) VS lowering.

The menu/game PICA VS emitters used to refuse both opcodes.  The runtime
contract (`d9_menu_shader_vs_lower()` in ``source/d3d9_menu_shader_runtime.c``)
and the menu pack emitter now lower them to PICA VS instructions the project
already emits:

    nrm dst, src  ->  dp3 t, src, src; rsq t, t.x; mul dst, src, t
                      (all four lanes scale, w included)
    lrp dst, a, b, c ->  add t, b, -c; mad dst, t, a, c
                      (a is the blend factor: a*(b-c)+c)

Tests are token-built, so they need no retail data:

* every supported source modifier (none/negate/abs/absneg), swizzle, write
  mask and a constant source is emitted and then checked numerically against
  the D3D vs_3_0 reference interpreter for 256 deterministic samples;
* the emitted PICA text carries the expected instruction sequence;
* unsupported operand forms (relative constant, non-lowerable source
  modifier, destination modifier) keep a *named* refusal instead of becoming
  a no-op;
* the residual-audit twin in ``tools/shaders/menu_vs_residual.py`` classifies
  the same bytecode the same way.
"""

from __future__ import annotations

import os
import random
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
for _path in (ROOT,
              os.path.join(ROOT, "tools"),
              os.path.join(ROOT, "source", "shader_packs", "skinning"),
              os.path.join(ROOT, "source", "shader_packs", "ui")):
    if _path not in sys.path:
        sys.path.insert(0, _path)

import menu_vs_emit as M  # noqa: E402
import pica_vs_emit as S  # noqa: E402
from shaders import asm, compile as C  # noqa: E402
from shaders import menu_vs_residual as R  # noqa: E402

VS_3_0 = 0xFFFE0300
END = 0x0000FFFF
XYZW = 0xE4
SAMPLES = 256
TOLERANCE = 1e-5

# Register types (tools/shaders/asm.py).
TEMP, INPUT, CONST, ADDR, OUTPUT = 0, 1, 2, 3, 6
# Source modifiers.
NONE, NEG, ABS, ABSNEG = 0, 1, 11, 12


def dst(reg_type: int, index: int, mask: int = 0xF, modifier: int = 0) -> int:
    return (0x80000000 | ((reg_type & 7) << 28) | (index & 0x7FF)
            | ((mask & 0xF) << 16) | ((modifier & 0xF) << 20))


def src(reg_type: int, index: int, swizzle: int = XYZW,
        modifier: int = 0, relative: bool = False) -> int:
    return (0x80000000 | ((reg_type & 7) << 28) | (index & 0x7FF)
            | ((swizzle & 0xFF) << 16) | ((modifier & 0xF) << 24)
            | ((1 << 13) if relative else 0))


def swz(text: str) -> int:
    order = {"x": 0, "y": 1, "z": 2, "w": 3}
    return sum(order[ch] << (2 * i) for i, ch in enumerate(text))


def op(code: int, operands: int) -> int:
    return code | (operands << 24)


def dcl(usage: int, index: int, reg: int) -> list:
    return [op(0x1F, 2), usage | (index << 16), dst(INPUT, reg, 0xF)]


def dcl_out(usage: int, index: int, reg: int, mask: int = 0xF) -> list:
    return [op(0x1F, 2), usage | (index << 16), dst(OUTPUT, reg, mask)]


def program(*parts) -> bytes:
    words = [VS_3_0]
    for part in parts:
        words.extend(part)
    words.append(END)
    return struct.pack("<%dI" % len(words), *words)


def plan_of(code: bytes):
    ir = C.build_ir(code)
    assert not ir.error, ir.error
    plan = {
        "id": "menu.gfx.test",
        "sha256": ir.sha256,
        "inputs": [dict(reg_index=reg, **value)
                   for reg, value in sorted(ir.inputs.items())],
        "outputs": [dict(reg_index=reg, **value)
                    for reg, value in sorted(ir.outputs.items())],
        "uniform_registers": 8,
    }
    return plan, ir


def constants():
    return {4: [0.4, -0.6, 0.8, 0.2], 5: [0.1, 0.0, 1.0, 0.7]}


def inputs_for(plan):
    rng = random.Random(0x6E12 + len(plan["inputs"]))
    values = {}
    for item in plan["inputs"]:
        reg, usage = item["reg_index"], item["usage"]
        if usage == 3:
            values[reg] = [rng.uniform(-2.0, 2.0) for _ in range(3)] + [0.0]
        elif usage == 5:
            values[reg] = [rng.uniform(0.0, 1.0) for _ in range(4)]
        else:  # position is unused by these tests
            values[reg] = [rng.uniform(-5.0, 5.0) for _ in range(3)] + [1.0]
    return values


def emitted_and_reference(code: bytes):
    plan, ir = plan_of(code)
    text = M.emit(plan, ir)
    maximum = 0.0
    for _ in range(SAMPLES):
        sample = inputs_for(plan)
        consts = constants()
        ref = S.interpret_ir(ir, sample, consts, {})
        emi = S.interpret_pica(text, sample, consts, {})
        for item in plan["outputs"]:
            name = M.out_name(item)
            a = ref.get(item["reg_index"], [0.0] * 4)
            b = emi.get(name, [0.0] * 4)
            maximum = max(maximum, max(abs(a[i] - b[i]) for i in range(4)))
    return text, maximum


class LoweringNumerics(unittest.TestCase):
    """The emitted PICA program matches the D3D vs_3_0 reference model."""

    def check(self, code: bytes, needles=(), absent=()):
        text, error = emitted_and_reference(code)
        self.assertLessEqual(
            error, TOLERANCE,
            "lowering mismatch %.3g\n%s" % (error, text))
        for needle in needles:
            self.assertIn(needle, text)
        for needle in absent:
            self.assertNotIn(needle, text)
        return text

    def test_nrm_full_mask_scales_w(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0xF), src(INPUT, 2)])
        self.check(code, needles=("dp3 ", "rsq ", "mul outclr,"))

    def test_nrm_xyz_mask_has_no_w_lane(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0x7), src(INPUT, 2)])
        self.check(code, needles=("mul outclr.xyz",),
                   absent=("outclr.w",))

    def test_nrm_component_mask(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0x2), src(INPUT, 2)])
        self.check(code, needles=("mul outclr.y",), absent=("outclr.w",))

    def test_nrm_w_only_mask(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0x8), src(INPUT, 2)])
        self.check(code, needles=("mul outclr.w, v2",))

    def test_nrm_negate_abs_absneg(self):
        for modifier in (NEG, ABS, ABSNEG):
            code = program(
                dcl(3, 0, 2), dcl_out(10, 0, 3),
                [op(0x24, 2), dst(OUTPUT, 3, 0xF), src(INPUT, 2, XYZW, modifier)])
            with self.subTest(modifier=modifier):
                self.check(code)
        # ABS materialises through max; the others do not.
        text, _ = emitted_and_reference(program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0xF), src(INPUT, 2, XYZW, ABS)]))
        self.assertIn("max ", text)

    def test_nrm_swizzle(self):
        for name in ("zyxw", "xxxx", "wzyx"):
            code = program(
                dcl(3, 0, 2), dcl_out(10, 0, 3),
                [op(0x24, 2), dst(OUTPUT, 3, 0xF),
                 src(INPUT, 2, swz(name))])
            with self.subTest(swizzle=name):
                self.check(code)

    def test_nrm_constant_source_is_staged(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0xF), src(CONST, 4)])
        text = self.check(code)
        self.assertIn("mov r", text.split("dp3")[0])
        # dp3's second slot must be a register, never the constant itself.
        for line in text.splitlines():
            if "dp3 " in line:
                self.assertNotIn("c4", line)

    def test_lrp_register_sources(self):
        code = program(
            dcl(5, 0, 1), dcl(5, 0, 2), dcl(5, 0, 3), dcl_out(10, 0, 3),
            [op(0x12, 4), dst(OUTPUT, 3, 0xF),
             src(INPUT, 1), src(INPUT, 2), src(INPUT, 3)])
        self.check(code, needles=("add r", "mad outclr,"))

    def test_lrp_constant_endpoint(self):
        for operand in range(3):
            sources = [src(INPUT, 1), src(INPUT, 2), src(INPUT, 3)]
            sources[operand] = src(CONST, 4)
            code = program(
                dcl(5, 0, 1), dcl(5, 0, 2), dcl(5, 0, 3), dcl_out(10, 0, 3),
                [op(0x12, 4), dst(OUTPUT, 3, 0xF), *sources])
            with self.subTest(constant_operand=operand):
                self.check(code)

    def test_lrp_modifiers_and_mask(self):
        for s0, s1, s2 in ((NEG, NONE, NONE), (ABS, ABSNEG, NONE),
                           (NONE, NONE, NEG), (ABSNEG, ABS, ABSNEG)):
            code = program(
                dcl(5, 0, 1), dcl(5, 0, 2), dcl(5, 0, 3), dcl_out(10, 0, 3),
                [op(0x12, 4), dst(OUTPUT, 3, 0x5),
                 src(INPUT, 1, XYZW, s0), src(INPUT, 2, swz("zyxw"), s1),
                 src(INPUT, 3, XYZW, s2)])
            with self.subTest(modifiers=(s0, s1, s2)):
                self.check(code, needles=("mad outclr.xz",))

    def test_lrp_end_point_order_matches_d3d(self):
        """`lrp r0, a, b, c` is a*(b-c)+c: src0 is the blend factor."""
        code = program(
            dcl(5, 0, 1), dcl(5, 0, 2), dcl(5, 0, 3), dcl_out(10, 0, 3),
            [op(0x12, 4), dst(OUTPUT, 3, 0xF),
             src(INPUT, 1), src(INPUT, 2), src(INPUT, 3)])
        plan, ir = plan_of(code)
        text = M.emit(plan, ir)
        # src0=1 selects src1; src0=0 selects src2.
        sample = {1: [1.0] * 4, 2: [0.25] * 4, 3: [0.75] * 4}
        out = S.interpret_pica(text, sample, constants(), {}).get("outclr")
        self.assertEqual(out, [0.25, 0.25, 0.25, 0.25])
        sample = {1: [0.0] * 4, 2: [0.25] * 4, 3: [0.75] * 4}
        out = S.interpret_pica(text, sample, constants(), {}).get("outclr")
        self.assertEqual(out, [0.75, 0.75, 0.75, 0.75])


class NamedRefusals(unittest.TestCase):
    """Unsupported operand forms stay explicit, never a silent no-op."""

    def assert_refusal(self, code: bytes, pattern: str):
        plan, ir = plan_of(code)
        with self.assertRaisesRegex(M.Refusal, pattern):
            M.emit(plan, ir)

    def test_relative_constant_source(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 3), dst(OUTPUT, 3),
             src(CONST, 4, XYZW, NONE, True), src(ADDR, 0, swz("x"))])
        self.assert_refusal(code, "relative_constant_unsupported")

    def test_unsupported_source_modifier(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3), src(INPUT, 2, XYZW, 2)])
        self.assert_refusal(code, "source_modifier_2_unsupported")

    def test_destination_modifier(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x24, 2), dst(OUTPUT, 3, 0xF, 1), src(INPUT, 2)])
        self.assert_refusal(code, "opcode_nrm_destination_modifier_1_unsupported")

    def test_unrelated_opcode_still_named(self):
        code = program(
            dcl(3, 0, 2), dcl_out(10, 0, 3),
            [op(0x06, 2), dst(OUTPUT, 3), src(INPUT, 2)])
        self.assert_refusal(code, "unsupported_opcode_rcp")

    def test_temporary_exhaustion(self):
        parts = [dcl(3, 0, 2), dcl_out(10, 0, 3)]
        for reg in range(15):
            parts.append([op(0x01, 2), dst(TEMP, reg), src(CONST, 4)])
        parts.append([op(0x24, 2), dst(OUTPUT, 3), src(INPUT, 2)])
        code = program(*parts)
        self.assert_refusal(code, "no_free_temporary_register")


class ResidualAuditAgrees(unittest.TestCase):
    """The dumps auditor mirrors the runtime's lowering acceptance."""

    def classify(self, code: bytes):
        words = list(struct.unpack("<%dI" % (len(code) // 4), code))
        info = R.parse(words)
        return R.classify(info, words)[0], info

    def test_nrm_and_lrp_are_no_longer_math_refusals(self):
        base = [dcl(0, 0, 0), dcl(5, 0, 1), dcl_out(0, 0, 0),
                dcl_out(5, 0, 1)]
        rows = []
        for row in range(4):
            rows.append([op(0x09, 3), dst(OUTPUT, 0, 1 << row),
                         src(CONST, row), src(INPUT, 0)])
        tc = [op(0x01, 2), dst(OUTPUT, 1, 3), src(INPUT, 1)]
        nrm = [[op(0x24, 2), dst(TEMP, 0), src(INPUT, 1)]]
        lrp = [[op(0x12, 4), dst(TEMP, 0), src(INPUT, 1), src(INPUT, 1),
                src(INPUT, 1)]]
        for extra in (nrm, lrp):
            verdict, info = self.classify(
                program(*(base + rows + [tc] + extra)))
            self.assertNotEqual(verdict, "needs_math", info)
            self.assertEqual(info["lowering"], "")

    def test_unsupported_lowering_form_is_named(self):
        base = [dcl(0, 0, 0), dcl(5, 0, 1), dcl_out(0, 0, 0),
                dcl_out(5, 0, 1)]
        rows = []
        for row in range(4):
            rows.append([op(0x09, 3), dst(OUTPUT, 0, 1 << row),
                         src(CONST, row), src(INPUT, 0)])
        tc = [op(0x01, 2), dst(OUTPUT, 1, 3), src(INPUT, 1)]
        bad = [[op(0x24, 2), dst(TEMP, 0), src(INPUT, 1, XYZW, 2)]]
        verdict, info = self.classify(program(*(base + rows + [tc] + bad)))
        self.assertEqual(verdict, "needs_math")
        self.assertIn("modifier", info["lowering"])
        # The same rule as the C entry point.
        self.assertIn("modifier", R.lowering_refusal(
            0x24, [dst(TEMP, 0), src(INPUT, 1, XYZW, 2)]))


if __name__ == "__main__":
    unittest.main(verbosity=2)
