"""Managed .NET recovery: PE/CLI metadata and CIL disassembly.

This is deliberately a metadata/IL reader, not a C# decompiler.  It can recover
assembly names, types, fields, methods, method bodies and a readable CIL
listing.  Use ILSpy/dnSpy for C# source when that is what you need.

The parser implements the ECMA-335 metadata root and the standard tables used
by ordinary assemblies.  It is self contained so the Windows executable does
not need .NET installed on the machine being analysed.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Optional

from ..models import ExtractionResult, Finding
from ..utils import Progress, Reader, logical_rel_path, safe_write


class MetadataError(ValueError):
    pass


# Coded-index definitions: (tag bits, table ids).  The tag values themselves
# are only needed when resolving a token; the order below is ECMA-335 order.
CODED = {
    "TypeDefOrRef": (2, (2, 1, 27)),
    "HasConstant": (2, (4, 8, 23)),
    "HasCustomAttribute": (5, (6, 4, 1, 2, 8, 9, 10, 0, 14, 23, 20, 17,
                                      26, 27, 32, 35, 38, 39, 40, 42, 44, 43)),
    "HasFieldMarshal": (1, (4, 8)),
    "HasDeclSecurity": (2, (2, 6, 32)),
    "MemberRefParent": (3, (2, 1, 26, 6, 27)),
    "HasSemantics": (1, (20, 23)),
    "MethodDefOrRef": (1, (6, 10)),
    "MemberForwarded": (1, (4, 6)),
    "Implementation": (2, (38, 35, 39)),
    "CustomAttributeType": (3, (None, None, 6, 10, None)),
    "ResolutionScope": (2, (0, 26, 35, 1)),
    "TypeOrMethodDef": (1, (2, 6)),
}

# field kind: u16/u32/string/guid/blob, index:NN, or coded:NAME
SCHEMAS: dict[int, list[tuple[str, str]]] = {
    0: [("Generation", "u16"), ("Name", "string"), ("Mvid", "guid"),
        ("EncId", "guid"), ("EncBaseId", "guid")],
    1: [("ResolutionScope", "coded:ResolutionScope"), ("Name", "string"),
        ("Namespace", "string")],
    2: [("Flags", "u32"), ("Name", "string"), ("Namespace", "string"),
        ("Extends", "coded:TypeDefOrRef"), ("FieldList", "index:4"),
        ("MethodList", "index:6")],
    3: [("Field", "index:4")],
    4: [("Flags", "u16"), ("Name", "string"), ("Signature", "blob")],
    5: [("Method", "index:6")],
    6: [("RVA", "u32"), ("ImplFlags", "u16"), ("Flags", "u16"),
        ("Name", "string"), ("Signature", "blob"), ("ParamList", "index:8")],
    7: [("Param", "index:8")],
    8: [("Flags", "u16"), ("Sequence", "u16"), ("Name", "string")],
    9: [("Class", "index:2"), ("Interface", "coded:TypeDefOrRef")],
    10: [("Class", "coded:MemberRefParent"), ("Name", "string"),
         ("Signature", "blob")],
    11: [("Type", "u16"), ("Parent", "coded:HasConstant"), ("Value", "blob")],
    12: [("Parent", "coded:HasCustomAttribute"),
         ("Type", "coded:CustomAttributeType"), ("Value", "blob")],
    13: [("Parent", "coded:HasFieldMarshal"), ("NativeType", "blob")],
    14: [("Action", "u16"), ("Parent", "coded:HasDeclSecurity"),
         ("PermissionSet", "blob")],
    15: [("PackingSize", "u16"), ("ClassSize", "u32"), ("Parent", "index:2")],
    16: [("Offset", "u32"), ("Field", "index:4")],
    17: [("Signature", "blob")],
    18: [("Parent", "index:2"), ("EventList", "index:20")],
    19: [("Event", "index:20")],
    20: [("EventFlags", "u16"), ("Name", "string"),
         ("EventType", "coded:TypeDefOrRef")],
    21: [("Parent", "index:2"), ("PropertyList", "index:23")],
    22: [("Property", "index:23")],
    23: [("Flags", "u16"), ("Name", "string"), ("Type", "blob")],
    24: [("Semantics", "u16"), ("Method", "index:6"),
         ("Association", "coded:HasSemantics")],
    25: [("Class", "index:2"), ("MethodBody", "coded:MethodDefOrRef"),
         ("MethodDeclaration", "coded:MethodDefOrRef")],
    26: [("Name", "string")],
    27: [("Signature", "blob")],
    28: [("MappingFlags", "u16"), ("MemberForwarded", "coded:MemberForwarded"),
         ("ImportName", "string"), ("ImportScope", "index:26")],
    29: [("RVA", "u32"), ("Field", "index:4")],
    30: [("Token", "u32"), ("FuncCode", "u32")],
    31: [("Token", "u32")],
    32: [("HashAlgId", "u32"), ("MajorVersion", "u16"),
         ("MinorVersion", "u16"), ("BuildNumber", "u16"),
         ("RevisionNumber", "u16"), ("Flags", "u32"), ("PublicKey", "blob"),
         ("Name", "string"), ("Culture", "string")],
    33: [("Processor", "u32")],
    34: [("OSPlatformId", "u32"), ("OSMajor", "u32"), ("OSMinor", "u32")],
    35: [("MajorVersion", "u16"), ("MinorVersion", "u16"),
         ("BuildNumber", "u16"), ("RevisionNumber", "u16"), ("Flags", "u32"),
         ("PublicKeyOrToken", "blob"), ("Name", "string"), ("Culture", "string"),
         ("HashValue", "blob")],
    36: [("Processor", "u32"), ("AssemblyRef", "index:35")],
    37: [("OSPlatformId", "u32"), ("OSMajor", "u32"), ("OSMinor", "u32"),
         ("AssemblyRef", "index:35")],
    38: [("Flags", "u32"), ("Name", "string"), ("HashValue", "blob")],
    39: [("Flags", "u32"), ("TypeDefId", "u32"), ("TypeName", "string"),
         ("TypeNamespace", "string"), ("Implementation", "coded:Implementation")],
    40: [("Offset", "u32"), ("Flags", "u32"), ("Name", "string"),
         ("Implementation", "coded:Implementation")],
    41: [("NestedClass", "index:2"), ("EnclosingClass", "index:2")],
    42: [("Number", "u16"), ("Flags", "u16"), ("Owner", "coded:TypeOrMethodDef"),
         ("Name", "string")],
    43: [("Method", "coded:MethodDefOrRef"), ("Instantiation", "blob")],
    44: [("Owner", "index:42"), ("Constraint", "coded:TypeDefOrRef")],
}


@dataclass
class Table:
    number: int
    rows: int
    row_size: int
    offset: int


@dataclass
class TypeInfo:
    name: str
    namespace: str
    extends: str = ""
    fields: list[str] = field(default_factory=list)
    methods: list[str] = field(default_factory=list)

    @property
    def full_name(self) -> str:
        return f"{self.namespace}.{self.name}" if self.namespace else self.name


@dataclass
class MethodInfo:
    name: str
    owner: str = ""
    signature: bytes = b""
    rva: int = 0
    il: str = ""


@dataclass
class DotNetInfo:
    source: Path
    machine: int = 0
    pe32: bool = False
    runtime_version: str = ""
    metadata_version: str = ""
    streams: dict[str, tuple[int, int]] = field(default_factory=dict)
    assembly_name: str = ""
    assembly_version: str = ""
    types: list[TypeInfo] = field(default_factory=list)
    methods: list[MethodInfo] = field(default_factory=list)
    metadata: Optional["Metadata"] = None
    error: str = ""


class Metadata:
    """A parsed CLI metadata root."""

    def __init__(self, data: bytes):
        self.data = data
        if len(data) < 20 or data[:4] != b"BSJB":
            raise MetadataError("not a CLI metadata root (BSJB missing)")
        self.major, self.minor = struct.unpack_from("<HH", data, 4)
        version_len = struct.unpack_from("<I", data, 12)[0]
        if version_len > len(data) - 16:
            raise MetadataError("invalid metadata version length")
        self.version = data[16:16 + version_len].split(b"\x00", 1)[0].decode(
            "utf-8", "replace")
        pos = 16 + version_len
        pos = (pos + 3) & ~3
        if pos + 4 > len(data):
            raise MetadataError("truncated metadata stream header")
        _flags, stream_count = struct.unpack_from("<HH", data, pos)
        pos += 4
        self.streams: dict[str, tuple[int, int]] = {}
        for _ in range(stream_count):
            if pos + 8 > len(data):
                raise MetadataError("truncated stream header")
            offset, size = struct.unpack_from("<II", data, pos)
            pos += 8
            end = data.find(b"\x00", pos, min(pos + 32, len(data)))
            if end < 0:
                raise MetadataError("invalid stream name")
            name = data[pos:end].decode("ascii", "replace")
            pos = (end + 1 + 3) & ~3
            if offset + size > len(data):
                raise MetadataError(f"stream {name} is out of range")
            self.streams[name] = (offset, size)
        table_name = "#~" if "#~" in self.streams else "#-"
        if table_name not in self.streams:
            raise MetadataError("metadata has no #~/#- table stream")
        toff, tsize = self.streams[table_name]
        self._parse_tables(data[toff:toff + tsize])
        self.heaps = {
            "string": self._stream("#Strings"),
            "blob": self._stream("#Blob"),
            "guid": self._stream("#GUID"),
            "us": self._stream("#US"),
        }
        self._row_cache: dict[int, list[dict]] = {}

    def _stream(self, name: str) -> bytes:
        if name not in self.streams:
            return b""
        off, size = self.streams[name]
        return self.data[off:off + size]

    def _index_size(self, table: int) -> int:
        return 2 if self.row_counts.get(table, 0) < 65536 else 4

    def _coded_size(self, name: str) -> int:
        bits, tables = CODED[name]
        maximum = max((self.row_counts.get(t, 0) for t in tables if t is not None),
                      default=0)
        return 2 if maximum < (1 << (16 - bits)) else 4

    def _field_size(self, kind: str) -> int:
        if kind == "u16":
            return 2
        if kind == "u32":
            return 4
        if kind == "string":
            return 4 if self.heap_sizes & 1 else 2
        if kind == "guid":
            return 4 if self.heap_sizes & 2 else 2
        if kind == "blob":
            return 4 if self.heap_sizes & 4 else 2
        if kind.startswith("index:"):
            return self._index_size(int(kind.split(":", 1)[1]))
        if kind.startswith("coded:"):
            return self._coded_size(kind.split(":", 1)[1])
        raise MetadataError(f"unknown field kind {kind}")

    def _parse_tables(self, data: bytes) -> None:
        self._table_data = data
        if len(data) < 24:
            raise MetadataError("truncated table header")
        _reserved, major, minor, self.heap_sizes, _one = struct.unpack_from(
            "<IBBBB", data, 0)
        self.table_major, self.table_minor = major, minor
        valid, _sorted = struct.unpack_from("<QQ", data, 8)
        pos = 24
        self.row_counts: dict[int, int] = {}
        for table in range(64):
            if valid & (1 << table):
                if pos + 4 > len(data):
                    raise MetadataError("truncated row counts")
                self.row_counts[table] = struct.unpack_from("<I", data, pos)[0]
                pos += 4
        self.tables: dict[int, Table] = {}
        for table, rows in self.row_counts.items():
            if table not in SCHEMAS:
                raise MetadataError(f"unsupported metadata table 0x{table:02x}")
            row_size = sum(self._field_size(kind) for _, kind in SCHEMAS[table])
            if rows > 10_000_000 or pos + rows * row_size > len(data):
                raise MetadataError(f"table 0x{table:02x} is out of range")
            self.tables[table] = Table(table, rows, row_size, pos)
            pos += rows * row_size

    def row(self, table: int, index: int) -> dict:
        rows = self.rows(table)
        return rows[index - 1] if 1 <= index <= len(rows) else {}

    def _row_bytes(self, table: int, index: int) -> bytes:
        if table not in self.tables or not 1 <= index <= self.tables[table].rows:
            return b""
        t = self.tables[table]
        start = t.offset + (index - 1) * t.row_size
        return self._table_data[start:start + t.row_size]

    def rows(self, table: int) -> list[dict]:
        if table in self._row_cache:
            return self._row_cache[table]
        if table not in self.tables:
            return []
        out = []
        for index in range(1, self.tables[table].rows + 1):
            raw = self._row_bytes(table, index)
            pos = 0
            item = {}
            for name, kind in SCHEMAS[table]:
                size = self._field_size(kind)
                chunk = raw[pos:pos + size]
                pos += size
                if kind in ("u16", "u32"):
                    value = int.from_bytes(chunk, "little")
                elif kind.startswith("index:") or kind.startswith("coded:"):
                    value = int.from_bytes(chunk, "little")
                elif kind == "string":
                    value = self.string(int.from_bytes(chunk, "little"))
                elif kind == "guid":
                    value = int.from_bytes(chunk, "little")
                elif kind == "blob":
                    value = self.blob(int.from_bytes(chunk, "little"))
                else:
                    value = chunk
                item[name] = value
            out.append(item)
        self._row_cache[table] = out
        return out

    def string(self, index: int) -> str:
        heap = self.heaps["string"]
        if not heap or index >= len(heap):
            return ""
        end = heap.find(b"\x00", index)
        if end < 0:
            end = len(heap)
        return heap[index:end].decode("utf-8", "replace")

    @staticmethod
    def _compressed_length(data: bytes, pos: int) -> tuple[int, int]:
        first = data[pos]
        if first & 0x80 == 0:
            return first, 1
        if first & 0xC0 == 0x80:
            return ((first & 0x3F) << 8) | data[pos + 1], 2
        if first & 0xE0 == 0xC0:
            return ((first & 0x1F) << 24) | (data[pos + 1] << 16) | \
                (data[pos + 2] << 8) | data[pos + 3], 4
        raise MetadataError("invalid compressed blob length")

    def blob(self, index: int) -> bytes:
        heap = self.heaps["blob"]
        if not heap or index >= len(heap):
            return b""
        try:
            length, used = self._compressed_length(heap, index)
            start = index + used
            return heap[start:start + length]
        except (IndexError, MetadataError):
            return b""

    def user_string(self, index: int) -> str:
        heap = self.heaps["us"]
        if not heap or index >= len(heap):
            return ""
        try:
            length, used = self._compressed_length(heap, index)
            start = index + used
            raw = heap[start:start + length]
            # The final byte is the terminal flag; UTF-16LE text precedes it.
            if raw and raw[-1] & 1:
                raw = raw[:-1]
            return raw.decode("utf-16le", "replace")
        except (IndexError, MetadataError, UnicodeError):
            return ""

    def type_name(self, table: int, index: int) -> str:
        if table not in (1, 2):
            return f"<table {table}:{index}>"
        row = self.rows(table)[index - 1] if 1 <= index <= self.tables[table].rows else {}
        name = row.get("Name", "")
        namespace = row.get("Namespace", "")
        return f"{namespace}.{name}" if namespace else name

    def coded_type(self, value: int) -> str:
        bits, tables = CODED["TypeDefOrRef"]
        tag = value & ((1 << bits) - 1)
        index = value >> bits
        table = tables[tag] if tag < len(tables) else None
        if table in (1, 2):
            return self.type_name(table, index)
        if table == 27:
            return f"<typespec:{index}>"
        return ""

    def token_name(self, token: int) -> str:
        table = token >> 24
        index = token & 0xFFFFFF
        if table == 0x70:
            return repr(self.user_string(index))
        if table in (1, 2):
            return self.type_name(table, index)
        if table in (4, 6, 8, 10, 23):
            rows = self.rows(table)
            if 1 <= index <= len(rows):
                row = rows[index - 1]
                name = row.get("Name", "")
                if table == 10:
                    parent = self.coded_member_ref_parent(row.get("Class", 0))
                    return f"{parent}::{name}" if parent else name
                return name
        if table == 0x2B:  # MethodSpec
            return f"<methodspec:{index}>"
        return f"<token 0x{token:08x}>"

    def coded_member_ref_parent(self, value: int) -> str:
        bits, tables = CODED["MemberRefParent"]
        tag = value & ((1 << bits) - 1)
        index = value >> bits
        table = tables[tag] if tag < len(tables) else None
        if table in (1, 2):
            return self.type_name(table, index)
        if table == 6:
            rows = self.rows(6)
            return rows[index - 1].get("Name", "") if 0 < index <= len(rows) else ""
        return ""


# --------------------------------------------------------------------------- #
# CIL disassembler
# --------------------------------------------------------------------------- #
IL_ONE = {
    0x00: ("nop", "none"), 0x01: ("break", "none"), 0x02: ("ldarg.0", "none"),
    0x03: ("ldarg.1", "none"), 0x04: ("ldarg.2", "none"),
    0x05: ("ldarg.3", "none"), 0x06: ("ldloc.0", "none"),
    0x07: ("ldloc.1", "none"), 0x08: ("ldloc.2", "none"),
    0x09: ("ldloc.3", "none"), 0x0A: ("stloc.0", "none"),
    0x0B: ("stloc.1", "none"), 0x0C: ("stloc.2", "none"),
    0x0D: ("stloc.3", "none"), 0x0E: ("ldarg.s", "var1"),
    0x0F: ("ldarga.s", "var1"), 0x10: ("starg.s", "var1"),
    0x11: ("ldloc.s", "var1"), 0x12: ("ldloca.s", "var1"),
    0x13: ("stloc.s", "var1"), 0x14: ("ldnull", "none"),
    0x15: ("ldc.i4.m1", "none"), 0x16: ("ldc.i4.0", "none"),
    0x17: ("ldc.i4.1", "none"), 0x18: ("ldc.i4.2", "none"),
    0x19: ("ldc.i4.3", "none"), 0x1A: ("ldc.i4.4", "none"),
    0x1B: ("ldc.i4.5", "none"), 0x1C: ("ldc.i4.6", "none"),
    0x1D: ("ldc.i4.7", "none"), 0x1E: ("ldc.i4.8", "none"),
    0x1F: ("ldc.i4.s", "i1"), 0x20: ("ldc.i4", "i4"),
    0x21: ("ldc.i8", "i8"), 0x22: ("ldc.r4", "r4"), 0x23: ("ldc.r8", "r8"),
    0x25: ("dup", "none"), 0x26: ("pop", "none"), 0x27: ("jmp", "method"),
    0x28: ("call", "method"), 0x29: ("calli", "sig"), 0x2A: ("ret", "none"),
    0x2B: ("br.s", "br1"), 0x2C: ("brfalse.s", "br1"),
    0x2D: ("brtrue.s", "br1"), 0x2E: ("beq.s", "br1"),
    0x2F: ("bge.s", "br1"), 0x30: ("bgt.s", "br1"),
    0x31: ("ble.s", "br1"), 0x32: ("blt.s", "br1"),
    0x33: ("bne.un.s", "br1"), 0x34: ("bge.un.s", "br1"),
    0x35: ("bgt.un.s", "br1"), 0x36: ("ble.un.s", "br1"),
    0x37: ("blt.un.s", "br1"), 0x38: ("br", "br4"),
    0x39: ("brfalse", "br4"), 0x3A: ("brtrue", "br4"),
    0x3B: ("beq", "br4"), 0x3C: ("bge", "br4"), 0x3D: ("bgt", "br4"),
    0x3E: ("ble", "br4"), 0x3F: ("blt", "br4"), 0x40: ("bne.un", "br4"),
    0x41: ("bge.un", "br4"), 0x42: ("bgt.un", "br4"),
    0x43: ("ble.un", "br4"), 0x44: ("blt.un", "br4"),
    0x45: ("switch", "switch"), 0x46: ("ldind.i1", "none"),
    0x47: ("ldind.u1", "none"), 0x48: ("ldind.i2", "none"),
    0x49: ("ldind.u2", "none"), 0x4A: ("ldind.i4", "none"),
    0x4B: ("ldind.u4", "none"), 0x4C: ("ldind.i8", "none"),
    0x4D: ("ldind.i", "none"), 0x4E: ("ldind.r4", "none"),
    0x4F: ("ldind.r8", "none"), 0x50: ("ldind.ref", "none"),
    0x51: ("stind.ref", "none"), 0x52: ("stind.i1", "none"),
    0x53: ("stind.i2", "none"), 0x54: ("stind.i4", "none"),
    0x55: ("stind.i8", "none"), 0x56: ("stind.r4", "none"),
    0x57: ("stind.r8", "none"), 0x58: ("add", "none"), 0x59: ("sub", "none"),
    0x5A: ("mul", "none"), 0x5B: ("div", "none"), 0x5C: ("div.un", "none"),
    0x5D: ("rem", "none"), 0x5E: ("rem.un", "none"), 0x5F: ("and", "none"),
    0x60: ("or", "none"), 0x61: ("xor", "none"), 0x62: ("shl", "none"),
    0x63: ("shr", "none"), 0x64: ("shr.un", "none"), 0x65: ("neg", "none"),
    0x66: ("not", "none"), 0x67: ("conv.i1", "none"),
    0x68: ("conv.i2", "none"), 0x69: ("conv.i4", "none"),
    0x6A: ("conv.i8", "none"), 0x6B: ("conv.r4", "none"),
    0x6C: ("conv.r8", "none"), 0x6D: ("conv.u4", "none"),
    0x6E: ("conv.u8", "none"), 0x6F: ("callvirt", "method"),
    0x70: ("cpobj", "type"), 0x71: ("ldobj", "type"),
    0x72: ("ldstr", "string"), 0x73: ("newobj", "method"),
    0x74: ("castclass", "type"), 0x75: ("isinst", "type"),
    0x76: ("conv.r.un", "none"), 0x79: ("unbox", "type"),
    0x7A: ("throw", "none"), 0x7B: ("ldfld", "field"),
    0x7C: ("ldflda", "field"), 0x7D: ("stfld", "field"),
    0x7E: ("ldsfld", "field"), 0x7F: ("ldsflda", "field"),
    0x80: ("stsfld", "field"), 0x81: ("stobj", "type"),
    0x82: ("conv.ovf.i1.un", "none"), 0x83: ("conv.ovf.i2.un", "none"),
    0x84: ("conv.ovf.i4.un", "none"), 0x85: ("conv.ovf.i8.un", "none"),
    0x86: ("conv.ovf.u1.un", "none"), 0x87: ("conv.ovf.u2.un", "none"),
    0x88: ("conv.ovf.u4.un", "none"), 0x89: ("conv.ovf.u8.un", "none"),
    0x8C: ("box", "type"), 0x8D: ("newarr", "type"),
    0x8E: ("ldlen", "none"), 0x8F: ("ldelema", "type"),
    0x90: ("ldelem.i1", "none"), 0x91: ("ldelem.u1", "none"),
    0x92: ("ldelem.i2", "none"), 0x93: ("ldelem.u2", "none"),
    0x94: ("ldelem.i4", "none"), 0x95: ("ldelem.u4", "none"),
    0x96: ("ldelem.i8", "none"), 0x97: ("ldelem.i", "none"),
    0x98: ("ldelem.r4", "none"), 0x99: ("ldelem.r8", "none"),
    0x9A: ("ldelem.ref", "none"), 0x9B: ("stelem.i", "none"),
    0x9C: ("stelem.i1", "none"), 0x9D: ("stelem.i2", "none"),
    0x9E: ("stelem.i4", "none"), 0x9F: ("stelem.i8", "none"),
    0xA0: ("stelem.r4", "none"), 0xA1: ("stelem.r8", "none"),
    0xA2: ("stelem.ref", "none"), 0xA3: ("ldelem", "type"),
    0xA4: ("stelem", "type"), 0xA5: ("unbox.any", "type"),
    0xB3: ("conv.ovf.i1", "none"), 0xB4: ("conv.ovf.u1", "none"),
    0xB5: ("conv.ovf.i2", "none"), 0xB6: ("conv.ovf.u2", "none"),
    0xB7: ("conv.ovf.i4", "none"), 0xB8: ("conv.ovf.u4", "none"),
    0xB9: ("conv.ovf.i8", "none"), 0xBA: ("conv.ovf.u8", "none"),
    0xC2: ("refanyval", "type"), 0xC3: ("ckfinite", "none"),
    0xC6: ("mkrefany", "type"), 0xD0: ("ldtoken", "token"),
    0xD1: ("conv.u2", "none"), 0xD2: ("conv.u1", "none"),
    0xD3: ("conv.i", "none"), 0xD4: ("conv.ovf.i", "none"),
    0xD5: ("conv.ovf.u", "none"), 0xD6: ("add.ovf", "none"),
    0xD7: ("add.ovf.un", "none"), 0xD8: ("mul.ovf", "none"),
    0xD9: ("mul.ovf.un", "none"), 0xDA: ("sub.ovf", "none"),
    0xDB: ("sub.ovf.un", "none"), 0xDC: ("endfinally", "none"),
    0xDD: ("leave", "br4"), 0xDE: ("leave.s", "br1"),
    0xDF: ("stind.i", "none"), 0xE0: ("conv.u", "none"),
}
IL_TWO = {
    0x00: ("arglist", "none"), 0x01: ("ceq", "none"),
    0x02: ("cgt", "none"), 0x03: ("cgt.un", "none"),
    0x04: ("clt", "none"), 0x05: ("clt.un", "none"),
    0x06: ("ldftn", "method"), 0x07: ("ldvirtftn", "method"),
    0x09: ("ldarg", "var2"), 0x0A: ("ldarga", "var2"),
    0x0B: ("starg", "var2"), 0x0C: ("ldloc", "var2"),
    0x0D: ("ldloca", "var2"), 0x0E: ("stloc", "var2"),
    0x0F: ("localloc", "none"), 0x11: ("endfilter", "none"),
    0x12: ("unaligned.", "u1"), 0x13: ("volatile.", "none"),
    0x14: ("tail.", "none"), 0x15: ("initobj", "type"),
    0x16: ("constrained.", "type"), 0x17: ("cpblk", "none"),
    0x18: ("initblk", "none"), 0x19: ("no.", "u1"),
    0x1A: ("rethrow", "none"), 0x1C: ("sizeof", "type"),
    0x1D: ("refanytype", "none"), 0x1E: ("readonly.", "none"),
}


def disassemble_il(code: bytes, metadata: Optional[Metadata] = None) -> str:
    out = []
    pos = 0
    while pos < len(code):
        start = pos
        op = code[pos]
        pos += 1
        if op == 0xFE:
            if pos >= len(code):
                out.append(f"IL_{start:04x}: <truncated>")
                break
            op = 0xFE00 | code[pos]
            pos += 1
            name, operand = IL_TWO.get(op & 0xFF, (f"0xfe{op & 0xff:02x}", "none"))
        else:
            name, operand = IL_ONE.get(op, (f"0x{op:02x}", "none"))
        value = ""
        try:
            if operand == "none":
                pass
            elif operand == "i1":
                value = str(struct.unpack_from("<b", code, pos)[0]); pos += 1
            elif operand == "u1":
                value = str(code[pos]); pos += 1
            elif operand == "i4":
                value = str(struct.unpack_from("<i", code, pos)[0]); pos += 4
            elif operand == "i8":
                value = str(struct.unpack_from("<q", code, pos)[0]); pos += 8
            elif operand == "r4":
                value = str(struct.unpack_from("<f", code, pos)[0]); pos += 4
            elif operand == "r8":
                value = str(struct.unpack_from("<d", code, pos)[0]); pos += 8
            elif operand == "var1":
                value = str(code[pos]); pos += 1
            elif operand == "var2":
                value = str(struct.unpack_from("<H", code, pos)[0]); pos += 2
            elif operand in ("br1", "br4"):
                size = 1 if operand == "br1" else 4
                fmt = "<b" if size == 1 else "<i"
                delta = struct.unpack_from(fmt, code, pos)[0]
                pos += size
                value = f"IL_{pos + delta:04x}"
            elif operand == "switch":
                count = struct.unpack_from("<I", code, pos)[0]
                pos += 4
                if count > 4096 or pos + count * 4 > len(code):
                    raise ValueError("bad switch")
                base = pos + count * 4
                targets = [struct.unpack_from("<i", code, pos + 4 * i)[0]
                           for i in range(count)]
                pos = base
                value = ", ".join(f"IL_{base + d:04x}" for d in targets)
            elif operand in ("method", "field", "type", "token", "sig", "string"):
                token = struct.unpack_from("<I", code, pos)[0]
                pos += 4
                value = metadata.token_name(token) if metadata else f"0x{token:08x}"
            else:
                value = "?"
        except (IndexError, struct.error, ValueError) as exc:
            out.append(f"IL_{start:04x}: {name} <malformed: {exc}>")
            break
        out.append(f"IL_{start:04x}: {name}" + (f" {value}" if value else ""))
    return "\n".join(out) + ("\n" if out else "")


def method_body(data: bytes, rva_to_offset, rva: int,
                metadata: Metadata) -> bytes:
    if not rva:
        return b""
    try:
        pos = rva_to_offset(rva)
        if pos is None or pos >= len(data):
            return b""
        first = data[pos]
        if first & 0x3 == 0x2:  # tiny header
            size = first >> 2
            return data[pos + 1:pos + 1 + size]
        if first & 0x3 == 0x3:  # fat header
            flags_size = struct.unpack_from("<H", data, pos)[0]
            header_size = ((flags_size >> 12) & 0xF) * 4
            if header_size < 12:
                return b""
            size = struct.unpack_from("<I", data, pos + 4)[0]
            return data[pos + header_size:pos + header_size + size]
    except (IndexError, struct.error, ValueError):
        return b""
    return b""


# --------------------------------------------------------------------------- #
# PE and metadata entry points
# --------------------------------------------------------------------------- #
def _rva_mapper(data: bytes, sections: list[tuple[int, int, int, int]]):
    def map_rva(rva: int) -> Optional[int]:
        for va, virtual_size, raw_size, raw_ptr in sections:
            span = max(virtual_size, raw_size)
            if va <= rva < va + span:
                offset = raw_ptr + rva - va
                if offset < len(data):
                    return offset
        # Some small synthetic/odd images use RVA == file offset.
        return rva if rva < len(data) else None
    return map_rva


def parse_dotnet(data: bytes, source: Optional[Path] = None) -> DotNetInfo:
    info = DotNetInfo(source=source or Path("<memory>"))
    if len(data) < 0x40 or data[:2] != b"MZ":
        info.error = "not a PE image (MZ missing)"
        return info
    try:
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\x00\x00":
            info.error = "not a PE image (PE signature missing)"
            return info
        machine, section_count = struct.unpack_from("<HH", data, pe + 4)
        optional_size = struct.unpack_from("<H", data, pe + 20)[0]
        optional = pe + 24
        magic = struct.unpack_from("<H", data, optional)[0]
        info.machine = machine
        info.pe32 = magic == 0x10B
        if magic not in (0x10B, 0x20B):
            info.error = f"unsupported PE optional header {magic:#x}"
            return info
        dir_base = optional + (96 if info.pe32 else 112)
        if dir_base + 15 * 8 > len(data):
            info.error = "truncated PE data directories"
            return info
        cli_rva, _cli_size = struct.unpack_from("<II", data, dir_base + 14 * 8)
        if not cli_rva:
            info.error = "native PE image (no CLI header)"
            return info
        section_table = optional + optional_size
        sections = []
        for i in range(section_count):
            off = section_table + i * 40
            virtual_size, va, raw_size, raw_ptr = struct.unpack_from(
                "<IIII", data, off + 8)
            sections.append((va, virtual_size, raw_size, raw_ptr))
        map_rva = _rva_mapper(data, sections)
        cli = map_rva(cli_rva)
        if cli is None:
            info.error = "CLI header RVA is outside the image"
            return info
        metadata_rva, metadata_size = struct.unpack_from("<II", data, cli + 8)
        metadata_off = map_rva(metadata_rva)
        if metadata_off is None:
            info.error = "metadata RVA is outside the image"
            return info
        metadata = Metadata(data[metadata_off:metadata_off + metadata_size])
        info.metadata = metadata
        info.metadata_version = metadata.version
        info.streams = metadata.streams
        assemblies = metadata.rows(32)
        if assemblies:
            a = assemblies[0]
            info.assembly_name = a.get("Name", "")
            info.assembly_version = ".".join(str(a.get(k, 0)) for k in
                ("MajorVersion", "MinorVersion", "BuildNumber", "RevisionNumber"))
        typedefs = metadata.rows(2)
        fields = metadata.rows(4)
        methods = metadata.rows(6)
        method_owners: dict[int, str] = {}
        for i, t in enumerate(typedefs):
            start = t.get("MethodList", 0)
            end = typedefs[i + 1].get("MethodList", len(methods) + 1) \
                if i + 1 < len(typedefs) else len(methods) + 1
            type_info = TypeInfo(t.get("Name", ""), t.get("Namespace", ""),
                                 metadata.coded_type(t.get("Extends", 0)))
            for method_index in range(start, end):
                if 1 <= method_index <= len(methods):
                    method_owners[method_index] = type_info.full_name
                    type_info.methods.append(methods[method_index - 1].get("Name", ""))
            fstart = t.get("FieldList", 0)
            fend = typedefs[i + 1].get("FieldList", len(fields) + 1) \
                if i + 1 < len(typedefs) else len(fields) + 1
            for field_index in range(fstart, fend):
                if 1 <= field_index <= len(fields):
                    type_info.fields.append(fields[field_index - 1].get("Name", ""))
            info.types.append(type_info)
        for index, m in enumerate(methods, 1):
            method = MethodInfo(m.get("Name", ""), method_owners.get(index, ""),
                                m.get("Signature", b""), m.get("RVA", 0))
            if method.rva:
                body = method_body(data, map_rva, method.rva, metadata)
                method.il = disassemble_il(body, metadata)
            info.methods.append(method)
        info.runtime_version = "CLI / .NET"
    except (IndexError, struct.error, MetadataError, ValueError) as exc:
        info.error = str(exc)
    return info


def parse_metadata(data: bytes, source: Optional[Path] = None) -> DotNetInfo:
    """Parse a standalone metadata root (useful for extracted #~ streams)."""
    info = DotNetInfo(source=source or Path("<memory>"))
    try:
        metadata = Metadata(data)
        info.metadata = metadata
        info.metadata_version = metadata.version
        info.streams = metadata.streams
        assemblies = metadata.rows(32)
        if assemblies:
            info.assembly_name = assemblies[0].get("Name", "")
        info.types = [TypeInfo(t.get("Name", ""), t.get("Namespace", ""),
                               metadata.coded_type(t.get("Extends", 0)))
                      for t in metadata.rows(2)]
        info.methods = [MethodInfo(m.get("Name", ""), signature=m.get("Signature", b""),
                                   rva=m.get("RVA", 0)) for m in metadata.rows(6)]
    except (MetadataError, IndexError, struct.error, ValueError) as exc:
        info.error = str(exc)
    return info


def metadata_report(info: DotNetInfo) -> str:
    out = [f"# .NET assembly: {info.source.name}",
           f"# assembly={info.assembly_name or '?'} version={info.assembly_version or '?'}",
           f"# metadata={info.metadata_version or '?'} streams={len(info.streams)}",
           f"# types={len(info.types)} methods={len(info.methods)}", ""]
    if info.error:
        out.append(f"# warning: {info.error}\n")
    for t in info.types:
        out.append(f"TYPE {t.full_name}" + (f" : {t.extends}" if t.extends else ""))
        for f in t.fields:
            out.append(f"  FIELD {f}")
        for m in t.methods:
            out.append(f"  METHOD {m}")
        out.append("")
    for m in info.methods:
        if not m.il:
            continue
        out.append(f"\n# {m.owner}::{m.name}  RVA=0x{m.rva:x}  "
                   f"signature={m.signature.hex()}")
        out.append(m.il)
    return "\n".join(out)


def sniff_dotnet(path) -> bool:
    """Cheap PE/CLI probe used by detection."""
    p = Path(path)
    try:
        with open(p, "rb") as f:
            head = f.read(4096)
        if len(head) < 0x40 or head[:2] != b"MZ":
            return False
        pe = struct.unpack_from("<I", head, 0x3C)[0]
        if pe + 24 > len(head) or head[pe:pe + 4] != b"PE\x00\x00":
            return False
        optional = pe + 24
        optional_size = struct.unpack_from("<H", head, pe + 20)[0]
        magic = struct.unpack_from("<H", head, optional)[0]
        dir_base = optional + (96 if magic == 0x10B else 112)
        if dir_base + 15 * 8 > len(head):
            return False
        cli_rva = struct.unpack_from("<I", head, dir_base + 14 * 8)[0]
        return bool(cli_rva)
    except (OSError, IndexError, struct.error):
        return False


def _write_one(path: Path, out: Path, progress: Optional[Progress]) -> ExtractionResult:
    res = ExtractionResult(engine="dotnet", out_dir=out)
    try:
        data = path.read_bytes()
    except OSError as exc:
        res.errors.append(f"{path}: {exc}")
        return res
    info = parse_dotnet(data, path)
    if not info.metadata:
        res.warnings.append(f"{path}: {info.error or 'no managed metadata'}")
        return res
    stem = info.assembly_name or path.stem
    assembly_dest, err = safe_write(out, "assemblies/" + stem + path.suffix, data)
    if err:
        res.errors.append(err)
    else:
        res.files_written += 1
        res.bytes_written += len(data)
        res.artifacts.append(assembly_dest)
    report = metadata_report(info)
    report_dest, err = safe_write(out, "reports/" + stem + ".il.txt", report.encode())
    if err:
        res.errors.append(err)
    else:
        res.files_written += 1
        res.bytes_written += len(report.encode())
        res.artifacts.append(report_dest)
    res.details = {
        "assembly": info.assembly_name,
        "version": info.assembly_version,
        "metadata_version": info.metadata_version,
        "types": len(info.types),
        "methods": len(info.methods),
        "il_methods": sum(bool(m.il) for m in info.methods),
        "error": info.error,
    }
    if info.error:
        res.warnings.append(info.error)
    progress.update(1, f"dotnet: {path.name}")
    return res


def extract_path(path, out_dir, progress: Optional[Progress] = None
                 ) -> list[ExtractionResult]:
    prog = progress or Progress()
    p = Path(path)
    out = Path(out_dir)
    if p.is_file():
        return [_write_one(p, out, prog)]
    files = sorted(q for q in p.rglob("*") if q.is_file() and
                   q.suffix.lower() in (".dll", ".exe") and q.stat().st_size < 512 << 20)
    results = []
    for f in files:
        if sniff_dotnet(f):
            results.append(_write_one(f, out / f.stem, prog))
    return results


def detect(path) -> list[Finding]:
    p = Path(path)
    files = [p] if p.is_file() else [q for q in p.rglob("*") if q.is_file()]
    candidates = [q for q in files if q.suffix.lower() in (".dll", ".exe")]
    managed = []
    for q in candidates[:500]:
        if sniff_dotnet(q):
            managed.append(q)
    findings = []
    if managed:
        findings.append(Finding(
            engine="dotnet", confidence=0.92,
            evidence=[str(q) for q in managed[:5]],
            notes=[f"{len(managed)} managed PE/CLI assembly(ies); metadata and "
                   f"CIL can be read directly. C# requires ILSpy/dnSpy."],
            recommend=["dotnet", "backend:ilspy"],
        ))
    return findings
