"""Python recovery: .pyc parser, code-object walker and PyInstaller unpacker.

* Reads CPython bytecode headers (magic -> interpreter version) and unmarshals
  the code object, then recursively lists functions/classes, constants, names
  and a full ``dis`` disassembly.
* Reads PyInstaller CArchive (PKG) containers and their embedded PYZ archives,
  recovering the original ``.pyc`` modules (``s``/``m``/``M`` entries).
"""
from __future__ import annotations

import dis
import io
import marshal
import struct
import zlib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterator, Optional

from ..models import ExtractionResult, Finding
from ..utils import Progress, logical_rel_path, safe_write

# CPython magic (first two bytes, little-endian) -> interpreter version.
MAGIC_VERSIONS = {
    3390: "3.7", 3391: "3.7", 3392: "3.7", 3393: "3.7", 3394: "3.7",
    3400: "3.7", 3401: "3.7", 3410: "3.8", 3411: "3.8", 3412: "3.8",
    3413: "3.8", 3414: "3.8", 3420: "3.9", 3421: "3.9", 3422: "3.9",
    3423: "3.9", 3424: "3.9", 3425: "3.9", 3426: "3.9", 3430: "3.10",
    3431: "3.10", 3432: "3.10", 3433: "3.10", 3434: "3.10", 3435: "3.10",
    3436: "3.10", 3437: "3.10", 3438: "3.10", 3439: "3.10", 3450: "3.11",
    3451: "3.11", 3452: "3.11", 3453: "3.11", 3454: "3.11", 3455: "3.11",
    3456: "3.11", 3457: "3.11", 3458: "3.11", 3459: "3.11", 3460: "3.11",
    3461: "3.11", 3462: "3.11", 3463: "3.11", 3464: "3.11", 3465: "3.11",
    3466: "3.11", 3467: "3.11", 3468: "3.11", 3469: "3.11", 3470: "3.11",
    3471: "3.11", 3472: "3.11", 3473: "3.11", 3474: "3.11", 3475: "3.11",
    3476: "3.11", 3477: "3.11", 3478: "3.11", 3490: "3.11", 3491: "3.11",
    3492: "3.11", 3493: "3.11", 3494: "3.11", 3495: "3.11", 3496: "3.11",
    3497: "3.11", 3498: "3.11", 3499: "3.11", 3500: "3.11", 3501: "3.11",
    3512: "3.12", 3513: "3.12", 3514: "3.12", 3515: "3.12", 3516: "3.12",
    3517: "3.12", 3518: "3.12", 3519: "3.12", 3520: "3.12", 3521: "3.12",
    3522: "3.12", 3523: "3.12", 3524: "3.12", 3525: "3.12", 3526: "3.12",
    3527: "3.12", 3528: "3.12", 3529: "3.12", 3530: "3.12", 3531: "3.12",
    3550: "3.13", 3551: "3.13", 3552: "3.13", 3553: "3.13", 3554: "3.13",
    3555: "3.13", 3556: "3.13", 3557: "3.13", 3558: "3.13", 3559: "3.13",
    3560: "3.13", 3561: "3.13", 3562: "3.13", 3563: "3.13", 3564: "3.13",
    3565: "3.13", 3566: "3.13", 3567: "3.13", 3568: "3.13", 3569: "3.13",
    3570: "3.13", 3571: "3.13", 3572: "3.13", 3573: "3.13",
}

# PyInstaller CArchive typecodes
TYPECODES = {
    "s": "Python script",
    "m": "Python module",
    "M": "Python package",
    "z": "Zip archive",
    "b": "Binary / extension",
    "x": "Data file",
    "d": "Dependency",
    "o": "Option",
    "O": "Option",
    "p": "Path",
    "P": "PYZ archive",
    "F": "Runtime option",
    "s1": "Python script (opt 1)",
    "s2": "Python script (opt 2)",
}


@dataclass
class PycInfo:
    source: Path
    magic: bytes
    version: str
    flags: int
    hash_based: bool
    mtime: int = 0
    size: int = 0
    code: Optional[object] = None
    error: str = ""
    marshal_ok: bool = False


@dataclass
class PyEntry:
    name: str
    offset: int
    length: int
    uncompressed_length: int
    compressed: bool
    typecode: str
    data: bytes = b""


@dataclass
class PyInstallerInfo:
    source: Path
    start: int
    length: int
    toc_offset: int
    toc_length: int
    python_version: int
    libname: str
    entries: list[PyEntry] = field(default_factory=list)
    error: str = ""


