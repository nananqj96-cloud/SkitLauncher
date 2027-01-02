"""Generic recovery: safe archive unpacking and readable-source collection.

This module is intentionally conservative.  It never extracts links, devices,
or paths containing ``..`` and it does not attempt to bypass encryption.  For
formats without a stdlib reader it reports the appropriate external backend.
"""
from __future__ import annotations

import gzip
import tarfile
import zipfile
from pathlib import Path
from typing import Optional

from ..models import ExtractionResult, Finding
from ..utils import (Progress, iter_files, logical_rel_path, safe_write)

SOURCE_EXTS = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx",
    ".cs", ".gd", ".gdshader", ".gdshaderinc", ".lua", ".py", ".pyw",
    ".java", ".kt", ".kts", ".scala", ".js", ".jsx", ".ts", ".tsx",
    ".json", ".xml", ".config", ".ini", ".txt", ".md", ".shader",
    ".hlsl", ".glsl", ".vert", ".frag", ".comp", ".tscn", ".tres",
    ".asm", ".s", ".rs", ".go", ".rb", ".php", ".csproj", ".sln",
}
ARCHIVE_EXTS = {".zip", ".jar", ".apk", ".aar", ".war", ".tar", ".tgz",
                ".tar.gz", ".gz", ".7z", ".rar", ".pak", ".pck"}
UNREAL_EXTS = {".pak", ".ucas", ".utoc", ".uasset", ".umap", ".uprov", ".ubulk"}


def _suffix(path: Path) -> str:
    name = path.name.lower()
    if name.endswith(".tar.gz") or name.endswith(".tgz"):
        return ".tar.gz"
    return path.suffix.lower()


def _head(path: Path, size: int = 8) -> bytes:
    try:
        with open(path, "rb") as f:
            return f.read(size)
    except OSError:
        return b""


def looks_like_archive(path: Path) -> bool:
    if _suffix(path) in ARCHIVE_EXTS:
        return True
    head = _head(path)
    return head.startswith((b"PK\x03\x04", b"PK\x05\x06", b"PK\x07\x08",
                            b"\x1f\x8b", b"7z\xbc\xaf\x27\x1c",
                            b"Rar!\x1a\x07"))


def _zip_extract(path: Path, out: Path, progress: Progress) -> ExtractionResult:
    res = ExtractionResult(engine="generic-archive", out_dir=out)
    try:
        with zipfile.ZipFile(path) as zf:
            for member in zf.infolist():
                if member.is_dir():
                    continue
                # Do not materialize symlinks from untrusted archives.
                mode = (member.external_attr >> 16) & 0xFFFF
                if mode & 0o170000 == 0o120000:
                    res.files_skipped += 1
                    res.warnings.append(f"symlink skipped: {member.filename}")
                    continue
                rel = logical_rel_path(member.filename)
                if rel is None:
                    res.files_skipped += 1
                    res.errors.append(f"unsafe archive path: {member.filename}")
                    continue
                try:
                    data = zf.read(member)
                except (OSError, RuntimeError, zipfile.BadZipFile) as exc:
                    res.errors.append(f"{member.filename}: {exc}")
                    res.files_skipped += 1
                    continue
                dest, err = safe_write(out, rel, data)
                if err:
                    res.errors.append(err)
                    res.files_skipped += 1
                    continue
                res.files_written += 1
                res.bytes_written += len(data)
                res.artifacts.append(dest)
                progress.update(1, f"zip: {rel}")
            res.details = {"container": "zip", "entries": len(zf.infolist())}
    except (OSError, zipfile.BadZipFile, zipfile.LargeZipFile) as exc:
        res.errors.append(f"{path}: {exc}")
    return res


def _tar_extract(path: Path, out: Path, progress: Progress) -> ExtractionResult:
    res = ExtractionResult(engine="generic-archive", out_dir=out)
    try:
        with tarfile.open(path, mode="r:*") as tf:
            for member in tf:
                if not member.isfile():
                    res.files_skipped += 1
                    continue
                rel = logical_rel_path(member.name)
                if rel is None:
                    res.files_skipped += 1
                    res.errors.append(f"unsafe archive path: {member.name}")
                    continue
                source = tf.extractfile(member)
                if source is None:
                    res.files_skipped += 1
                    continue
                data = source.read()
                dest, err = safe_write(out, rel, data)
                if err:
                    res.errors.append(err)
                    res.files_skipped += 1
                    continue
                res.files_written += 1
                res.bytes_written += len(data)
                res.artifacts.append(dest)
                progress.update(1, f"tar: {rel}")
            res.details = {"container": "tar"}
    except (OSError, tarfile.TarError, EOFError) as exc:
        res.errors.append(f"{path}: {exc}")
    return res


