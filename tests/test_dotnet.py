from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import dotnet  # noqa: E402


class MetadataBuilder:
    def __init__(self):
        self.strings = bytearray(b"\x00")
        self.blobs = bytearray(b"\x00")
        self.users = bytearray(b"\x00")
        self.string_ids = {}
        self.blob_ids = {}

    def string(self, value: str) -> int:
        if value in self.string_ids:
            return self.string_ids[value]
        offset = len(self.strings)
        self.strings += value.encode() + b"\x00"
        self.string_ids[value] = offset
        return offset

    def blob(self, value: bytes) -> int:
        if value in self.blob_ids:
            return self.blob_ids[value]
        offset = len(self.blobs)
        assert len(value) < 128
        self.blobs.append(len(value))
        self.blobs += value
        self.blob_ids[value] = offset
        return offset

    def user_string(self, value: str) -> int:
        raw = value.encode("utf-16le") + b"\x01"
        offset = len(self.users)
        self.users.append(len(raw))
        self.users += raw
        return offset

    def table_stream(self, rows: dict[int, list[dict]]) -> bytes:
        valid = sum(1 << table for table in rows)
        # All test indexes fit in two bytes (heap_sizes=0).
        header = struct.pack("<IBBBBQQ", 0, 2, 0, 0, 1, valid, 0)
        header += b"".join(struct.pack("<I", len(rows[t])) for t in sorted(rows))
        body = bytearray()
        for table in sorted(rows):
            for row in rows[table]:
                for name, kind in dotnet.SCHEMAS[table]:
                    value = row.get(name, 0)
                    if kind in ("u16", "index:4", "index:6", "index:8",
                                "index:2", "index:20", "index:23", "index:26",
                                "index:35", "index:42") or kind.startswith("coded:"):
                        body += struct.pack("<H", value)
                    elif kind == "u32":
                        body += struct.pack("<I", value)
                    elif kind == "string":
                        body += struct.pack("<H", self.string(value) if isinstance(value, str) else value)
                    elif kind == "blob":
                        body += struct.pack("<H", self.blob(value) if isinstance(value, bytes) else value)
                    elif kind == "guid":
                        body += struct.pack("<H", value)
                    else:
                        raise AssertionError(kind)
        return header + bytes(body)

    def root(self, rows: dict[int, list[dict]]) -> bytes:
        streams = {
            "#~": self.table_stream(rows),
            "#Strings": bytes(self.strings),
            "#Blob": bytes(self.blobs),
            "#US": bytes(self.users),
        }
        version = b"v4.0.30319\x00"
        prefix = b"BSJB" + struct.pack("<HHII", 1, 1, 0, len(version)) + version
        prefix += b"\x00" * ((-len(prefix)) % 4)
        prefix += struct.pack("<HH", 0, len(streams))
        header_size = len(prefix)
        for name in streams:
            encoded = name.encode() + b"\x00"
            encoded += b"\x00" * ((-len(encoded)) % 4)
            header_size += 8 + len(encoded)
        header_size = (header_size + 3) & ~3
        offset = header_size
        headers = bytearray()
        payload = bytearray()
        for name, data in streams.items():
            encoded = name.encode() + b"\x00"
            encoded += b"\x00" * ((-len(encoded)) % 4)
            headers += struct.pack("<II", offset, len(data)) + encoded
            payload += data
            offset += len(data)
        prefix += b"\x00" * (header_size - len(prefix) - len(headers))
        return prefix + bytes(headers) + bytes(payload)


def make_metadata() -> bytes:
    b = MetadataBuilder()
    # Build all heap references before rendering the table stream.
    rows = {
        0: [{"Generation": 0, "Name": "Demo.dll", "Mvid": 0, "EncId": 0,
             "EncBaseId": 0}],
        1: [{"ResolutionScope": 0, "Name": "Object", "Namespace": "System"}],
        2: [{"Flags": 1, "Name": "Hello", "Namespace": "Demo",
             "Extends": (1 << 2) | 1, "FieldList": 1, "MethodList": 1}],
        4: [{"Flags": 6, "Name": "value", "Signature": b""}],
        6: [{"RVA": 0x2500, "ImplFlags": 0, "Flags": 0x0016,
             "Name": "add", "Signature": b"\x00\x01", "ParamList": 0}],
        32: [{"HashAlgId": 0x8004, "MajorVersion": 1, "MinorVersion": 2,
              "BuildNumber": 3, "RevisionNumber": 4, "Flags": 0,
              "PublicKey": b"", "Name": "DemoAssembly", "Culture": ""}],
    }
    # Ensure the method signature and assembly strings are in the heaps before
    # table_stream renders the rows.
    b.string("Demo.dll"); b.string("Object"); b.string("System")
    b.string("Hello"); b.string("Demo"); b.string("value")
    b.string("add"); b.string("DemoAssembly"); b.string("")
    b.blob(b""); b.blob(b"\x00\x01")
    return b.root(rows)