def sniff_pyc(data: bytes) -> Optional[PycInfo]:
    if len(data) < 16:
        return None
    magic = data[:4]
    if magic[2:4] != b"\r\n":
        return None
    num = struct.unpack_from("<H", magic, 0)[0]
    version = MAGIC_VERSIONS.get(num)
    if version is None and num < 2000:
        return None
    flags = struct.unpack_from("<I", data, 4)[0]
    hash_based = bool(flags & 0x1)
    info = PycInfo(source=Path("<memory>"), magic=magic,
                   version=version or f"unknown ({num})", flags=flags,
                   hash_based=hash_based)
    if hash_based:
        info.mtime = struct.unpack_from("<Q", data, 8)[0]
    else:
        info.mtime = struct.unpack_from("<I", data, 8)[0]
        info.size = struct.unpack_from("<I", data, 12)[0]
    body = data[16:]
    try:
        obj = marshal.loads(body)
        if hasattr(obj, "co_code"):
            info.code = obj
            info.marshal_ok = True
    except Exception:
        info.error = "marshal failed (bytecode from a different CPython version)"
    return info


def walk_code(code, depth: int = 0, max_depth: int = 8) -> Iterator[object]:
    yield code
    if depth >= max_depth:
        return
    for const in getattr(code, "co_consts", ()):
        if hasattr(const, "co_code"):
            yield from walk_code(const, depth + 1, max_depth)


def describe_code(code) -> str:
    """Render a code object: signature-ish header, names, consts, disassembly."""
    out = io.StringIO()
    name = getattr(code, "co_name", "<module>")
    qualname = getattr(code, "co_qualname", name)
    out.write(f"\n{'='*72}\n# code object: {qualname}  (line {code.co_firstlineno})\n")
    out.write(f"# argcount={getattr(code,'co_argcount','?')} "
              f"varnames={list(getattr(code,'co_varnames',()))}\n")
    out.write(f"# names={list(getattr(code,'co_names',()))}\n")
    consts = [c for c in getattr(code, "co_consts", ())
              if not hasattr(c, "co_code")]
    if consts:
        out.write("# consts=" + repr(consts[:40]) + "\n")
    out.write(f"{'='*72}\n")
    try:
        buf = io.StringIO()
        dis.dis(code, file=buf, depth=0)
        out.write(buf.getvalue())
    except Exception as exc:  # pragma: no cover - defensive
        out.write(f"# disassembly failed: {exc}\n")
    return out.getvalue()


def pyc_report(info: PycInfo) -> str:
    out = io.StringIO()
    out.write(f"# Python bytecode: {info.source.name}\n")
    out.write(f"# magic={info.magic!r} version={info.version} flags={info.flags}\n")
    if info.hash_based:
        out.write(f"# hash-based pyc (source hash {info.mtime:#018x})\n")
    else:
        out.write(f"# mtime={info.mtime} source_size={info.size}\n")
    if info.code is None:
        out.write("# Could not unmarshal code object with this interpreter.\n")
        out.write("# Use a matching CPython version, or the raw bytes are still\n")
        out.write("# available for a external decompiler.\n")
        return out.getvalue()
    funcs = list(walk_code(info.code))
    out.write(f"# code objects: {len(funcs)}\n")
    for c in funcs:
        out.write(describe_code(c))
    return out.getvalue()


# --------------------------------------------------------------------------- #
# PyInstaller
# --------------------------------------------------------------------------- #
COOKIE_MAGIC = b"MEI\x0c\x0b\x0a\x0b\x0e"
COOKIE_FMT = "!8sIIII64s"
COOKIE_LEN = struct.calcsize(COOKIE_FMT)          # 88
TOC_FMT = "!IIIIBc"
TOC_LEN = struct.calcsize(TOC_FMT)                # 18
PYZ_MAGIC = b"PYZ\x00"


