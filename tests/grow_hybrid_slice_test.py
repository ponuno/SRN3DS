"""Tests for tools/grow_hybrid_slice.py root recovery and IRC classification.

Run with the project venv:
  .venv/Scripts/python.exe tests/grow_hybrid_slice_test.py
"""

import struct
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import grow_hybrid_slice as grow  # noqa: E402


def make_irc(path):
    header = bytearray(64)
    header[:8] = b"IRCNT001"
    struct.pack_into("<II", header, 8, 1, 64)       # version, header bytes
    struct.pack_into("<I", header, 20, 2)          # nfun
    struct.pack_into("<I", header, 28, 64)         # index offset
    struct.pack_into("<I", header, 32, 80)         # index bytes
    struct.pack_into("<I", header, 36, 40)         # entry bytes
    entries = bytearray(80)

    def entry(offset, addr, end, flags, status, record_size):
        struct.pack_into("<IIIHHIIII", entries, offset,
                         addr, end, flags, status, 0, 0, 0, record_size, 0)

    entry(0, 0x1000, 0x1010, 1, 0, 48)             # executable IR record
    entry(40, 0x2000, 0x2010, 0x10, 1, 0)          # explicit invalid record
    path.write_bytes(header + entries)


def test_parse_addr():
    assert grow.parse_addr("0x00C41AF0") == 0xC41AF0
    assert grow.parse_addr("f794ab") == 0xF794AB
    for bad in ("", "0x", "1234h", "0x100000000", "not-an-address"):
        try:
            grow.parse_addr(bad)
        except ValueError:
            pass
        else:
            raise AssertionError(f"invalid address accepted: {bad!r}")
    print("  ok: address parsing rejects malformed roots")


def test_parse_first_fault_with_context():
    output = (
        "[fast] first guest fault:\n"
        "  run rc=-1 message=Guest fault at 00e3a080: unknown function/import\n"
        "  ---\n"
        "  Guest fault at 00e3a080: unknown function/import\n"
    )
    assert grow.parse_first_fault(output) == (0xE3A080, "unknown function/import")
    assert grow.parse_first_fault("no fault here\n") is None
    print("  ok: fast_slice context does not hide the first fault")


def test_recover_unknown_roots():
    with tempfile.TemporaryDirectory(prefix="grow_roots_") as td:
        root = Path(td)
        (root / "iter01").mkdir()
        (root / "iter01" / "host.log").write_text(
            "[host] first fault: Guest fault at 00c41af0: unknown function/import\n"
            "Guest fault at 00000008: unmapped guest memory\n",
            encoding="utf-8",
        )
        (root / "iter02").mkdir()
        (root / "iter02" / "host.log").write_text(
            "iter02: fault=00e3a080 reason=unknown function/import host=1.00s\n",
            encoding="utf-8",
        )
        assert grow.recover_unknown_roots(root) == {0xC41AF0, 0xE3A080}
    print("  ok: only unknown-function faults are recovered as roots")


def test_irc_classification():
    with tempfile.TemporaryDirectory(prefix="grow_irc_") as td:
        path = Path(td) / "tesv.irc"
        make_irc(path)
        index = grow.IrcIndex(path)
        try:
            assert index.lookup(0x1000)["executable"] is True
            assert index.lookup(0x2000)["executable"] is False
            assert index.lookup(0x1500) is None
            assert index.lookup(0x3000) is None
        finally:
            index.close()
    print("  ok: missing and invalid container records are not executable IR")


def main():
    test_parse_addr()
    test_parse_first_fault_with_context()
    test_recover_unknown_roots()
    test_irc_classification()
    print("hybrid growth tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
