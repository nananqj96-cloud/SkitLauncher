"""Java recovery: .class parser, .jar walker and JVM bytecode disassembler.

Parses the class-file constant pool, fields, methods and attributes, and
disassembles the ``Code`` attribute of every method. ``.jar``/``.apk`` files are
treated as zip containers; ``.dex`` is detected and handed off to a backend.
"""
from __future__ import annotations

import struct
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Optional

from ..models import ExtractionResult, Finding
from ..utils import Progress, logical_rel_path, safe_write

JAVA_MAJOR = {
    45: "1.1", 46: "1.2", 47: "1.3", 48: "1.4", 49: "5", 50: "6", 51: "7",
    52: "8", 53: "9", 54: "10", 55: "11", 56: "12", 57: "13", 58: "14",
    59: "15", 60: "16", 61: "17", 62: "18", 63: "19", 64: "20", 65: "21",
    66: "22", 67: "23", 68: "24", 69: "25",
}

# opcode -> (name, fixed_length)  length 0 means variable
OPCODES: dict[int, tuple[str, int]] = {}


def _init_opcodes():
    names = {
        0x00: "nop", 0x01: "aconst_null", 0x02: "iconst_m1", 0x03: "iconst_0",
        0x04: "iconst_1", 0x05: "iconst_2", 0x06: "iconst_3", 0x07: "iconst_4",
        0x08: "iconst_5", 0x09: "lconst_0", 0x0a: "lconst_1", 0x0b: "fconst_0",
        0x0c: "fconst_1", 0x0d: "fconst_2", 0x0e: "dconst_0", 0x0f: "dconst_1",
        0x10: "bipush", 0x11: "sipush", 0x12: "ldc", 0x13: "ldc_w",
        0x14: "ldc2_w", 0x15: "iload", 0x16: "lload", 0x17: "fload",
        0x18: "dload", 0x19: "aload", 0x1a: "iload_0", 0x1b: "iload_1",
        0x1c: "iload_2", 0x1d: "iload_3", 0x1e: "lload_0", 0x1f: "lload_1",
        0x20: "lload_2", 0x21: "lload_3", 0x22: "fload_0", 0x23: "fload_1",
        0x24: "fload_2", 0x25: "fload_3", 0x26: "dload_0", 0x27: "dload_1",
        0x28: "dload_2", 0x29: "dload_3", 0x2a: "aload_0", 0x2b: "aload_1",
        0x2c: "aload_2", 0x2d: "aload_3", 0x2e: "iaload", 0x2f: "laload",
        0x30: "faload", 0x31: "daload", 0x32: "aaload", 0x33: "baload",
        0x34: "caload", 0x35: "saload", 0x36: "istore", 0x37: "lstore",
        0x38: "fstore", 0x39: "dstore", 0x3a: "astore", 0x3b: "istore_0",
        0x3c: "istore_1", 0x3d: "istore_2", 0x3e: "istore_3", 0x3f: "lstore_0",
        0x40: "lstore_1", 0x41: "lstore_2", 0x42: "lstore_3", 0x43: "fstore_0",
        0x44: "fstore_1", 0x45: "fstore_2", 0x46: "fstore_3", 0x47: "dstore_0",
        0x48: "dstore_1", 0x49: "dstore_2", 0x4a: "dstore_3", 0x4b: "astore_0",
        0x4c: "astore_1", 0x4d: "astore_2", 0x4e: "astore_3", 0x4f: "iastore",
        0x50: "lastore", 0x51: "fastore", 0x52: "dastore", 0x53: "aastore",
        0x54: "bastore", 0x55: "castore", 0x56: "sastore", 0x57: "pop",
        0x58: "pop2", 0x59: "dup", 0x5a: "dup_x1", 0x5b: "dup_x2",
        0x5c: "dup2", 0x5d: "dup2_x1", 0x5e: "dup2_x2", 0x5f: "swap",
        0x60: "iadd", 0x61: "ladd", 0x62: "fadd", 0x63: "dadd", 0x64: "isub",
        0x65: "lsub", 0x66: "fsub", 0x67: "dsub", 0x68: "imul", 0x69: "lmul",
        0x6a: "fmul", 0x6b: "dmul", 0x6c: "idiv", 0x6d: "ldiv", 0x6e: "fdiv",
        0x6f: "ddiv", 0x70: "irem", 0x71: "lrem", 0x72: "frem", 0x73: "drem",
        0x74: "ineg", 0x75: "lneg", 0x76: "fneg", 0x77: "dneg", 0x78: "ishl",
        0x79: "lshl", 0x7a: "ishr", 0x7b: "lshr", 0x7c: "iushr", 0x7d: "lushr",
        0x7e: "iand", 0x7f: "land", 0x80: "ior", 0x81: "lor", 0x82: "ixor",
        0x83: "lxor", 0x84: "iinc", 0x85: "i2l", 0x86: "i2f", 0x87: "i2d",
        0x88: "l2i", 0x89: "l2f", 0x8a: "l2d", 0x8b: "f2i", 0x8c: "f2l",
        0x8d: "f2d", 0x8e: "d2i", 0x8f: "d2l", 0x90: "d2f", 0x91: "i2b",
        0x92: "i2c", 0x93: "i2s", 0x94: "lcmp", 0x95: "fcmpl", 0x96: "fcmpg",
        0x97: "dcmpl", 0x98: "dcmpg", 0x99: "ifeq", 0x9a: "ifne", 0x9b: "iflt",
        0x9c: "ifge", 0x9d: "ifgt", 0x9e: "ifle", 0x9f: "if_icmpeq",
        0xa0: "if_icmpne", 0xa1: "if_icmplt", 0xa2: "if_icmpge", 0xa3: "if_icmpgt",
        0xa4: "if_icmple", 0xa5: "if_acmpeq", 0xa6: "if_acmpne", 0xa7: "goto",
        0xa8: "jsr", 0xa9: "ret", 0xaa: "tableswitch", 0xab: "lookupswitch",
        0xac: "ireturn", 0xad: "lreturn", 0xae: "freturn", 0xaf: "dreturn",
        0xb0: "areturn", 0xb1: "return", 0xb2: "getstatic", 0xb3: "putstatic",
        0xb4: "getfield", 0xb5: "putfield", 0xb6: "invokevirtual",
        0xb7: "invokespecial", 0xb8: "invokestatic", 0xb9: "invokeinterface",
        0xba: "invokedynamic", 0xbb: "new", 0xbc: "newarray", 0xbd: "anewarray",
        0xbe: "arraylength", 0xbf: "athrow", 0xc0: "checkcast", 0xc1: "instanceof",
        0xc2: "monitorenter", 0xc3: "monitorexit", 0xc4: "wide",
        0xc5: "multianewarray", 0xc6: "ifnull", 0xc7: "ifnonnull",
        0xc8: "goto_w", 0xc9: "jsr_w",
    }
    lengths = {
        0x10: 2, 0x11: 3, 0x12: 2, 0x13: 3, 0x14: 3,
        0x15: 2, 0x16: 2, 0x17: 2, 0x18: 2, 0x19: 2,
        0x36: 2, 0x37: 2, 0x38: 2, 0x39: 2, 0x3a: 2,
        0x84: 3, 0x99: 3, 0x9a: 3, 0x9b: 3, 0x9c: 3, 0x9d: 3, 0x9e: 3,
        0x9f: 3, 0xa0: 3, 0xa1: 3, 0xa2: 3, 0xa3: 3, 0xa4: 3, 0xa5: 3,
        0xa6: 3, 0xa7: 3, 0xa8: 3, 0xa9: 2, 0xaa: 0, 0xab: 0,
        0xb2: 3, 0xb3: 3, 0xb4: 3, 0xb5: 3, 0xb6: 3, 0xb7: 3, 0xb8: 3,
        0xb9: 5, 0xba: 5, 0xbb: 3, 0xbc: 2, 0xbd: 3, 0xc0: 3, 0xc1: 3,
        0xc4: 0, 0xc5: 4, 0xc6: 3, 0xc7: 3, 0xc8: 5, 0xc9: 5,
    }
    for op, nm in names.items():
        OPCODES[op] = (nm, lengths.get(op, 1))


