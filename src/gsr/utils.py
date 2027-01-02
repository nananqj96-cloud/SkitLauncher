"""Shared helpers: binary readers, hashing, safe path handling, file walking."""
from __future__ import annotations

import hashlib
import os
import re
from pathlib import Path
from typing import Iterable, Iterator, Optional

CHUNK = 1 << 20


# --------------------------------------------------------------------------- #
# hashing
# --------------------------------------------------------------------------- #
def md5_bytes(data: bytes) -> str:
    return hashlib.md5(data).hexdigest()


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def hash_file(path: os.PathLike | str, algo: str = "sha256",
              chunk: int = CHUNK) -> str:
    h = hashlib.new(algo)
    with open(path, "rb") as f:
        while True:
            b = f.read(chunk)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def md5_file(path: os.PathLike | str) -> str:
    return hash_file(path, "md5")


def sha256_file(path: os.PathLike | str) -> str:
    return hash_file(path, "sha256")


# --------------------------------------------------------------------------- #
# formatting
# --------------------------------------------------------------------------- #
def human_size(n: int) -> str:
    if n is None:
        return "?"
    step = 1024.0
    val = float(n)
    for unit in ("B", "KiB", "MiB", "GiB", "TiB"):
        if val < step or unit == "TiB":
            if unit == "B":
                return f"{int(val)} {unit}"
            return f"{val:.1f} {unit}"
        val /= step
    return f"{val:.1f} TiB"


def plural(n: int, singular: str, plural_: Optional[str] = None) -> str:
    return f"{n} {singular if n == 1 else (plural_ or singular + 's')}"


# --------------------------------------------------------------------------- #
# safe paths
# --------------------------------------------------------------------------- #
_UNSAFE = re.compile(r"[:*?\"<>|\x00-\x1f]")


