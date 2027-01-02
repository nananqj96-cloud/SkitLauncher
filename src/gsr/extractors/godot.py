"""Godot Engine recovery: native .pck reader (formats 1-4) + project detection.

Implements the on-disk layout from Godot's ``core/io/file_access_pack.cpp`` and
``core/io/pck_packer.cpp``:

    header : "GDPC" | version | major | minor | patch
             v1: 16 x reserved u32
             v2: flags u32 | file_base u64 | 16 x reserved u32
             v3: flags u32 | file_base u64 | dir_offset u64 | 16 x reserved u32
             v4: v3 + 32-byte directory salt when sparse+encrypted
    directory (at dir_offset, or directly after the header for v1/v2):
             file_count u32
             per file: path_len u32 (path padded to 4) | path | offset u64
                       | size u64 | md5 16 bytes | flags u32 (v2+)
    data:   file_base + offset

Packs may be standalone ``.pck`` files or appended to an executable with a
12-byte EOF trailer (u64 pack_size + "GDPC").
"""
from __future__ import annotations

import os
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterator, Optional

from ..models import ExtractionResult, Finding
from ..utils import (Reader, Progress, hash_file, logical_rel_path, md5_bytes,
                     safe_write, sha256_file)

MAGIC = b"GDPC"
PACK_DIR_ENCRYPTED = 1 << 0
PACK_REL_FILEBASE = 1 << 1
PACK_SPARSE_BUNDLE = 1 << 2

FILE_ENCRYPTED = 1 << 0
FILE_REMOVAL = 1 << 1
FILE_DELTA = 1 << 2

MAX_ENTRIES = 2_000_000
MAX_PATH = 8192
SCAN_LIMIT = 512 << 20   # bound embedded-pack scanning

SCRIPT_EXTS = {
    ".gd": "GDScript (text)",
    ".gdc": "GDScript (compiled bytecode)",
    ".gdshader": "Godot shader (text)",
    ".gdshaderinc": "Godot shader include",
    ".tscn": "Godot scene (text)",
    ".tres": "Godot resource (text)",
    ".scn": "Godot scene (binary)",
    ".res": "Godot resource (binary)",
    ".godot": "Godot project file",
    ".import": "Godot import metadata",
}


@dataclass
class PckEntry:
    path: str
    offset: int
    size: int
    md5: str
    flags: int = 0

    @property
    def encrypted(self) -> bool:
        return bool(self.flags & FILE_ENCRYPTED)

    @property
    def removal(self) -> bool:
        return bool(self.flags & FILE_REMOVAL)

    @property
    def delta(self) -> bool:
        return bool(self.flags & FILE_DELTA)


@dataclass
class PckInfo:
    source: Path
    start: int
    size: int
    version: int
    engine_version: str
    flags: int
    file_base: int
    dir_offset: int
    entries: list[PckEntry] = field(default_factory=list)
    directory_encrypted: bool = False
    sparse: bool = False
    embedded: bool = False
    truncated: bool = False
    error: str = ""

    @property
    def file_count(self) -> int:
        return len(self.entries)


# --------------------------------------------------------------------------- #
# discovery
# --------------------------------------------------------------------------- #
def _read_trailer_start(data: bytes) -> Optional[int]:
    """Return the start offset of an embedded pack via the 12-byte EOF trailer."""
    if len(data) < 16:
        return None
    if data[-4:] != MAGIC:
        return None
    size = struct.unpack_from("<Q", data, len(data) - 12)[0]
    if size <= 0 or size > len(data) - 12:
        return None
    start = len(data) - 12 - size
    if data[start:start + 4] == MAGIC:
        return start
    return None


def pck_starts_in_bytes(data: bytes) -> list[tuple[int, int]]:
    """Find (start, size) of packs at the head or in the EOF trailer."""
    out: list[tuple[int, int]] = []
    if data[:4] == MAGIC:
        out.append((0, len(data)))
    t = _read_trailer_start(data)
    if t is not None and (not out or out[0][0] != t):
        out.append((t, len(data) - 12 - t))
    return out


def _scan_for_magic(data: bytes, limit: int = SCAN_LIMIT) -> list[int]:
    """Bounded scan for a GDPC header (handles unusual carriers)."""
    hits: list[int] = []
    if len(data) < 104:
        return hits
    for i in range(0, min(len(data) - 4, limit)):
        if data[i:i + 4] == MAGIC:
            hits.append(i)
            if len(hits) >= 8:
                break
    return hits