_init_opcodes()


@dataclass
class Member:
    name: str
    descriptor: str
    access: int
    code: bytes = b""
    code_attributes: list = field(default_factory=list)


@dataclass
class ClassInfo:
    source: Path
    name: str
    super_name: str
    access: int
    major: int
    minor: int
    interfaces: list[str] = field(default_factory=list)
    fields: list[Member] = field(default_factory=list)
    methods: list[Member] = field(default_factory=list)
    constants: dict[int, object] = field(default_factory=dict)
    error: str = ""


def _utf(cp: dict, idx: int) -> str:
    v = cp.get(idx)
    return v if isinstance(v, str) else ""


def parse_class(data: bytes, source: Optional[Path] = None) -> ClassInfo:
    info = ClassInfo(source=source or Path("<memory>"), name="", super_name="",
                     access=0, major=0, minor=0)
    if data[:4] != b"\xca\xfe\xba\xbe":
        info.error = "not a class file"
        return info
    info.minor, info.major = struct.unpack_from(">HH", data, 4)
    count = struct.unpack_from(">H", data, 8)[0]
    cp: dict[int, object] = {}
    pos = 10
    i = 1
    try:
        while i < count:
            tag = data[pos]
            pos += 1
            if tag == 1:
                ln = struct.unpack_from(">H", data, pos)[0]
                pos += 2
                cp[i] = data[pos:pos + ln].decode("utf-8", "replace")
                pos += ln
            elif tag in (3, 4):
                cp[i] = struct.unpack_from(">I", data, pos)[0]
                pos += 4
            elif tag in (5, 6):
                cp[i] = struct.unpack_from(">Q", data, pos)[0]
                pos += 8
                i += 1
            elif tag in (7, 8, 16, 19, 20):
                cp[i] = struct.unpack_from(">H", data, pos)[0]
                pos += 2
            elif tag in (9, 10, 11, 12, 17, 18):
                cp[i] = struct.unpack_from(">HH", data, pos)
                pos += 4
            elif tag == 15:
                cp[i] = struct.unpack_from(">BH", data, pos)
                pos += 3
            else:
                info.error = f"unknown constant tag {tag} at {pos-1}"
                return info
            i += 1

        access, this_c, super_c = struct.unpack_from(">HHH", data, pos)
        pos += 6
        info.access = access
        this_name_idx = cp.get(this_c, 0)
        super_name_idx = cp.get(super_c, 0)
        info.name = _utf(cp, this_name_idx) if isinstance(this_name_idx, int) else ""
        info.super_name = (_utf(cp, super_name_idx)
                           if isinstance(super_name_idx, int) else "")
        ifc = struct.unpack_from(">H", data, pos)[0]
        pos += 2
        info.interfaces = []
        for k in range(ifc):
            idx = struct.unpack_from(">H", data, pos)[0]
            pos += 2
            name_idx = cp.get(idx, 0)
            info.interfaces.append(_utf(cp, name_idx)
                                   if isinstance(name_idx, int) else "")

        def read_members(cursor: int) -> tuple[list[Member], int]:
            n = struct.unpack_from(">H", data, cursor)[0]
            cursor += 2
            out = []
            for _ in range(n):
                acc, nidx, didx, acount = struct.unpack_from(">HHHH", data, cursor)
                cursor += 8
                m = Member(_utf(cp, nidx), _utf(cp, didx), acc)
                for _a in range(acount):
                    aname_idx, alen = struct.unpack_from(">HI", data, cursor)
                    cursor += 6
                    abody = data[cursor:cursor + alen]
                    cursor += alen
                    if _utf(cp, aname_idx) == "Code" and len(abody) >= 8:
                        clen = struct.unpack_from(">I", abody, 4)[0]
                        m.code = abody[8:8 + clen]
                out.append(m)
            return out, cursor

        info.fields, pos = read_members(pos)
        info.methods, pos = read_members(pos)
        info.constants = cp
    except (struct.error, IndexError) as exc:
        info.error = f"truncated class file: {exc}"
    return info


