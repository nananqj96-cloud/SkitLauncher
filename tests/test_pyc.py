from __future__ import annotations

import importlib.util
import marshal
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import pyc  # noqa: E402

SRC = """\
import math

class Greeter:
    def __init__(self, name):
        self.name = name

    def greet(self):
        return "hello " + self.name

def top(x):
    if x > 0:
        return math.sqrt(x)
    return 0
"""


def make_pyc(source: str) -> bytes:
    code = compile(source, "sample.py", "exec")
    body = marshal.dumps(code)
    magic = importlib.util.MAGIC_NUMBER
    return magic + struct.pack("<I", 0) + struct.pack("<II", 0, len(source)) + body


def build_pyinstaller(entries: dict[str, tuple[bytes, str]]) -> bytes:
    """Build a minimal PyInstaller CArchive."""
    import zlib
    # layout: [data blocks][toc][cookie]
    data_area = bytearray()
    toc_entries = []
    for name, (blob, tc) in entries.items():
        comp = zlib.compress(blob)
        offset = len(data_area)
        data_area += comp
        toc_entries.append((name, offset, len(comp), len(blob), 1, tc))
    toc = bytearray()
    for name, offset, length, uncm, cflag, tc in toc_entries:
        name_b = name.encode("utf-8")
        entry_len = pyc.TOC_LEN + len(name_b)
        entry_len += (16 - entry_len % 16) % 16
        toc += struct.pack(pyc.TOC_FMT, entry_len, offset, length, uncm,
                           cflag, tc.encode())
        toc += name_b + b"\x00" * (entry_len - pyc.TOC_LEN - len(name_b))
    toc_bytes = bytes(toc)
    toc_offset = len(data_area)
    cookie = struct.pack(pyc.COOKIE_FMT, pyc.COOKIE_MAGIC,
                         0, toc_offset, len(toc_bytes), 3110, b"python311.dll")
    # pkg_length counts from start of archive to end of cookie
    pkg_length = len(data_area) + len(toc_bytes) + pyc.COOKIE_LEN
    cookie = struct.pack(pyc.COOKIE_FMT, pyc.COOKIE_MAGIC,
                         pkg_length, toc_offset, len(toc_bytes), 3110,
                         b"python311.dll")
    return bytes(data_area) + toc_bytes + cookie


class TestPyc(unittest.TestCase):
    def test_parse_and_disassemble(self):
        blob = make_pyc(SRC)
        info = pyc.sniff_pyc(blob)
        self.assertIsNotNone(info)
        self.assertEqual(info.version, "3.11")
        self.assertTrue(info.marshal_ok)
        report = pyc.pyc_report(info)
        self.assertIn("Greeter", report)
        self.assertIn("greet", report)
        self.assertIn("RETURN", report or "")

    def test_walk_code_finds_methods(self):
        info = pyc.sniff_pyc(make_pyc(SRC))
        names = [c.co_name for c in pyc.walk_code(info.code)]
        self.assertIn("Greeter", names)
        self.assertIn("__init__", names)
        self.assertIn("greet", names)
        self.assertIn("top", names)

    def test_extract_path(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "sample.pyc").write_bytes(make_pyc(SRC))
            out = d / "out"
            results = pyc.extract_path(d, out)
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].errors, [])
            self.assertEqual(results[0].details["unmarshalled"], True)

    def test_pyinstaller_parse(self):
        entries = {
            "main": (make_pyc(SRC), "s"),
            "mypkg.mod": (make_pyc("X = 1\n"), "m"),
            "data.bin": (b"\x00\x01\x02", "b"),
        }
        blob = build_pyinstaller(entries)
        info = pyc.parse_pyinstaller(blob)
        self.assertIsNotNone(info)
        self.assertEqual(len(info.entries), 3)
        names = {e.name for e in info.entries}
        self.assertEqual(names, {"main", "mypkg.mod", "data.bin"})
        with tempfile.TemporaryDirectory() as td:
            res = pyc.extract_pyinstaller(info, Path(td) / "out")
            self.assertEqual(res.errors, [])
            self.assertGreaterEqual(res.files_written, 3)

    def test_pyinstaller_directory(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "game.exe").write_bytes(build_pyinstaller({
                "main": (make_pyc(SRC), "s")}))
            results = pyc.extract_path(d, d / "out")
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].errors, [])
            self.assertGreaterEqual(results[0].files_written, 1)

    def test_detect(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "a.pyc").write_bytes(make_pyc(SRC))
            findings = pyc.detect(d)
            self.assertTrue(any(f.engine == "python-bytecode" for f in findings))


if __name__ == "__main__":
    unittest.main(verbosity=2)
