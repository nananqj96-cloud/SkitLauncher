from __future__ import annotations

import io
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import generic  # noqa: E402


class TestGeneric(unittest.TestCase):
    def test_zip_and_traversal(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            archive = root / "assets.zip"
            with zipfile.ZipFile(archive, "w") as zf:
                zf.writestr("scripts/a.txt", b"hello")
                zf.writestr("../escape.txt", b"bad")
            results = generic.extract_path(archive, root / "out")
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].files_written, 1)
            self.assertTrue((root / "out" / "archive" / "scripts" / "a.txt").exists())
            self.assertFalse((root / "escape.txt").exists())
            self.assertTrue(results[0].errors)

    def test_tar_and_source(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            archive = root / "source.tar"
            with tarfile.open(archive, "w") as tf:
                payload = b"print('hello')\n"
                info = tarfile.TarInfo("pkg/main.py")
                info.size = len(payload)
                tf.addfile(info, io.BytesIO(payload))
                link = tarfile.TarInfo("link")
                link.type = tarfile.SYMTYPE
                link.linkname = "/etc/passwd"
                tf.addfile(link)
            results = generic.extract_path(archive, root / "out")
            self.assertEqual(results[0].files_written, 1)
            self.assertEqual(results[0].files_skipped, 1)
            self.assertTrue((root / "out" / "archive" / "pkg" / "main.py").exists())
            (root / "Game.cs").write_text("class Game {}", encoding="utf-8")
            found = generic.detect(root)
            self.assertTrue(any(f.engine == "source" for f in found))

    def test_unreal_detection(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "Game.pak").write_bytes(b"not really a pak")
            found = generic.detect(root)
            self.assertTrue(any(f.engine == "unreal" for f in found))


if __name__ == "__main__":
    unittest.main(verbosity=2)