def _gzip_extract(path: Path, out: Path) -> ExtractionResult:
    res = ExtractionResult(engine="generic-archive", out_dir=out)
    name = path.name[:-3] if path.name.lower().endswith(".gz") else path.stem
    try:
        with gzip.open(path, "rb") as f:
            data = f.read()
        dest, err = safe_write(out, name, data)
        if err:
            res.errors.append(err)
        else:
            res.files_written = 1
            res.bytes_written = len(data)
            res.artifacts.append(dest)
        res.details = {"container": "gzip"}
    except (OSError, EOFError) as exc:
        res.errors.append(f"{path}: {exc}")
    return res


def _copy_source(path: Path, root: Path, out: Path,
                 progress: Progress) -> ExtractionResult:
    res = ExtractionResult(engine="generic-source", out_dir=out)
    try:
        rel = path.relative_to(root) if root.is_dir() else Path(path.name)
    except ValueError:
        rel = Path(path.name)
    rel = logical_rel_path(str(rel)) or path.name
    try:
        data = path.read_bytes()
    except OSError as exc:
        res.errors.append(f"{path}: {exc}")
        return res
    dest, err = safe_write(out, "source/" + rel, data)
    if err:
        res.errors.append(err)
    else:
        res.files_written = 1
        res.bytes_written = len(data)
        res.artifacts.append(dest)
        progress.update(1, f"source: {rel}")
    return res


def extract_path(path, out_dir, progress: Optional[Progress] = None
                 ) -> list[ExtractionResult]:
    prog = progress or Progress()
    p = Path(path)
    out = Path(out_dir)
    results: list[ExtractionResult] = []
    if p.is_file():
        suffix = _suffix(p)
        if suffix in (".zip", ".jar", ".apk", ".aar", ".war") or \
                _head(p, 4).startswith(b"PK"):
            results.append(_zip_extract(p, out / "archive", prog))
        elif suffix in (".tar", ".tar.gz", ".tgz"):
            results.append(_tar_extract(p, out / "archive", prog))
        elif suffix == ".gz":
            results.append(_gzip_extract(p, out / "archive"))
        elif suffix in (".7z", ".rar", ".pak", ".pck"):
            r = ExtractionResult(engine="generic-archive", out_dir=out)
            r.warnings.append(
                f"{p.name}: no stdlib reader for this container; use the "
                f"engine-specific backend or QuickBMS where appropriate.")
            results.append(r)
        elif p.suffix.lower() in SOURCE_EXTS:
            results.append(_copy_source(p, p.parent, out / "source", prog))
        return results

    # Take a snapshot before writing output, so an output directory nested in
    # the input cannot be recursively consumed.
    files = [q for q in iter_files(p) if q.is_file()]
    for idx, q in enumerate(files):
        suffix = _suffix(q)
        if suffix in (".zip", ".jar", ".apk", ".aar", ".war"):
            results.append(_zip_extract(q, out / f"archive{idx:04d}", prog))
        elif suffix in (".tar", ".tar.gz", ".tgz"):
            results.append(_tar_extract(q, out / f"archive{idx:04d}", prog))
        elif suffix == ".gz":
            results.append(_gzip_extract(q, out / f"archive{idx:04d}"))
        elif q.suffix.lower() in SOURCE_EXTS:
            results.append(_copy_source(q, p, out, prog))
    return results


def detect(path) -> list[Finding]:
    p = Path(path)
    files = [p] if p.is_file() else [q for q in p.rglob("*") if q.is_file()]
    sources = [q for q in files if q.suffix.lower() in SOURCE_EXTS]
    archives = [q for q in files if looks_like_archive(q)]
    unreal = [q for q in files if q.suffix.lower() in UNREAL_EXTS]
    findings: list[Finding] = []
    if sources:
        findings.append(Finding(
            engine="source", confidence=0.95,
            evidence=[str(q) for q in sources[:5]],
            notes=[f"{len(sources)} readable source/text file(s) found; these "
                   f"can be copied without decompilation."],
            recommend=["source"],
        ))
    if archives:
        findings.append(Finding(
            engine="generic-archive", confidence=0.8,
            evidence=[str(q) for q in archives[:5]],
            notes=[f"{len(archives)} archive/container candidate(s); safe "
                   f"ZIP/TAR extraction is available."],
            recommend=["generic"],
        ))
    if unreal:
        findings.append(Finding(
            engine="unreal", confidence=0.88,
            evidence=[str(q) for q in unreal[:5]],
            notes=[f"{len(unreal)} Unreal asset/package file(s). Native game "
                   f"code is not original source; use CUE4Parse/umodel for "
                   f"assets and Dumper-7/UE4SS plus Ghidra for reflection/native analysis."],
            recommend=["backend:cue4parse", "backend:umodel", "backend:dumper7"],
        ))
    return findings
