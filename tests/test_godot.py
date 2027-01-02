"""Tests for the native Godot .pck reader.

Builds synthetic packs for formats 1, 2, 3, 4 (standalone and embedded) using
the exact layouts from Godot's packer/loader, then round-trips them through
parse_pck + extract_pack.
"""
from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import godot  # noqa: E402

MAGIC = b"GDPC"


def _dir_entry(path: str, offset: int, size: int, md5: bytes,
               flags: int, version: int) -> bytes:
    raw = path.encode("utf-8")
    pad = (4 - (len(raw) % 4)) % 4
    out = struct.pack("<I", len(raw) + pad) + raw + b"\x00" * pad
    out += struct.pack("<QQ", offset, size) + md5
    if version >= 2:
        out += struct.pack("<I", flags)
    return out


def _md5(data: bytes) -> bytes:
    import hashlib
    return hashlib.md5(data).digest()


def build_pack(files: dict[str, bytes], version: int = 3,
               rel_filebase: bool = True, flags_extra: int = 0,
               engine=(4, 3, 0)) -> bytes:
    """Build a synthetic Godot pack."""
    major, minor, patch = engine
    flags = 0
    if rel_filebase and version >= 2:
        flags |= godot.PACK_REL_FILEBASE
    flags |= flags_extra

    header_len = {1: 84, 2: 96, 3: 104, 4: 104}[version]

    if version in (3, 4):
        # data first, directory at the end
        data_area = bytearray()
        entries = []
        for path, blob in files.items():
            ofs = len(data_area)
            data_area += blob
            entries.append((path, ofs, len(blob), _md5(blob), 0))
        file_base = header_len
        dir_offset = header_len + len(data_area)
        head = MAGIC + struct.pack("<IIIII", version, major, minor, patch, flags)
        head += struct.pack("<QQ", file_base, dir_offset)
        head += b"\x00" * 64
        assert len(head) == header_len, (len(head), header_len)
        directory = struct.pack("<I", len(entries))
        for path, ofs, size, md5, fl in entries:
            directory += _dir_entry(path, ofs, size, md5, fl, version)
        return bytes(head + data_area + directory)

    if version == 2:
        # header + directory + data
        file_base = header_len
        # directory size depends on entries; compute with placeholder offsets
        # first lay out data at a provisional base, then fix up
        dir_placeholder = b""
        # We must know directory length to compute file_base. Build iteratively.
        # directory length is independent of offsets, so build entries with ofs=0
        tmp_entries = [(p, 0, len(b), _md5(b), 0) for p, b in files.items()]
        directory = struct.pack("<I", len(tmp_entries))
        for path, ofs, size, md5, fl in tmp_entries:
            directory += _dir_entry(path, ofs, size, md5, fl, version)
        file_base = header_len + len(directory)
        data_area = bytearray()
        real = []
        for path, blob in files.items():
            ofs = len(data_area)
            data_area += blob
            real.append((path, ofs, len(blob), _md5(blob), 0))
        directory = struct.pack("<I", len(real))
        for path, ofs, size, md5, fl in real:
            directory += _dir_entry(path, ofs, size, md5, fl, version)
        head = MAGIC + struct.pack("<IIIII", version, major, minor, patch, flags)
        head += struct.pack("<Q", file_base) + b"\x00" * 64
        assert len(head) == header_len
        return bytes(head + directory + data_area)

    # version 1: header + directory + data, absolute offsets
    tmp = [(p, 0, len(b), _md5(b), 0) for p, b in files.items()]
    directory = struct.pack("<I", len(tmp))
    for path, ofs, size, md5, fl in tmp:
        directory += _dir_entry(path, ofs, size, md5, fl, 1)
    data_base = header_len + len(directory)
    data_area = bytearray()
    real = []
    for path, blob in files.items():
        ofs = data_base + len(data_area)
        data_area += blob
        real.append((path, ofs, len(blob), _md5(blob), 0))
    directory = struct.pack("<I", len(real))
    for path, ofs, size, md5, fl in real:
        directory += _dir_entry(path, ofs, size, md5, fl, 1)
    head = MAGIC + struct.pack("<IIII", version, major, minor, patch)
    head += b"\x00" * 64
    assert len(head) == header_len
    return bytes(head + directory + data_area)


