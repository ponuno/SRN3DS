"""Regression tests for tools/instrument_generated.py label handling."""

import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOL = ROOT / "tools" / "instrument_generated.py"


def generated(body):
    return (
        "void f_00401000(CPU *c) {\n"
        "    uint32_t eax = c->r[0];\n"
        "    Flags f = {0};\n"
        "    uint32_t jt_ = 0;\n"
        "    (void)f; (void)jt_;\n"
        + body +
        "}\n"
    )


def run(gen):
    return subprocess.run([sys.executable, str(TOOL), str(gen), "--profile"],
                          capture_output=True, text=True)


def test_dispatch_label_is_not_a_pc():
    with tempfile.TemporaryDirectory(prefix="instr_dispatch_") as td:
        gen = Path(td)
        path = gen / "tesv_00.c"
        path.write_text(generated(
            "L_00401000:\n"
            "    eax = 1;\n"
            "    MF32((uint32_t)(esp + 0x20u)) = (float)ST(0);\n"
            "    eax = (uint32_t)MF32((uint32_t)(esp + 0x20u));\n"
            "    { jt_ = eax; goto L_dispatch; }\n"
            "L_dispatch:\n"
            "    switch (jt_) { default: return; }\n"
        ), encoding="utf-8")
        proc = run(gen)
        assert proc.returncode == 0, proc.stdout + proc.stderr
        text = path.read_text(encoding="utf-8")
        assert "n3ds_pilot_tick_pc(0x00401000u);" in text
        assert "n3ds_pilot_tick_pc(0xdispatchu);" not in text
        assert "L_dispatch:\n    switch" in text
        assert text.count('guest_watch_check_active("aot-x87-store");') == 1
        assert '#include "guest.h"' in text
    print("  ok: synthetic dispatch label is left unguarded")


def test_unknown_label_fails_explicitly():
    with tempfile.TemporaryDirectory(prefix="instr_bad_") as td:
        gen = Path(td)
        path = gen / "tesv_00.c"
        original = generated("L_nothex:\n    return;\n")
        path.write_text(original, encoding="utf-8")
        proc = run(gen)
        assert proc.returncode != 0
        assert "unsupported generated label L_nothex" in (proc.stdout + proc.stderr)
        assert path.read_text(encoding="utf-8") == original
    print("  ok: unknown non-hex label fails before writing output")


def main():
    test_dispatch_label_is_not_a_pc()
    test_unknown_label_fails_explicitly()
    print("generated instrumentation tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
