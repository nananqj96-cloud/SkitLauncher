from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import lua  # noqa: E402


class TestLua(unittest.TestCase):
    def test_header_and_extract(self):
        # Lua 5.3, little endian, 4-byte int/size_t/instruction, 8-byte number.
        blob = b"\x1bLua\x53\x00\x00\x04\x08\x04\x08\x00" + b"\x00" * 8
        info = lua.parse_lua_header(blob)
        self.assertIsNotNone(info)
        self.assertEqual(info.version, "5.3")
        self.assertFalse(info.big_endian)
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "main.luac").write_bytes(blob)
            (root / "main.lua").write_text("return 1", encoding="utf-8")
            findings = lua.detect(root)
            self.assertTrue(any(f.engine == "lua" for f in findings))
            results = lua.extract_path(root, root / "out")
            self.assertEqual(sum(r.files_written for r in results), 2)
            self.assertTrue((root / "out" / "luac" / "main.txt").exists())

    def test_rejects_plain_text(self):
        self.assertIsNone(lua.parse_lua_header(b"return 1\n"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