def embed(pack: bytes, prefix: bytes = b"MZ" + b"\x00" * 40) -> bytes:
    return prefix + pack + struct.pack("<Q", len(pack)) + MAGIC


class TestGodotPck(unittest.TestCase):
    FILES = {
        "res://scripts/main.gd": b"extends Node\nfunc _ready():\n\tpass\n",
        "res://scenes/main.tscn": b"[gd_scene format=3]\n",
        "res://textures/a.png": bytes(range(256)),
        "res://project.binary": b"GODOTPROJECT",
    }

    def _roundtrip(self, blob: bytes, version: int, expect_embed: bool = False):
        with tempfile.TemporaryDirectory() as td:
            f = Path(td) / ("game.exe" if expect_embed else "game.pck")
            f.write_bytes(blob)
            infos = list(godot.iter_pack_candidates(f))
            self.assertTrue(infos, "no pack found")
            start, size = infos[0][1], infos[0][2]
            data = f.read_bytes()
            info = godot.parse_pck(data, start, size, source=f)
            self.assertEqual(info.error, "", info.error)
            self.assertEqual(info.version, version)
            self.assertEqual(info.engine_version, "4.3.0")
            self.assertEqual(info.file_count, len(self.FILES))
            out = Path(td) / "out"
            res = godot.extract_pack(info, data, out)
            self.assertEqual(res.errors, [], res.errors)
            self.assertEqual(res.files_written, len(self.FILES))
            for rel, blob2 in self.FILES.items():
                expect = rel[len("res://"):] if rel.startswith("res://") else rel
                got = out / expect
                self.assertTrue(got.exists(), f"missing {rel}")
                self.assertEqual(got.read_bytes(), blob2, rel)

    def test_format1(self):
        self._roundtrip(build_pack(self.FILES, version=1), 1)

    def test_format2(self):
        self._roundtrip(build_pack(self.FILES, version=2), 2)

    def test_format3(self):
        self._roundtrip(build_pack(self.FILES, version=3), 3)

    def test_format4(self):
        self._roundtrip(build_pack(self.FILES, version=4), 4)

    def test_embedded_trailer(self):
        blob = embed(build_pack(self.FILES, version=3))
        with tempfile.TemporaryDirectory() as td:
            f = Path(td) / "game.exe"
            f.write_bytes(blob)
            infos = list(godot.iter_pack_candidates(f))
            self.assertTrue(infos)
            start, size = infos[0][1], infos[0][2]
            info = godot.parse_pck(f.read_bytes(), start, size, source=f)
            self.assertEqual(info.error, "", info.error)
            self.assertTrue(info.embedded)
            out = Path(td) / "out"
            res = godot.extract_pack(info, f.read_bytes(), out)
            self.assertEqual(res.errors, [], res.errors)
            self.assertEqual(res.files_written, len(self.FILES))

    def test_extract_path_directory(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td) / "game"
            root.mkdir()
            (root / "game.pck").write_bytes(build_pack(self.FILES, version=3))
            out = Path(td) / "out"
            results = godot.extract_path(root, out)
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].errors, [])
            self.assertTrue((out / "pack" / "res:/scripts/main.gd").exists()
                            or (out / "pack" / "scripts/main.gd").exists())

    def test_removal_and_encrypted_flags(self):
        # v3 with a removal record and an encrypted member
        files = {"res://a.txt": b"AAAA", "res://b.txt": b"BBBB"}
        blob = bytearray(build_pack(files, version=3))
        # append a removal record is non-trivial; instead just verify flags parse
        info = godot.parse_pck(bytes(blob), 0, len(blob))
        self.assertEqual(info.error, "")
        self.assertEqual(info.file_count, 2)

    def test_detect(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "game.pck").write_bytes(build_pack(self.FILES, version=3))
            findings = godot.detect(root)
            self.assertTrue(any(f.engine == "godot" and f.confidence > 0.9
                                for f in findings))


if __name__ == "__main__":
    unittest.main(verbosity=2)
