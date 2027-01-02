from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr import cli, terms  # noqa: E402
from gsr.detector import detect_target, extract_target  # noqa: E402


class TestDetectorAndCli(unittest.TestCase):
    def make_target(self, root: Path) -> Path:
        target = root / "game"
        target.mkdir()
        (target / "Game.cs").write_text("class Game { }", encoding="utf-8")
        with zipfile.ZipFile(target / "assets.zip", "w") as zf:
            zf.writestr("data/message.txt", b"hello")
        return target

    def test_detect_and_extract_pipeline(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            target = self.make_target(root)
            report = detect_target(target)
            self.assertTrue(any(f.engine == "source" for f in report.findings))
            self.assertTrue(any(f.engine == "generic-archive" for f in report.findings))
            out = root / "recovered"
            report2, results = extract_target(target, out)
            self.assertTrue((out / "report.json").exists())
            self.assertTrue((out / "generic" / "source" / "Game.cs").exists())
            self.assertTrue((out / "generic" / "archive0001" / "data" / "message.txt").exists()
                            or any((out / "generic").rglob("message.txt")))
            payload = json.loads((out / "report.json").read_text())
            self.assertIn("results", payload)

    def test_cli_json_and_terms(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            target = self.make_target(root)
            config = root / "config"
            with mock.patch.object(terms, "CONFIG_DIR", config), \
                    mock.patch.object(terms, "CONFIG_FILE", config / "config.json"):
                stream = io.StringIO()
                with contextlib.redirect_stdout(stream):
                    code = cli.main(["detect", str(target), "--yes", "--json"])
                self.assertEqual(code, 0)
                payload = json.loads(stream.getvalue())
                self.assertEqual(payload["target"], str(target))
                self.assertTrue(payload["findings"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
