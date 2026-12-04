#!/usr/bin/env python3
"""Standard-library tests for tools/capture_info.py."""

from __future__ import annotations

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import capture_info as ci  # noqa: E402


class CaptureInfoTests(unittest.TestCase):
    def test_texture_formats_and_truncation_are_exposed(self):
        text = "\n".join((
            "format=d9_capture",
            "version=3",
            "capture.full=1",
            "truncation=0x00000002",
            "truncation.names=indices",
            "draw.type=4",
            "draw.indexed=1",
            "draw.vertex_count=3012",
            "vertices.count=3012",
            "vertices.captured=3012",
            "indices.count=10038",
            "indices.captured=10038",
            "texture_count=2",
            "texture[0].stage=0",
            "texture[0].width=256",
            "texture[0].height=512",
            "texture[0].format=827611204",
            "texture[0].row_pitch=512",
            "texture[0].pixels.declared=65536",
            "texture[0].pixels.stored=65536",
            "texture[0].pixels.truncated=0",
            "texture[1].stage=1",
            "texture[1].width=256",
            "texture[1].height=512",
            "texture[1].format=894720068",
            "texture[1].row_pitch=1024",
            "texture[1].pixels.declared=131072",
            "texture[1].pixels.stored=131072",
            "texture[1].pixels.truncated=0",
            "",
        ))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            path = root / "Skyrim_N3DS_firstdraw.txt"
            path.write_text(text, encoding="utf-8")
            record = ci.read_capture(path, root)
        self.assertTrue(record["capture_full"])
        self.assertEqual(record["truncation"], 2)
        self.assertEqual(record["truncation_names"], "indices")
        self.assertEqual([item["format_name"] for item in record["textures"]],
                         ["DXT1", "DXT5"])
        self.assertEqual(record["textures"][1]["row_pitch"], 1024)
        self.assertEqual(ci.format_name(22), "X8R8G8B8")
        self.assertEqual(ci.format_name(0x12345678), "0x12345678")


if __name__ == "__main__":
    unittest.main(verbosity=2)
