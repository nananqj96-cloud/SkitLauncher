from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import unity  # noqa: E402


def lz4_literal_only(data: bytes) -> bytes:
    """Encode data as a single LZ4 block with literals only."""
    out = bytearray()
    lit = len(data)
    if lit < 15:
        out.append(lit << 4)
    else:
        out.append(0xF0)
        rem = lit - 15
        while rem >= 255:
            out.append(255)
            rem -= 255
        out.append(rem)
    out += data
    return bytes(out)


def build_unityfs(nodes: dict[str, bytes], version: int = 6,
                  compression: int = 0) -> bytes:
    stream = bytearray()
    entries = []
    for path, blob in nodes.items():
        entries.append((path, len(stream), len(blob)))
        stream += blob
    stream = bytes(stream)
    block = stream
    if compression in (2, 3):
        block = lz4_literal_only(stream)
    flags = compression & 0x3F
    header_len = (len(b"UnityFS\x00") + 4 + len(b"5.6.0f1\x00") +
                  len(b"2019.4.10f1\x00") + 8 + 4 + 4 + 4)
    if version >= 7:
        header_len = (header_len + 15) // 16 * 16
    blocktable = bytearray()
    blocktable += b"\x00" * 16
    blocktable += struct.pack(">I", 1)
    blocktable += struct.pack(">IIH", len(stream), len(block), compression)
    blocktable += struct.pack(">I", len(entries))
    for path, off, size in entries:
        blocktable += struct.pack(">qqI", off, size, 0)
        blocktable += path.encode() + b"\x00"
    total = header_len + len(blocktable) + len(block)
    header = (b"UnityFS\x00" + struct.pack(">I", version) + b"5.6.0f1\x00" +
              b"2019.4.10f1\x00" + struct.pack(">q", total) +
              struct.pack(">I", len(blocktable)) +
              struct.pack(">I", len(blocktable)) + struct.pack(">I", flags))
    if version >= 7:
        header += b"\x00" * (header_len - len(header))
    assert len(header) == header_len
    return header + bytes(blocktable) + block


class TestUnity(unittest.TestCase):
    NODES = {
        "CAB-abcdef1234567890": b"SerializedFile\x00" + bytes(range(64)),
        "CAB-abcdef1234567890.resS": b"RESSDATA" * 8,
    }

    def test_parse_uncompressed(self):
        blob = build_unityfs(self.NODES, version=6)
        b = unity.parse_unityfs(blob)
        self.assertEqual(b.error, "", b.error)
        self.assertEqual(b.format_version, 6)
        self.assertEqual(b.engine_version, "2019.4.10f1")
        self.assertEqual(len(b.nodes), 2)
        self.assertEqual(b.compression, "none")
        self.assertEqual(len(b.stream), sum(len(v) for v in self.NODES.values()))

    def test_parse_lz4(self):
        blob = build_unityfs(self.NODES, version=6, compression=2)
        b = unity.parse_unityfs(blob)
        self.assertEqual(b.error, "", b.error)
        self.assertEqual(b.compression, "LZ4")
        self.assertEqual(b.stream, b"".join(self.NODES.values()))

    def test_extract(self):
        blob = build_unityfs(self.NODES, version=6)
        b = unity.parse_unityfs(blob)
        with tempfile.TemporaryDirectory() as td:
            res = unity.extract_bundle(b, Path(td) / "out")
            self.assertEqual(res.errors, [], res.errors)
            self.assertEqual(res.files_written, 2)
            self.assertEqual((Path(td) / "out" / "CAB-abcdef1234567890").read_bytes(),
                             self.NODES["CAB-abcdef1234567890"])

    def test_extract_path(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "data.unity3d").write_bytes(build_unityfs(self.NODES, version=6))
            res = unity.extract_path(d, d / "out")
            self.assertEqual(len(res), 1)
            self.assertEqual(res[0].errors, [])

    def test_detect_mono(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            mgd = d / "Game_Data" / "Managed"
            mgd.mkdir(parents=True)
            (mgd / "Assembly-CSharp.dll").write_bytes(b"\x00" * 16)
            findings = unity.detect(d)
            self.assertTrue(any(f.engine == "unity-mono" for f in findings))

    def test_detect_il2cpp(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "GameAssembly.dll").write_bytes(b"\x00" * 16)
            (d / "global-metadata.dat").write_bytes(b"\x00" * 16)
            findings = unity.detect(d)
            self.assertTrue(any(f.engine == "unity-il2cpp" for f in findings))


if __name__ == "__main__":
    unittest.main(verbosity=2)