def disassemble(code: bytes) -> str:
    out = []
    i = 0
    n = len(code)
    while i < n:
        op = code[i]
        name, ln = OPCODES.get(op, (f"op_{op:02x}", 1))
        if ln == 0:
            if op == 0xaa:  # tableswitch
                pad = (4 - ((i + 1) % 4)) % 4
                base = i + 1 + pad
                if base + 12 > n:
                    break
                default, low, high = struct.unpack_from(">iii", code, base)
                ln = 1 + pad + 12 + 4 * (high - low + 1)
                operands = f"default={default} low={low} high={high}"
            elif op == 0xab:  # lookupswitch
                pad = (4 - ((i + 1) % 4)) % 4
                base = i + 1 + pad
                if base + 8 > n:
                    break
                default, npairs = struct.unpack_from(">ii", code, base)
                ln = 1 + pad + 8 + 8 * npairs
                operands = f"default={default} npairs={npairs}"
            elif op == 0xc4:  # wide
                if i + 1 >= n:
                    break
                wop = code[i + 1]
                if wop == 0x84:
                    ln = 6
                else:
                    ln = 4
                operands = f"wide {OPCODES.get(wop, ('?', 1))[0]}"
            else:
                ln = 1
                operands = "?"
        elif ln == 1:
            operands = ""
        else:
            raw = code[i + 1:i + ln]
            if op in (0x12,):  # ldc
                operands = f"#{raw[0]}" if raw else ""
            elif op in (0x13, 0x14, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8,
                       0xbb, 0xbd, 0xc0, 0xc1):
                operands = f"#{int.from_bytes(raw, 'big')}" if raw else ""
            elif op in (0xb9, 0xba):
                operands = f"#{int.from_bytes(raw[:2], 'big')}" if len(raw) >= 2 else ""
            elif op in (0x99, 0x9a, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f, 0xa0, 0xa1,
                       0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xc6, 0xc7):
                operands = f"->{i + int.from_bytes(raw, 'big', signed=True)}" if raw else ""
            elif op == 0x84:
                operands = f"->{i + int.from_bytes(raw, 'big', signed=True)}" if raw else ""
            elif op == 0xc5:
                operands = f"#{int.from_bytes(raw[:2], 'big')}" if len(raw) >= 2 else ""
            elif op == 0xc8 or op == 0xc9:
                operands = f"->{i + int.from_bytes(raw, 'big', signed=True)}" if raw else ""
            elif op in (0x10, 0x15, 0x16, 0x17, 0x18, 0x19, 0x36, 0x37, 0x38,
                       0x39, 0x3a, 0xbc, 0xa9):
                operands = raw.hex() if raw else ""
            else:
                operands = raw.hex() if raw else ""
        out.append(f"  {i:6d}: {name:<16} {operands}")
        i += max(ln, 1)
    return "\n".join(out)


