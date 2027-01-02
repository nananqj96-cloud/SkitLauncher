"""Unity recovery: AssetBundle (UnityFS) reader, Mono/IL2CPP detection.

The UnityFS reader implements the on-disk container documented by UnityPy and
the reverse-engineering community:

    "UnityFS" | format u32 | player cstring | engine cstring | size i64
    | compressed-block-table-size u32 | uncompressed-block-table-size u32
    | flags u32
    [align 16 when format >= 7]
    block table : 16-byte hash | block count | per-block sizes/flags
                   | node count | per-node offset/size/flags/path
    blocks      : concatenated, each LZMA / LZ4 / LZ4HC compressed

Nodes (usually one SerializedFile ``CAB-<hash>`` plus ``.resS``/``.resource``
streams) are extracted to disk. MonoBehaviour / asset reconstruction still
needs a backend such as AssetStudio.
"""
from __future__ import annotations

import lzma
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Optional

from ..models import ExtractionResult, Finding
from ..utils import Progress, logical_rel_path, safe_write

SIGNATURES = (b"UnityFS\x00", b"UnityWeb\x00", b"UnityRaw\x00",
              b"UnityArchive\x00")

SERIALIZED_MAGIC = b"\x42\x4A\x53\x42"   # not used for Unity; kept for clarity


@dataclass
class UnityBlock:
    uncompressed_size: int
    compressed_size: int
    flags: int
    offset: int = 0


@dataclass
class UnityNode:
    offset: int
    size: int
    flags: int
    path: str


@dataclass
class UnityBundle:
    source: Path
    signature: str
    format_version: int
    player_version: str
    engine_version: str
    size: int
    flags: int
    blocks: list[UnityBlock] = field(default_factory=list)
    nodes: list[UnityNode] = field(default_factory=list)
    error: str = ""
    stream: bytes = b""

    @property
    def compression(self) -> str:
        return {0: "none", 1: "LZMA", 2: "LZ4", 3: "LZ4HC", 4: "LZHAM"}.get(
            self.flags & 0x3F, f"unknown({self.flags & 0x3F})")


def lz4_decompress(src: bytes, uncompressed_size: int) -> bytes:
    """Decompress a raw LZ4 block."""
    dst = bytearray()
    i = 0
    n = len(src)
    while i < n:
        token = src[i]
        i += 1
        lit = token >> 4
        if lit == 15:
            while True:
                if i >= n:
                    raise ValueError("lz4 truncated literal")
                b = src[i]
                i += 1
                lit += b
                if b != 255:
                    break
        if i + lit > n:
            raise ValueError("lz4 literal overrun")
        dst += src[i:i + lit]
        i += lit
        if i >= n:
            break
        if i + 2 > n:
            raise ValueError("lz4 offset truncated")
        offset = src[i] | (src[i + 1] << 8)
        i += 2
        match = token & 0x0F
        if match == 15:
            while True:
                if i >= n:
                    raise ValueError("lz4 truncated match")
                b = src[i]
                i += 1
                match += b
                if b != 255:
                    break
        match += 4
        if offset == 0 or offset > len(dst):
            raise ValueError("lz4 bad offset")
        start = len(dst) - offset
        for k in range(match):
            dst.append(dst[start + k])
    return bytes(dst)


def _decompress(method: int, data: bytes, uncompressed_size: int) -> bytes:
    if method == 0:
        return data
    if method in (2, 3):
        return lz4_decompress(data, uncompressed_size)
    if method == 1:
        try:
            return lzma.decompress(data, format=lzma.FORMAT_ALONE)
        except lzma.LZMAError:
            return lzma.decompress(data, format=lzma.FORMAT_AUTO)
    raise ValueError(f"unsupported block compression {method}")


