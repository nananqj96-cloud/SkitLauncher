from __future__ import annotations

import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src"))

from gsr.extractors import java  # noqa: E402


class CP:
    def __init__(self):
        self.items = []      # list of bytes (tag-prefixed)
        self.index = {}

    def add(self, key, raw):
        if key in self.index:
            return self.index[key]
        self.items.append(raw)
        idx = len(self.items)
        self.index[key] = idx
        return idx

    def utf8(self, s):
        b = s.encode("utf-8")
        return self.add(("u", s), b"\x01" + struct.pack(">H", len(b)) + b)

    def klass(self, name):
        ni = self.utf8(name)
        return self.add(("c", name), b"\x07" + struct.pack(">H", ni))

    def nat(self, name, desc):
        a = self.utf8(name)
        b = self.utf8(desc)
        return self.add(("n", name, desc), b"\x0c" + struct.pack(">HH", a, b))

    def methodref(self, cls, name, desc):
        ci = self.klass(cls)
        ni = self.nat(name, desc)
        return self.add(("m", cls, name, desc),
                        b"\x0a" + struct.pack(">HH", ci, ni))

    def fieldref(self, cls, name, desc):
        ci = self.klass(cls)
        ni = self.nat(name, desc)
        return self.add(("f", cls, name, desc),
                        b"\x09" + struct.pack(">HH", ci, ni))

    def string(self, s):
        ni = self.utf8(s)
        return self.add(("s", s), b"\x08" + struct.pack(">H", ni))

    def integer(self, v):
        return self.add(("i", v), b"\x03" + struct.pack(">I", v & 0xFFFFFFFF))

    def render(self):
        out = bytearray()
        for it in self.items:
            out += it
        return bytes(out), len(self.items) + 1   # +1 for the phantom slot


def build_class(name="Hello", super_name="java/lang/Object", major=52,
                fields=(), methods=()):
    """methods: list of (name, descriptor, code_bytes, max_stack, max_locals)"""
    cp = CP()
    this_idx = cp.klass(name)
    super_idx = cp.klass(super_name)
    out = bytearray()
    out += struct.pack(">HHH", 0x0021, this_idx, super_idx)  # ACC_PUBLIC|SUPER
    out += struct.pack(">H", 0)                               # interfaces
    # fields
    out += struct.pack(">H", len(fields))
    for fname, fdesc in fields:
        out += struct.pack(">HHHH", 0x0009, cp.utf8(fname), cp.utf8(fdesc), 0)
    # methods
    out += struct.pack(">H", len(methods))
    for mname, mdesc, code, ms, ml in methods:
        # Code attribute
        code_attr = struct.pack(">HHI", ms, ml, len(code)) + code
        code_attr += struct.pack(">H", 0)   # exception table
        code_attr += struct.pack(">H", 0)   # attributes
        attr_name = cp.utf8("Code")
        out += struct.pack(">HHHH", 0x0001, cp.utf8(mname), cp.utf8(mdesc), 1)
        out += struct.pack(">HI", attr_name, len(code_attr)) + code_attr
    out += struct.pack(">H", 0)             # class attributes
    pool, count = cp.render()
    return (b"\xca\xfe\xba\xbe" + struct.pack(">HH", 0, major) +
            struct.pack(">H", count) + pool + bytes(out))


class TestJava(unittest.TestCase):
    def test_parse_and_disassemble(self):
        # int add(int a, int b) { return a + b; }  -> iload_1 iload_2 iadd ireturn
        code = bytes([0x1b, 0x1c, 0x60, 0xac])
        blob = build_class(methods=[("add", "(II)I", code, 2, 3)])
        info = java.parse_class(blob)
        self.assertEqual(info.error, "", info.error)
        self.assertEqual(info.name, "Hello")
        self.assertEqual(info.super_name, "java/lang/Object")
        self.assertEqual(len(info.methods), 1)
        m = info.methods[0]
        self.assertEqual(m.name, "add")
        self.assertEqual(m.descriptor, "(II)I")
        self.assertEqual(m.code, code)
        report = java.class_report(info)
        self.assertIn("iload_1", report)
        self.assertIn("iadd", report)
        self.assertIn("ireturn", report)

    def test_disassemble_branches(self):
        # ifeq -> +8 ; nop
        code = bytes([0x99, 0x00, 0x08, 0x00])
        text = java.disassemble(code)
        self.assertIn("ifeq", text)
        self.assertIn("->8", text)

    def test_jar(self):
        blob = build_class(methods=[("f", "()V", bytes([0xb1]), 1, 1)])
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            jar = d / "app.jar"
            with zipfile.ZipFile(jar, "w") as zf:
                zf.writestr("Hello.class", blob)
                zf.writestr("META-INF/MANIFEST.MF", "Manifest-Version: 1.0\n")
            res = java.extract_path(jar, d / "out")
            self.assertEqual(res[0].errors, [])
            self.assertEqual(res[0].details["entries"], 2)
            self.assertTrue((d / "out" / "classes" / "Hello.txt").exists())

    def test_nested_jar(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            with zipfile.ZipFile(d / "app.jar", "w") as zf:
                zf.writestr("A.class", build_class())
            results = java.extract_path(d, d / "out")
            self.assertEqual(len(results), 1)
            self.assertEqual(results[0].engine, "java-archive")
            self.assertTrue((d / "out" / "archive0000" / "jar" / "A.class").exists())

    def test_detect(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "A.class").write_bytes(build_class())
            findings = java.detect(d)
            self.assertTrue(any(f.engine == "java" for f in findings))

    def test_detect_dex(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            (d / "classes.dex").write_bytes(b"dex\n035\x00" + b"\x00" * 20)
            findings = java.detect(d)
            self.assertTrue(any(f.engine == "android-dex" for f in findings))


if __name__ == "__main__":
    unittest.main(verbosity=2)