def class_report(info: ClassInfo) -> str:
    out = [f"# Java class: {info.name or '?'}",
           f"# super: {info.super_name}  access={info.access:#06x}"
           f"  version={info.major}.{info.minor}"
           f" (Java {JAVA_MAJOR.get(info.major, '?')})"]
    if info.interfaces:
        out.append(f"# implements: {', '.join(info.interfaces)}")
    out.append(f"# fields: {len(info.fields)}  methods: {len(info.methods)}")
    if info.error:
        out.append(f"# ERROR: {info.error}")
    for f in info.fields:
        out.append(f"  field {f.name} : {f.descriptor}")
    for m in info.methods:
        out.append(f"\n  method {m.name} : {m.descriptor}")
        if m.code:
            out.append("  code:")
            out.append(disassemble(m.code))
        else:
            out.append("  (no code attribute)")
    return "\n".join(out) + "\n"


def _extract_archive(path: Path, out: Path, progress: Progress) -> ExtractionResult:
    res = ExtractionResult(engine="java-archive", out_dir=out)
    try:
        with zipfile.ZipFile(path) as zf:
            for name in zf.namelist():
                if name.endswith("/"):
                    continue
                data = zf.read(name)
                dest, err = safe_write(out, "jar/" + name, data)
                if err:
                    res.errors.append(err)
                    continue
                res.files_written += 1
                res.bytes_written += len(data)
                if name.endswith(".class"):
                    ci = parse_class(data, path)
                    rep = out / "classes" / (name[:-6] + ".txt")
                    rep.parent.mkdir(parents=True, exist_ok=True)
                    rep.write_text(class_report(ci), encoding="utf-8")
                    res.artifacts.append(rep)
                progress.update(1, f"jar: {name}")
            res.details = {"container": path.suffix.lstrip("."),
                           "entries": res.files_written}
    except (zipfile.BadZipFile, OSError, RuntimeError) as exc:
        res.errors.append(f"{path}: {exc}")
    return res