def parse_unityfs(data: bytes, source: Optional[Path] = None) -> UnityBundle:
    from ..utils import Reader
    b = UnityBundle(source=source or Path("<memory>"), signature="",
                    format_version=0, player_version="", engine_version="",
                    size=0, flags=0)
    r = Reader(data, 0, ">")
    sig = r.cstring()
    b.signature = sig
    if sig.encode("latin1", "replace") not in SIGNATURES and \
            sig not in ("UnityFS", "UnityWeb", "UnityRaw", "UnityArchive"):
        b.error = f"not a Unity bundle (signature {sig!r})"
        return b
    try:
        version = r.u32()
        b.format_version = version
        b.player_version = r.cstring()
        b.engine_version = r.cstring()
        b.size = r.i64()
        comp_size = r.u32()
        uncomp_size = r.u32()
        b.flags = r.u32()
        if version >= 7:
            r.align(16)
        data_start_normal = r.pos
        table_off = len(data) - comp_size if (b.flags & 0x80) else r.pos
        if table_off < 0 or table_off + 16 > len(data):
            b.error = "block table out of range"
            return b
        r.seek(table_off)
        r.take(16)  # hash
        count = r.u32()
        if count > 1_000_000:
            b.error = "implausible block count"
            return b
        for _ in range(count):
            us = r.u32()
            cs = r.u32()
            fl = r.u16()
            off = 0
            if version == 9:
                off = r.u64()
            b.blocks.append(UnityBlock(us, cs, fl, off))
        node_count = r.u32()
        if node_count > 1_000_000:
            b.error = "implausible node count"
            return b
        for _ in range(node_count):
            off = r.i64()
            size = r.i64()
            fl = r.u32()
            path = r.cstring()
            b.nodes.append(UnityNode(off, size, fl, path))
        data_start = r.pos if not (b.flags & 0x80) else data_start_normal

        # decompress blocks
        stream = bytearray()
        cursor = data_start
        for blk in b.blocks:
            method = blk.flags & 0x3F or (b.flags & 0x3F)
            start = data_start + blk.offset if version == 9 else cursor
            raw = data[start:start + blk.compressed_size]
            if len(raw) != blk.compressed_size:
                b.error = "truncated block data"
                return b
            stream += _decompress(method, raw, blk.uncompressed_size)
            cursor = data_start + blk.offset + blk.compressed_size \
                if version == 9 else cursor + blk.compressed_size
        b.stream = bytes(stream)
    except (EOFError, IndexError, ValueError) as exc:
        b.error = f"parse failed: {exc}"
    return b


def serialized_file_header(blob: bytes) -> dict:
    """Read the SerializedFile header of a CAB node (best effort)."""
    if len(blob) < 0x14:
        return {}
    metadata_size, file_size, version, obj_data_offset = struct.unpack_from(
        ">iiii", blob, 0)
    big_endian = blob[16] != 0 if len(blob) > 16 else False
    out = {"version": version, "file_size": file_size,
           "metadata_size": metadata_size, "big_endian": big_endian}
    try:
        gen, _ = _cstring_at(blob, 0x14 + (4 if version < 9 else 4))
        out["generator_version"] = gen
    except Exception:
        pass
    return out


def _cstring_at(data: bytes, off: int, limit: int = 256) -> tuple[str, int]:
    end = data.find(b"\x00", off, off + limit)
    if end == -1:
        end = off + limit
    return data[off:end].decode("utf-8", "replace"), end + 1


def extract_bundle(b: UnityBundle, out_dir, progress: Optional[Progress] = None
                   ) -> ExtractionResult:
    prog = progress or Progress()
    res = ExtractionResult(engine="unity", out_dir=Path(out_dir))
    root = Path(out_dir)
    root.mkdir(parents=True, exist_ok=True)
    if b.error:
        res.errors.append(b.error)
    for node in b.nodes:
        rel = logical_rel_path(node.path) or f"node_{node.offset:x}"
        chunk = b.stream[node.offset:node.offset + node.size]
        dest, err = safe_write(root, rel, chunk)
        if err:
            res.errors.append(err)
            continue
        res.files_written += 1
        res.bytes_written += len(chunk)
        res.artifacts.append(dest)
        prog.update(1, f"unity: {rel}")
    if b.nodes and b.stream:
        cab = next((n for n in b.nodes if "CAB-" in n.path), b.nodes[0])
        hdr = serialized_file_header(b.stream[cab.offset:cab.offset + cab.size])
        if hdr:
            res.details["serialized_file"] = hdr
    res.details.update({
        "signature": b.signature,
        "format_version": b.format_version,
        "engine_version": b.engine_version,
        "player_version": b.player_version,
        "compression": b.compression,
        "flags": b.flags,
        "block_count": len(b.blocks),
        "node_count": len(b.nodes),
        "nodes": [n.path for n in b.nodes],
    })
    return res


