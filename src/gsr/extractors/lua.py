"""Lua recovery: bytecode header identification and script collection.

Parses the Lua 5.1-5.4 and LuaJIT bytecode header (signature, version, format,
endianness and type sizes) so the interpreter variant is known, then hands the
body to an external decompiler backend (unluac / luadec) when available.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

from ..models import ExtractionResult, Finding
from ..utils import Progress, safe_write

LUA_SIGNATURE = b"\x1bLua"

VERSIONS = {
    0x51: "5.1", 0x52: "5.2", 0x53: "5.3", 0x54: "5.4",
}


@dataclass
class LuaHeader:
    source: Path
    version: str
    jit: bool
    format: int
    big_endian: bool
    sizeof_int: int
    sizeof_size_t: int
    sizeof_instruction: int
    sizeof_number: int
    integral: bool
    error: str = ""


def parse_lua_header(data: bytes, source: Optional[Path] = None) -> Optional[LuaHeader]:
    if len(data) < 12 or data[:4] != LUA_SIGNATURE:
        return None
    ver = data[4]
    if ver == 0x4A:   # 'J' - LuaJIT marker in some builds
        return LuaHeader(source or Path("<memory>"), "LuaJIT", True, data[5],
                         bool(data[6]), data[7], data[8], data[9], data[10],
                         bool(data[11]))
    if ver not in VERSIONS:
        return None
    try:
        fmt = data[5]
        endian = bool(data[6])
        i = data[7]
        st = data[8]
        instr = data[9]
        num = data[10]
        integral = bool(data[11])
    except IndexError:
        return None
    jit = (ver == 0x51 and fmt != 0)
    return LuaHeader(source or Path("<memory>"), VERSIONS[ver], jit, fmt,
                     endian, i, st, instr, num, integral)


def describe_header(h: LuaHeader) -> str:
    return (f"# Lua bytecode: {h.source.name}\n"
            f"# engine={h.version}{' (LuaJIT)' if h.jit else ''} "
            f"format={h.format} endian={'big' if h.big_endian else 'little'}\n"
            f"# sizeof(int)={h.sizeof_int} sizeof(size_t)={h.sizeof_size_t} "
            f"sizeof(Instruction)={h.sizeof_instruction} "
            f"sizeof(lua_Number)={h.sizeof_number} integral={h.integral}\n")


def extract_path(path, out_dir, progress: Optional[Progress] = None
                 ) -> list[ExtractionResult]:
    prog = progress or Progress()
    p = Path(path)
    out = Path(out_dir)
    results: list[ExtractionResult] = []
    files = [p] if p.is_file() else sorted(
        q for q in p.rglob("*") if q.is_file() and q.suffix in (".luac", ".lua", ".lub"))
    bytecodes = 0
    sources = 0
    for f in files:
        try:
            data = f.read_bytes()
        except OSError:
            continue
        if f.suffix == ".lua":
            dest, err = safe_write(out, "lua/" + f.name, data)
            if err:
                continue
            sources += 1
            continue
        h = parse_lua_header(data, f)
        if h is None:
            continue
        dest, err = safe_write(out, "luac/" + (f.stem + ".luac"), data)
        if err:
            continue
        (out / "luac" / (f.stem + ".txt")).write_text(describe_header(h),
                                                     encoding="utf-8")
        bytecodes += 1
        prog.update(1, f"lua: {f.name}")
    res = ExtractionResult(engine="lua", out_dir=out)
    res.files_written = bytecodes + sources
    res.details = {"bytecode_files": bytecodes, "source_files": sources,
                   "backend_hint": "unluac/luadec for full decompilation"}
    if bytecodes:
        res.warnings.append(
            "Lua bytecode headers identified. A full decompiler (unluac / "
            "luadec) is required to recover readable source; install it with "
            "`gsr backends install unluac`.")
    results.append(res)
    return results


def detect(path) -> list[Finding]:
    p = Path(path)
    files = [p] if p.is_file() else [q for q in p.rglob("*") if q.is_file()]
    lua_src = [q for q in files if q.suffix == ".lua"]
    bytecode = []
    jit = False
    vers = set()
    for q in files:
        if q.suffix not in (".luac", ".lub") and q.stat().st_size > 64 << 20:
            continue
        try:
            with open(q, "rb") as fh:
                head = fh.read(12)
        except OSError:
            continue
        h = parse_lua_header(head, q)
        if h:
            bytecode.append(q)
            vers.add(h.version)
            jit = jit or h.jit
    findings = []
    if lua_src:
        findings.append(Finding(
            engine="lua-source", confidence=0.9,
            evidence=[str(q) for q in lua_src[:5]],
            notes=[f"{len(lua_src)} Lua source file(s) - readable directly."],
            recommend=["source"],
        ))
    if bytecode:
        findings.append(Finding(
            engine="lua", confidence=0.88, version=", ".join(sorted(vers)),
            evidence=[str(q) for q in bytecode[:5]],
            notes=[f"{len(bytecode)} Lua bytecode file(s)"
                   + (" (LuaJIT)" if jit else "") + "."],
            recommend=["lua", "backend:unluac"],
        ))
    return findings