def parse_pyinstaller(data: bytes, source: Optional[Path] = None
                      ) -> Optional[PyInstallerInfo]:
    idx = data.rfind(COOKIE_MAGIC, max(0, len(data) - 1_000_000))
    if idx == -1:
        return None
    if idx + COOKIE_LEN > len(data):
        return None
    magic, length, toc_offset, toc_length, pyvers, libname = struct.unpack(
        COOKIE_FMT, data[idx:idx + COOKIE_LEN])
    end = idx + COOKIE_LEN
    start = end - length
    if start < 0 or toc_offset + toc_length > length:
        return None
    info = PyInstallerInfo(source=source or Path("<memory>"), start=start,
                           length=length, toc_offset=toc_offset,
                           toc_length=toc_length, python_version=pyvers,
                           libname=libname.rstrip(b"\x00").decode("latin1"))
    toc = data[start + toc_offset:start + toc_offset + toc_length]
    pos = 0
    while pos + TOC_LEN <= len(toc):
        (entry_len, offset, data_len, uncm_len, cflag, tcode) = struct.unpack(
            TOC_FMT, toc[pos:pos + TOC_LEN])
        pos += TOC_LEN
        name_len = entry_len - TOC_LEN
        if name_len < 0 or pos + name_len > len(toc):
            break
        name = toc[pos:pos + name_len].rstrip(b"\x00").decode("utf-8", "replace")
        pos += name_len
        if pos % 16:
            pos += 16 - (pos % 16)
        raw = data[start + offset:start + offset + data_len]
        blob = zlib.decompress(raw) if cflag else raw
        info.entries.append(PyEntry(
            name=name, offset=offset, length=data_len,
            uncompressed_length=uncm_len, compressed=bool(cflag),
            typecode=tcode.decode("ascii", "replace"), data=blob))
    return info


def parse_pyz(blob: bytes) -> list[PyEntry]:
    """Parse a PYZ archive (magic + pymagic + toc offset, then a marshal dict)."""
    if blob[:4] != PYZ_MAGIC:
        return []
    toc_offset = struct.unpack_from("!i", blob, 8)[0]
    try:
        toc = marshal.loads(blob[toc_offset:])
    except Exception:
        return []
    out = []
    for name, (offset, length) in toc.items():
        raw = blob[offset:offset + length]
        try:
            data = zlib.decompress(raw)
        except Exception:
            data = raw
        out.append(PyEntry(name=name, offset=offset, length=length,
                           uncompressed_length=len(data), compressed=True,
                           typecode="m", data=data))
    return out


def _pyc_to_py_path(name: str, typecode: str) -> str:
    """Map a PyInstaller module name to a .py path."""
    path = name.replace(".", "/")
    if typecode in ("M",) or name.endswith(".__init__"):
        path = path.replace(".__init__", "") + "/__init__.py"
    else:
        path = path + ".py"
    return path


def extract_pyinstaller(info: PyInstallerInfo, out_dir,
                        progress: Optional[Progress] = None) -> ExtractionResult:
    prog = progress or Progress()
    res = ExtractionResult(engine="python-pyinstaller", out_dir=Path(out_dir))
    root = Path(out_dir)
    root.mkdir(parents=True, exist_ok=True)
    pyz_entries: list[PyEntry] = []
    binaries = 0
    data_files = 0
    scripts = 0

    for e in info.entries:
        tc = e.typecode
        if tc in ("s", "m", "M", "s1", "s2"):
            # entry data is a .pyc body (or a marshalled code object)
            body = e.data
            if body[:4] != b"\x00\x00\x00\x00" and len(body) >= 16 and \
                    body[2:4] == b"\r\n":
                pyc = body
            else:
                pyc = b"\x00" * 16 + body  # raw marshalled code object
            dest, err = safe_write(root, _pyc_to_py_path(e.name, tc), pyc)
            if err:
                res.errors.append(err)
            else:
                scripts += 1
                res.files_written += 1
                res.bytes_written += len(pyc)
                prog.update(1, f"pyinstaller: {e.name}")
        elif tc in ("P",):
            pyz_entries.extend(parse_pyz(e.data))
        elif tc in ("b", "d", "z", "x", "p"):
            dest, err = safe_write(root, "bin/" + e.name.replace(".", "/"),
                                   e.data)
            if err:
                res.errors.append(err)
            else:
                binaries += 1
                res.files_written += 1
                res.bytes_written += len(e.data)

    for e in pyz_entries:
        if e.name.endswith(".__init__"):
            rel = e.name.replace(".", "/").replace(".__init__", "") + "/__init__.py"
        else:
            rel = e.name.replace(".", "/") + ".py"
        dest, err = safe_write(root, rel, b"\x00" * 16 + e.data)
        if err:
            res.errors.append(err)
        else:
            scripts += 1
            res.files_written += 1
            res.bytes_written += len(e.data)

    res.details = {
        "archive_start": info.start,
        "archive_length": info.length,
        "python_version": info.python_version,
        "libname": info.libname,
        "entry_count": len(info.entries),
        "pyz_entries": len(pyz_entries),
        "scripts": scripts,
        "binaries": binaries,
    }
    return res