def extract_path(path, out_dir, progress: Optional[Progress] = None
                 ) -> list[ExtractionResult]:
    prog = progress or Progress()
    p = Path(path)
    out = Path(out_dir)
    results: list[ExtractionResult] = []
    files = [p] if p.is_file() else sorted(
        q for q in p.rglob("*") if q.is_file())
    exts = {".unity3d", ".assetbundle", ".bundle", ".ab", ".assets", ".resource",
            ".resS"}
    for idx, f in enumerate(files):
        if f.suffix.lower() not in exts and f.stat().st_size > 8 << 20:
            continue
        try:
            with open(f, "rb") as fh:
                head = fh.read(16)
        except OSError:
            continue
        if head.split(b"\x00")[0] not in (b"UnityFS", b"UnityWeb", b"UnityRaw",
                                          b"UnityArchive"):
            continue
        try:
            data = f.read_bytes()
        except OSError as exc:
            r = ExtractionResult(engine="unity")
            r.errors.append(f"{f}: {exc}")
            results.append(r)
            continue
        b = parse_unityfs(data, f)
        if b.error and not b.nodes:
            continue
        sub = out / f"bundle{idx:04d}"
        results.append(extract_bundle(b, sub, prog))
    return results


# --------------------------------------------------------------------------- #
# detection
# --------------------------------------------------------------------------- #
def _read_text(path: Path, limit: int = 4096) -> str:
    try:
        return path.read_text("utf-8", "replace")[:limit]
    except OSError:
        return ""


def detect(path) -> list[Finding]:
    p = Path(path)
    findings: list[Finding] = []
    files = [p] if p.is_file() else [q for q in p.rglob("*") if q.is_file()]
    names = {q.name.lower(): q for q in files}

    # --- Unity Mono ---
    managed = [q for q in files if q.parent.name.lower() == "managed" and
               q.suffix.lower() == ".dll"]
    assembly_csharp = [q for q in managed if q.name.lower() == "assembly-csharp.dll"]
    if assembly_csharp or managed:
        ver = ""
        ggm = next((q for q in files if q.name.lower() == "globalgamemanagers"), None)
        if ggm:
            txt = _read_text(ggm)
            for line in txt.splitlines():
                if line.startswith("unityVersion:"):
                    ver = line.split(":", 1)[1].strip()
                    break
        findings.append(Finding(
            engine="unity-mono", confidence=0.95, version=ver,
            evidence=[str(q) for q in (assembly_csharp or managed)[:5]],
            notes=[f"{len(managed)} managed assembly(ies); C# can be recovered "
                   f"with dnSpy/ILSpy."],
            recommend=["dotnet", "backend:ilspy"],
        ))

    # --- Unity IL2CPP ---
    il2cpp_bin = [q for q in files if q.name.lower() in
                  ("gameassembly.dll", "libil2cpp.so", "libil2cpp.dylib")]
    metadata = [q for q in files if q.name.lower() == "global-metadata.dat"]
    if il2cpp_bin and metadata:
        findings.append(Finding(
            engine="unity-il2cpp", confidence=0.95,
            evidence=[str(q) for q in (il2cpp_bin + metadata)[:5]],
            notes=["IL2CPP build: metadata + native code. Recover structure "
                   "with Il2CppDumper/Cpp2IL, then analyse in Ghidra."],
            recommend=["backend:il2cppdumper", "backend:cpp2il"],
        ))
    elif il2cpp_bin:
        findings.append(Finding(
            engine="unity-il2cpp", confidence=0.7,
            evidence=[str(q) for q in il2cpp_bin[:5]],
            notes=["IL2CPP binary without global-metadata.dat; recovery is "
                   "limited."],
            recommend=["backend:il2cppdumper"],
        ))

    # --- asset bundles / serialized files ---
    bundles = [q for q in files if q.suffix.lower() in
               (".unity3d", ".assetbundle", ".bundle", ".ab")]
    if bundles:
        findings.append(Finding(
            engine="unity-assets", confidence=0.9,
            evidence=[str(q) for q in bundles[:5]],
            notes=[f"{len(bundles)} UnityFS asset bundle(s); native reader "
                   f"extracts nodes."],
            recommend=["unity", "backend:assetstudio"],
        ))

    # --- generic Unity markers ---
    unity_markers = [q for q in files if q.name.lower() in
                     ("unityplayer.dll", "boot.config", "globalgamemanagers",
                      "level0", "level1", "data.unity3d")]
    if unity_markers and not findings:
        findings.append(Finding(
            engine="unity", confidence=0.6,
            evidence=[str(q) for q in unity_markers[:5]],
            notes=["Unity build markers found; engine variant unclear."],
            recommend=["unity"],
        ))
    return findings