def make_pe(metadata: bytes) -> bytes:
    pe = 0x80
    optional = pe + 24
    optional_size = 0xE0
    section_table = optional + optional_size
    raw_ptr = 0x400
    raw_size = 0x800
    va = 0x2000
    metadata_rva = va + 0x200
    cli_rva = va + 0x400
    method_rva = va + 0x500
    data = bytearray(raw_ptr + raw_size)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3C, pe)
    data[pe:pe + 4] = b"PE\x00\x00"
    struct.pack_into("<HHIIIHH", data, pe + 4, 0x14C, 1, 0, 0, 0,
                     optional_size, 0x0102)
    struct.pack_into("<H", data, optional, 0x10B)
    struct.pack_into("<I", data, optional + 92, 16)
    dir_base = optional + 96
    struct.pack_into("<II", data, dir_base + 14 * 8, cli_rva, 72)
    section = section_table
    data[section:section + 8] = b".text\x00\x00\x00"
    struct.pack_into("<IIII", data, section + 8, raw_size, va, raw_size, raw_ptr)
    struct.pack_into("<I", data, section + 36, 0x60000020)
    section_data = bytearray(raw_size)
    section_data[0x200:0x200 + len(metadata)] = metadata
    struct.pack_into("<IHHII", section_data, 0x400, 72, 2, 5,
                     metadata_rva, len(metadata))
    struct.pack_into("<II", section_data, 0x400 + 16, 1, 0)
    # tiny header + ldarg.0 + call method 1 + ret
    code = bytes([0x02, 0x28, 0x01, 0x00, 0x00, 0x06, 0x2A])
    section_data[0x500] = (len(code) << 2) | 2
    section_data[0x501:0x501 + len(code)] = code
    data[raw_ptr:raw_ptr + raw_size] = section_data
    return bytes(data)


class TestDotNet(unittest.TestCase):
    def test_metadata_and_cil(self):
        info = dotnet.parse_dotnet(make_pe(make_metadata()))
        self.assertEqual(info.error, "", info.error)
        self.assertEqual(info.assembly_name, "DemoAssembly")
        self.assertEqual(info.assembly_version, "1.2.3.4")
        self.assertEqual(info.types[0].full_name, "Demo.Hello")
        self.assertEqual(info.types[0].extends, "System.Object")
        self.assertEqual(info.types[0].fields, ["value"])
        self.assertEqual(info.methods[0].name, "add")
        self.assertIn("ldarg.0", info.methods[0].il)
        self.assertIn("call add", info.methods[0].il)
        self.assertIn("ret", info.methods[0].il)
        report = dotnet.metadata_report(info)
        self.assertIn("TYPE Demo.Hello", report)
        self.assertIn("METHOD add", report)

    def test_native_pe_is_not_managed(self):
        data = bytearray(make_pe(make_metadata()))
        # Clear the CLI data-directory entry.
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        optional = pe + 24
        struct.pack_into("<II", data, optional + 96 + 14 * 8, 0, 0)
        info = dotnet.parse_dotnet(bytes(data))
        self.assertIn("no CLI", info.error)

    def test_extract_and_detect(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            dll = root / "Demo.dll"
            dll.write_bytes(make_pe(make_metadata()))
            self.assertTrue(dotnet.sniff_dotnet(dll))
            findings = dotnet.detect(root)
            self.assertTrue(any(f.engine == "dotnet" for f in findings))
            results = dotnet.extract_path(dll, root / "out")
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].errors, [], results[0].errors)
            self.assertEqual(results[0].details["types"], 1)
            self.assertTrue((root / "out" / "reports" / "DemoAssembly.il.txt").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