def sanitize_component(name: str) -> str:
    """Make a single path component safe for the host filesystem."""
    name = name.replace("\\", "/")
    name = name.strip()
    name = _UNSAFE.sub("_", name)
    if name in ("", ".", ".."):
        name = "_"
    # Windows reserved names
    if name.upper().split(".")[0] in {
        "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5",
        "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4",
        "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    }:
        name = "_" + name
    return name[:200]


def logical_rel_path(rel: str) -> Optional[str]:
    """Normalize a container path to a safe relative path, or None if unsafe."""
    rel = rel.replace("\\", "/")
    while rel.startswith("./"):
        rel = rel[2:]
    rel = rel.lstrip("/")
    if not rel:
        return None
    parts = []
    for p in rel.split("/"):
        if p in ("", "."):
            continue
        if p == "..":
            return None
        parts.append(p)
    if not parts:
        return None
    return "/".join(parts)


def safe_write(root: os.PathLike | str, rel: str, data: bytes,
               overwrite: bool = True) -> tuple[Optional[Path], Optional[str]]:
    """Write *data* under *root* at *rel*. Returns (path, error)."""
    rel = logical_rel_path(rel)
    if rel is None:
        return None, f"unsafe path: {rel!r}"
    comps = [sanitize_component(c) for c in rel.split("/")]
    rel = "/".join(comps)
    dest = Path(root) / rel
    try:
        dest.parent.mkdir(parents=True, exist_ok=True)
        if dest.exists() and not overwrite:
            return None, f"exists: {rel}"
        with open(dest, "wb") as f:
            f.write(data)
        return dest, None
    except OSError as exc:
        return None, f"{rel}: {exc}"


# --------------------------------------------------------------------------- #
# binary reader
# --------------------------------------------------------------------------- #
class Reader:
    """Small endian-aware cursor over a bytes buffer."""

    __slots__ = ("data", "pos", "endian")

    def __init__(self, data: bytes, pos: int = 0, endian: str = "<"):
        self.data = data
        self.pos = pos
        if endian in ("<", "little"):
            self.endian = "little"
        elif endian in (">", "big"):
            self.endian = "big"
        else:
            raise ValueError(f"bad endian {endian!r}")

    # -- primitives ------------------------------------------------------- #
    def _take(self, n: int) -> bytes:
        if self.pos + n > len(self.data):
            raise EOFError(
                f"need {n} bytes at {self.pos}, have {len(self.data) - self.pos}")
        b = self.data[self.pos:self.pos + n]
        self.pos += n
        return b

    def u8(self) -> int:
        return self._take(1)[0]

    def i8(self) -> int:
        return int.from_bytes(self._take(1), "little", signed=True)

    def u16(self) -> int:
        return int.from_bytes(self._take(2), self.endian)

    def i16(self) -> int:
        return int.from_bytes(self._take(2), self.endian, signed=True)

    def u32(self) -> int:
        return int.from_bytes(self._take(4), self.endian)

    def i32(self) -> int:
        return int.from_bytes(self._take(4), self.endian, signed=True)

    def u64(self) -> int:
        return int.from_bytes(self._take(8), self.endian)

    def i64(self) -> int:
        return int.from_bytes(self._take(8), self.endian, signed=True)

    def f32(self) -> float:
        import struct
        return struct.unpack(self.endian + "f", self._take(4))[0]

    def f64(self) -> float:
        import struct
        return struct.unpack(self.endian + "d", self._take(8))[0]

    # -- blobs / strings -------------------------------------------------- #
    def take(self, n: int) -> bytes:
        return self._take(n)

    def cstring(self, encoding: str = "utf-8", errors: str = "replace") -> str:
        end = self.data.find(b"\x00", self.pos)
        if end == -1:
            end = len(self.data)
        raw = self.data[self.pos:end]
        self.pos = end + 1
        return raw.decode(encoding, errors)

    def string_padded(self) -> str:
        """Null-padded-to-4 string as stored in Godot PCK directories."""
        start = self.pos
        end = self.data.find(b"\x00", self.pos)
        if end == -1:
            end = len(self.data)
        raw = self.data[self.pos:end]
        self.pos = end + 1
        # caller aligns to 4 relative to the length field; handled by caller
        return raw.decode("utf-8", "replace")

    # -- positioning ------------------------------------------------------ #
    def seek(self, pos: int) -> None:
        self.pos = max(0, pos)

    def skip(self, n: int) -> None:
        self.pos += n

    def align(self, n: int) -> None:
        self.pos = (self.pos + n - 1) // n * n

    def remaining(self) -> int:
        return len(self.data) - self.pos

    def eof(self) -> bool:
        return self.pos >= len(self.data)


def read_cstring(data: bytes, off: int, limit: int = 4096,
                 encoding: str = "utf-8") -> tuple[str, int]:
    """Read a NUL-terminated string at *off*. Returns (text, next_offset)."""
    end = data.find(b"\x00", off, off + limit)
    if end == -1:
        end = min(len(data), off + limit)
    return data[off:end].decode(encoding, "replace"), end + 1


def find_all(data: bytes, needle: bytes, start: int = 0,
             end: Optional[int] = None) -> Iterator[int]:
    if end is None:
        end = len(data)
    i = data.find(needle, start, end)
    while i != -1:
        yield i
        i = data.find(needle, i + 1, end)


def looks_like_text(data: bytes, sample: int = 8192) -> bool:
    """Heuristic: mostly printable / whitespace bytes."""
    if not data:
        return True
    chunk = data[:sample]
    if b"\x00" in chunk:
        return False
    printable = sum(1 for b in chunk if 32 <= b < 127 or b in (9, 10, 13))
    return printable / len(chunk) > 0.90


# --------------------------------------------------------------------------- #
# filesystem walking
# --------------------------------------------------------------------------- #
DEFAULT_SKIP_DIRS = {
    ".git", ".svn", ".hg", "node_modules", "__pycache__", ".venv", "venv",
    "Media", "Cache", "caches",
}


def iter_files(root: os.PathLike | str,
               skip_dirs: Optional[set] = None,
               max_depth: Optional[int] = None) -> Iterator[Path]:
    """Yield files under *root*, skipping noise directories."""
    root = Path(root)
    skip = DEFAULT_SKIP_DIRS if skip_dirs is None else skip_dirs
    if root.is_file():
        yield root
        return
    base_depth = len(root.parts)
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames if d not in skip]
        if max_depth is not None:
            depth = len(Path(dirpath).parts) - base_depth
            if depth >= max_depth:
                dirnames[:] = []
        for name in filenames:
            yield Path(dirpath) / name


def list_files(root: os.PathLike | str, pattern: str = "*",
               skip_dirs: Optional[set] = None) -> list[Path]:
    rx = re.compile(pattern) if pattern != "*" else None
    out = []
    for p in iter_files(root, skip_dirs=skip_dirs):
        if rx is None or rx.search(p.name):
            out.append(p)
    return out


def count_files(root: os.PathLike | str) -> int:
    n = 0
    for _ in iter_files(root):
        n += 1
    return n


class Progress:
    """Tiny progress reporter used by extractors."""

    def __init__(self, callback=None, total: Optional[int] = None):
        self.callback = callback
        self.total = total
        self.done = 0

    def update(self, n: int = 1, message: str = "") -> None:
        self.done += n
        if self.callback:
            try:
                self.callback(self.done, self.total, message)
            except Exception:
                pass

    def log(self, message: str) -> None:
        if self.callback:
            try:
                self.callback(self.done, self.total, message)
            except Exception:
                pass