def iter_pack_candidates(path: os.PathLike | str,
                         progress: Optional[Progress] = None
                         ) -> Iterator[tuple[Path, int, int]]:
    """Yield (file, start, size) for every pack found under *path*."""
    p = Path(path)
    if p.is_file():
        candidates = [p]
    else:
        candidates = sorted(
            q for q in p.rglob("*")
            if q.is_file() and (q.suffix.lower() == ".pck" or q.stat().st_size < SCAN_LIMIT)
        )
    for q in candidates:
        try:
            if q.stat().st_size < 8:
                continue
            if q.suffix.lower() == ".pck":
                data = q.read_bytes()
                found = pck_starts_in_bytes(data)
                if not found:
                    found = [(i, len(data) - i) for i in _scan_for_magic(data)]
                for start, size in found:
                    yield q, start, size
                if progress:
                    progress.log(f"godot: scanned {q}")
            else:
                # Only probe executable-ish files for an embedded pack.
                if q.suffix.lower() not in {"", ".exe", ".bin", ".x86", ".x86_64",
                                            ".arm", ".arm64", ".so", ".dll", ".dylib",
                                            ".app", ".elf"}:
                    continue
                if q.stat().st_size > SCAN_LIMIT:
                    continue
                data = q.read_bytes()
                t = _read_trailer_start(data)
                if t is not None:
                    yield q, t, len(data) - 12 - t
                elif data[:4] == MAGIC:
                    yield q, 0, len(data)
        except OSError:
            continue


# --------------------------------------------------------------------------- #
# parsing
# --------------------------------------------------------------------------- #
def _try_directory(data: bytes, off: int, file_base: int,
                   version: int) -> Optional[list[PckEntry]]:
    if off < 0 or off + 4 > len(data):
        return None
    try:
        r = Reader(data, off)
        count = r.u32()
        if count > MAX_ENTRIES:
            return None
        entries: list[PckEntry] = []
        for _ in range(count):
            sl = r.u32()
            if sl == 0 or sl > MAX_PATH:
                return None
            raw = r.take(sl)
            path = raw.rstrip(b"\x00").decode("utf-8", "replace")
            ofs = r.u64()
            size = r.u64()
            md5 = r.take(16)
            flags = r.u32() if version >= 2 else 0
            entries.append(PckEntry(path, ofs, size, md5.hex(), flags))
        # sanity: every non-removal member must fit inside the file
        for e in entries:
            if e.removal:
                continue
            end = file_base + e.offset + e.size
            if e.offset > len(data) or end > len(data) or end < file_base:
                return None
        return entries
    except (EOFError, IndexError, ValueError):
        return None


def parse_pck(data: bytes, start: int = 0, size: Optional[int] = None,
              source: Optional[Path] = None) -> PckInfo:
    """Parse a pack from *data* starting at *start*."""
    src = source or Path("<memory>")
    info = PckInfo(source=src, start=start, size=size or (len(data) - start),
                   version=0, engine_version="", flags=0, file_base=start,
                   dir_offset=0)
    if start + 20 > len(data) or data[start:start + 4] != MAGIC:
        info.error = "missing GDPC magic"
        info.truncated = True
        return info

    r = Reader(data, start)
    r.take(4)
    version = r.u32()
    major, minor, patch = r.u32(), r.u32(), r.u32()
    info.version = version
    info.engine_version = f"{major}.{minor}.{patch}"

    if version == 1:
        r.skip(64)
        info.flags = 0
        info.file_base = start
        candidates = [r.pos]
    elif version == 2:
        info.flags = r.u32()
        info.file_base = r.u64()
        info.sparse = bool(info.flags & PACK_SPARSE_BUNDLE)
        info.directory_encrypted = bool(info.flags & PACK_DIR_ENCRYPTED)
        if info.flags & PACK_REL_FILEBASE:
            info.file_base += start
        # v2 header is 96 bytes (reserved 64) but some writers emit 104.
        candidates = [start + 96, start + 104]
        r.skip(64)
        candidates.append(r.pos)
    elif version in (3, 4):
        info.flags = r.u32()
        info.file_base = r.u64()
        dir_offset = r.u64()
        info.sparse = bool(info.flags & PACK_SPARSE_BUNDLE)
        info.directory_encrypted = bool(info.flags & PACK_DIR_ENCRYPTED)
        if version == 4 and info.sparse and info.directory_encrypted:
            r.take(32)  # directory salt
        r.skip(64)
        info.file_base += start          # v3/v4 always relative to pack start
        info.dir_offset = start + dir_offset
        candidates = [info.dir_offset]
    else:
        info.error = f"unsupported pack format version {version}"
        return info

    entries = None
    used = None
    for off in candidates:
        entries = _try_directory(data, off, info.file_base, version)
        if entries is not None:
            used = off
            break
    if entries is None:
        info.error = (f"could not parse directory (encrypted directory: "
                      f"{info.directory_encrypted})")
        info.truncated = True
        return info
    info.dir_offset = used or 0
    info.entries = entries
    info.embedded = start != 0
    return info