# --------------------------------------------------------------------------- #
# path-level extraction
# --------------------------------------------------------------------------- #
def extract_path(path, out_dir, progress: Optional[Progress] = None
                 ) -> list[ExtractionResult]:
    prog = progress or Progress()
    p = Path(path)
    results: list[ExtractionResult] = []
    out = Path(out_dir)

    if p.is_file():
        files = [p]
        archives = [p]
    else:
        all_files = [q for q in p.rglob("*") if q.is_file()]
        files = sorted(q for q in all_files if q.suffix in (".pyc", ".pyo"))
        archives = sorted(q for q in all_files
                          if q.suffix.lower() in {"", ".exe", ".bin", ".app",
                                                  ".x86", ".x86_64", ".so"}
                          and q.stat().st_size < 512 << 20)

    # A directory can contain one-file PyInstaller executables as well as
    # loose pyc files. Probe only executable-looking files, not every asset.
    for idx, f in enumerate(archives):
        try:
            data = f.read_bytes()
            pi = parse_pyinstaller(data, f)
        except (OSError, ValueError, zlib.error) as exc:
            if p.is_file():
                results.append(ExtractionResult(engine="python",
                                                errors=[f"{f}: {exc}"]))
            continue
        if pi and not pi.error:
            destination = (out / "pyinstaller" if p.is_file()
                           else out / f"pyinstaller{idx:04d}")
            results.append(extract_pyinstaller(pi, destination, prog))
            if p.is_file():
                return results

    for idx, f in enumerate(files):
        if f in archives and p.is_dir():
            # It was already probed above; a non-PyInstaller executable is not
            # a pyc file and needs no further work here.
            continue
        try:
            data = f.read_bytes()
        except OSError as exc:
            r = ExtractionResult(engine="python")
            r.errors.append(f"{f}: {exc}")
            results.append(r)
            continue
        info = sniff_pyc(data)
        if info is None:
            continue
        info.source = f
        sub = out / f"pyc{idx:04d}"
        sub.mkdir(parents=True, exist_ok=True)
        report = pyc_report(info)
        (sub / (f.stem + ".dis.txt")).write_text(report, encoding="utf-8")
        r = ExtractionResult(engine="python", out_dir=sub)
        r.files_written = 1
        r.bytes_written = len(report)
        r.artifacts.append(sub / (f.stem + ".dis.txt"))
        r.details = {"python_version": info.version, "flags": info.flags,
                      "hash_based": info.hash_based,
                      "unmarshalled": info.marshal_ok,
                      "code_objects": (len(list(walk_code(info.code)))
                                       if info.code else 0)}
        if info.error:
            r.warnings.append(info.error)
        results.append(r)
        prog.update(1, f"python: {f.name}")
    return results


def detect(path) -> list[Finding]:
    p = Path(path)
    findings: list[Finding] = []
    files = [p] if p.is_file() else [q for q in p.rglob("*") if q.is_file()]
    pyc = [q for q in files if q.suffix in (".pyc", ".pyo")]
    py_source = [q for q in files if q.suffix == ".py"]
    if py_source:
        findings.append(Finding(
            engine="python-source", confidence=0.95,
            evidence=[str(q) for q in py_source[:5]],
            notes=[f"{len(py_source)} Python source file(s) present - readable "
                   f"directly."],
            recommend=["source"],
        ))
    if pyc:
        vers = set()
        for q in pyc[:200]:
            try:
                with open(q, "rb") as fh:
                    head = fh.read(4)
                if head[2:4] == b"\r\n":
                    vers.add(MAGIC_VERSIONS.get(
                        struct.unpack_from("<H", head, 0)[0], "?"))
            except OSError:
                continue
        findings.append(Finding(
            engine="python-bytecode", confidence=0.9,
            version=", ".join(sorted(vers)),
            evidence=[str(q) for q in pyc[:5]],
            notes=[f"{len(pyc)} compiled bytecode file(s)."],
            recommend=["pyc"],
        ))
    # PyInstaller onefile
    probe = files if p.is_file() else [
        q for q in files
        if q.suffix.lower() in {"", ".exe", ".bin", ".app"} and
        q.stat().st_size < 512 << 20
    ]
    for q in probe[:50]:
        try:
            if q.stat().st_size < 88:
                continue
            with open(q, "rb") as fh:
                tail = fh.read() if q.stat().st_size < 4096 else b""
                if not tail:
                    fh.seek(-4096, 2)
                    tail = fh.read()
            if COOKIE_MAGIC in tail:
                findings.append(Finding(
                    engine="python-pyinstaller", confidence=0.95,
                    evidence=[str(q)],
                    notes=["PyInstaller onefile archive detected."],
                    recommend=["pyc"],
                ))
                break
        except OSError:
            continue
    return findings