def extract_path(path, out_dir, progress: Optional[Progress] = None
                 ) -> list[ExtractionResult]:
    prog = progress or Progress()
    p = Path(path)
    out = Path(out_dir)
    results: list[ExtractionResult] = []
    archive_exts = {".jar", ".apk", ".aar", ".war"}

    if p.is_file():
        if p.suffix.lower() in archive_exts:
            return [_extract_archive(p, out, prog)]
        files = [p]
        archives = []
    else:
        # Snapshot both lists before writing any output.
        all_files = [q for q in p.rglob("*") if q.is_file()]
        archives = sorted(q for q in all_files
                          if q.suffix.lower() in archive_exts)
        files = sorted(q for q in all_files if q.suffix == ".class")
    for idx, archive in enumerate(archives):
        results.append(_extract_archive(archive, out / f"archive{idx:04d}", prog))

    for idx, f in enumerate(files):
        try:
            data = f.read_bytes()
        except OSError as exc:
            r = ExtractionResult(engine="java")
            r.errors.append(f"{f}: {exc}")
            results.append(r)
            continue
        ci = parse_class(data, f)
        sub = out / f"class{idx:04d}"
        sub.mkdir(parents=True, exist_ok=True)
        rep = class_report(ci)
        (sub / (f.stem + ".txt")).write_text(rep, encoding="utf-8")
        r = ExtractionResult(engine="java", out_dir=sub,
                             artifacts=[sub / (f.stem + ".txt")])
        r.files_written = 1
        r.bytes_written = len(rep)
        r.details = {"class": ci.name, "super": ci.super_name,
                     "java_version": JAVA_MAJOR.get(ci.major, "?"),
                     "methods": len(ci.methods), "fields": len(ci.fields)}
        if ci.error:
            r.warnings.append(ci.error)
        results.append(r)
        prog.update(1, f"java: {f.name}")
    return results


def detect(path) -> list[Finding]:
    p = Path(path)
    files = [p] if p.is_file() else [q for q in p.rglob("*") if q.is_file()]
    classes = [q for q in files if q.suffix == ".class"]
    jars = [q for q in files if q.suffix.lower() in (".jar", ".apk", ".aar", ".war")]
    dex = [q for q in files if q.suffix.lower() == ".dex"]
    findings = []
    if classes:
        versions = set()
        for q in classes[:200]:
            try:
                with open(q, "rb") as fh:
                    head = fh.read(8)
                if head[:4] == b"\xca\xfe\xba\xbe":
                    versions.add(JAVA_MAJOR.get(struct.unpack_from(">H", head, 6)[0], "?"))
            except OSError:
                continue
        findings.append(Finding(
            engine="java", confidence=0.93, version=", ".join(sorted(versions)),
            evidence=[str(q) for q in classes[:5]],
            notes=[f"{len(classes)} .class file(s) - full parser available."],
            recommend=["java"],
        ))
    if jars:
        findings.append(Finding(
            engine="java-archive", confidence=0.9,
            evidence=[str(q) for q in jars[:5]],
            notes=[f"{len(jars)} Java archive(s)."],
            recommend=["java"],
        ))
    if dex:
        findings.append(Finding(
            engine="android-dex", confidence=0.85,
            evidence=[str(q) for q in dex[:5]],
            notes=[f"{len(dex)} Dalvik .dex file(s) - use jadx backend for a "
                   f"full decompile."],
            recommend=["backend:jadx"],
        ))
    return findings