# --------------------------------------------------------------------------- #
# extraction
# --------------------------------------------------------------------------- #
def extract_pack(info: PckInfo, data: bytes, out_dir: os.PathLike | str,
                 progress: Optional[Progress] = None) -> ExtractionResult:
    """Write every readable member of *info* to *out_dir*."""
    prog = progress or Progress()
    res = ExtractionResult(engine="godot", out_dir=Path(out_dir))
    root = Path(out_dir)
    root.mkdir(parents=True, exist_ok=True)

    seen: dict[str, int] = {}
    encrypted = removal = delta = md5_bad = 0
    scripts: dict[str, list[str]] = {}

    for e in info.entries:
        path = e.path
        if path.startswith("res://"):
            path = path[len("res://"):]
        elif path.startswith("res:/"):
            path = path[len("res:/"):]
        rel = logical_rel_path(path)
        if rel is None:
            res.files_skipped += 1
            continue
        ext = Path(rel).suffix.lower()
        if ext in SCRIPT_EXTS:
            scripts.setdefault(SCRIPT_EXTS[ext], []).append(rel)

        if e.removal:
            removal += 1
            res.files_skipped += 1
            continue
        if e.encrypted:
            encrypted += 1
            res.warnings.append(f"encrypted member skipped: {rel}")
            res.files_skipped += 1
            continue
        if e.delta:
            delta += 1

        try:
            chunk = data[info.file_base + e.offset:
                         info.file_base + e.offset + e.size]
        except IndexError:
            res.errors.append(f"out of range: {rel}")
            continue
        if len(chunk) != e.size:
            res.errors.append(f"short read: {rel}")
            continue

        if e.md5 and e.md5 != "0" * 32 and md5_bytes(chunk) != e.md5:
            md5_bad += 1
            res.warnings.append(f"md5 mismatch: {rel}")

        # de-duplicate colliding logical paths
        if rel in seen:
            seen[rel] += 1
            p = Path(rel)
            rel = str(p.with_name(f"{p.stem}__dup{seen[rel]}{p.suffix}"))
        else:
            seen[rel] = 0

        dest, err = safe_write(root, rel, chunk)
        if err:
            res.errors.append(err)
        else:
            res.files_written += 1
            res.bytes_written += len(chunk)
            prog.update(1, f"godot: {rel}")

    res.details = {
        "pack_version": info.version,
        "engine_version": info.engine_version,
        "flags": info.flags,
        "embedded": info.embedded,
        "pack_start": info.start,
        "pack_size": info.size,
        "file_count": info.file_count,
        "extracted": res.files_written,
        "encrypted_members": encrypted,
        "removal_records": removal,
        "delta_members": delta,
        "md5_mismatches": md5_bad,
        "directory_encrypted": info.directory_encrypted,
        "sparse": info.sparse,
        "scripts": {k: sorted(v) for k, v in sorted(scripts.items())},
    }
    if info.error:
        res.errors.append(info.error)
    return res


def extract_path(path: os.PathLike | str, out_dir: os.PathLike | str,
                 progress: Optional[Progress] = None) -> list[ExtractionResult]:
    """Find and extract every Godot pack under *path*."""
    prog = progress or Progress()
    results: list[ExtractionResult] = []
    out = Path(out_dir)
    for idx, (file, start, size) in enumerate(iter_pack_candidates(path, prog)):
        try:
            data = file.read_bytes()
        except OSError as exc:
            r = ExtractionResult(engine="godot")
            r.errors.append(f"{file}: {exc}")
            results.append(r)
            continue
        info = parse_pck(data, start, size, source=file)
        if info.error:
            r = ExtractionResult(engine="godot")
            r.warnings.append(f"{file}: {info.error}")
            r.details = {"pack_version": info.version,
                         "engine_version": info.engine_version,
                         "embedded": info.embedded, "pack_start": start}
            results.append(r)
            continue
        sub = out / f"pack{idx:02d}" if idx else out / "pack"
        results.append(extract_pack(info, data, sub, prog))
    return results


# --------------------------------------------------------------------------- #
# detection
# --------------------------------------------------------------------------- #
def detect(path: os.PathLike | str) -> list[Finding]:
    findings: list[Finding] = []
    p = Path(path)

    project_files: list[str] = []
    if p.is_dir():
        for name in ("project.godot", "project.binary", "_godot/project.godot"):
            for q in p.rglob(name):
                project_files.append(str(q.relative_to(p)))
                break

    packs: list[tuple[Path, int, int]] = []
    try:
        packs = list(iter_pack_candidates(path))
    except OSError:
        pass

    if packs:
        versions = set()
        embedded = False
        for file, start, size in packs:
            try:
                with open(file, "rb") as f:
                    f.seek(start)
                    head = f.read(20)
                if len(head) >= 20 and head[:4] == MAGIC:
                    ver, maj, mi, pat = struct.unpack_from("<IIII", head, 4)
                    versions.add(f"{maj}.{mi}.{pat}")
                if start != 0:
                    embedded = True
            except OSError:
                continue
        ev = [f"{file}" for file, _, _ in packs[:5]]
        findings.append(Finding(
            engine="godot",
            confidence=0.97,
            version=", ".join(sorted(versions)),
            evidence=ev + [f"{len(packs)} pack(s)"],
            notes=["Godot package detected; native .pck reader available."],
            recommend=["godot"],
        ))
    if project_files:
        findings.append(Finding(
            engine="godot",
            confidence=0.9,
            evidence=project_files,
            notes=["Godot project file present (project data may be readable)."],
            recommend=["godot"],
        ))
    return findings
