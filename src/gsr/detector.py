"""Engine detection and extraction orchestration."""
from __future__ import annotations

import json
from pathlib import Path
from typing import Optional

from .extractors import dotnet, generic, godot, java, lua, pyc, unity
from .models import DetectionReport, ExtractionResult, Finding
from .utils import Progress, iter_files

# The order is deliberate: specific engine readers run before the generic
# fallback.  Detection is read-only; extraction is a separate operation.
DETECTORS = (godot, unity, dotnet, java, pyc, lua, generic)
EXTRACTORS = {
    "godot": godot,
    "unity": unity,
    "dotnet": dotnet,
    "java": java,
    "pyc": pyc,
    "lua": lua,
    "generic": generic,
}
RECOMMENDATIONS = {
    "godot": "godot", "unity": "unity", "dotnet": "dotnet",
    "java": "java", "pyc": "pyc", "python": "pyc", "lua": "lua",
    "generic": "generic", "source": "generic",
}
ENGINE_ALIASES = {
    "python": "pyc", "python-bytecode": "pyc", "python-pyinstaller": "pyc",
    "unity-mono": "dotnet", "unity-assets": "unity", "unity": "unity",
    "java-archive": "java", "source": "generic", "archive": "generic",
}


def _load_signatures() -> list[dict]:
    path = Path(__file__).parent / "data" / "signatures.json"
    try:
        return json.loads(path.read_text(encoding="utf-8")).get("signatures", [])
    except (OSError, ValueError):
        return []


def _merge_findings(findings: list[Finding]) -> list[Finding]:
    """Merge repeated detections of the same engine without losing evidence."""
    merged: dict[str, Finding] = {}
    for finding in findings:
        old = merged.get(finding.engine)
        if old is None:
            merged[finding.engine] = finding
            continue
        old.confidence = max(old.confidence, finding.confidence)
        old.version = old.version or finding.version
        for value in finding.evidence:
            if value not in old.evidence:
                old.evidence.append(value)
        for value in finding.notes:
            if value not in old.notes:
                old.notes.append(value)
        for value in finding.recommend:
            if value not in old.recommend:
                old.recommend.append(value)
    return sorted(merged.values(), key=lambda f: (-f.confidence, f.engine))


def _fallback_signatures(target: Path, existing: list[Finding]) -> list[Finding]:
    """Use the data-driven signatures only when no detector found anything."""
    if existing:
        return []
    found: list[Finding] = []
    files = [target] if target.is_file() else list(iter_files(target))
    signatures = _load_signatures()
    for signature in signatures:
        magic = signature.get("magic_hex")
        ascii_magic = signature.get("magic_ascii")
        needle = bytes.fromhex(magic) if magic else (
            ascii_magic.encode() if ascii_magic else b"")
        if not needle:
            continue
        for file in files[:500]:
            try:
                with open(file, "rb") as f:
                    if signature.get("location") == "tail":
                        f.seek(0, 2)
                        size = f.tell()
                        f.seek(max(0, size - 1_000_000), 0)
                        head = f.read()
                    else:
                        head = f.read(max(128, len(needle)))
            except OSError:
                continue
            if needle in head:
                found.append(Finding(
                    engine=signature["engine"],
                    confidence=signature.get("confidence", 0.7),
                    evidence=[str(file)], notes=[signature.get("notes", "")],
                    recommend=signature.get("recommend", []),
                ))
                break
    return found


def detect_target(target, max_files: int = 20000) -> DetectionReport:
    """Detect technologies in a file or directory and return a report."""
    path = Path(target).expanduser()
    if not path.exists():
        raise FileNotFoundError(path)
    report = DetectionReport(target=str(path))
    if path.is_file():
        report.executable = path.name
        report.size_bytes = path.stat().st_size
    else:
        report.executable = next((q.name for q in (
            path / "Game.exe", path / "game.exe", path / "Game.x86_64",
            path / "Game.app") if q.exists()), "")
    findings: list[Finding] = []
    for detector in DETECTORS:
        try:
            findings.extend(detector.detect(path))
        except Exception as exc:  # one bad container must not hide other engines
            report.errors.append(f"{detector.__name__}: {exc}")
    findings = _merge_findings(findings)
    findings.extend(_fallback_signatures(path, findings))
    report.findings = _merge_findings(findings)

    source_counts: dict[str, int] = {}
    archives: list[str] = []
    total_size = 0
    count = 0
    for file in iter_files(path):
        count += 1
        if count > max_files:
            report.errors.append(f"file scan stopped at {max_files} files")
            break
        try:
            total_size += file.stat().st_size
        except OSError:
            pass
        suffix = file.suffix.lower()
        if suffix in generic.SOURCE_EXTS:
            source_counts[suffix] = source_counts.get(suffix, 0) + 1
        if generic.looks_like_archive(file):
            archives.append(str(file))
    report.source_files = source_counts
    report.archives = archives[:100]
    if path.is_dir() and not report.executable:
        report.size_bytes = total_size
    elif path.is_dir():
        report.size_bytes = total_size
    return report


def selected_extractors(report: DetectionReport,
                        engines: Optional[list[str]] = None) -> list[str]:
    """Map detection recommendations to the in-tree extractor modules."""
    requested = {e.strip().lower() for e in (engines or []) if e.strip()}
    selected: list[str] = []
    for finding in report.findings:
        candidates = [RECOMMENDATIONS.get(r) for r in finding.recommend]
        candidates.append(ENGINE_ALIASES.get(finding.engine))
        for candidate in candidates:
            if candidate in EXTRACTORS and candidate not in selected:
                if requested and candidate not in requested and \
                        ENGINE_ALIASES.get(candidate, candidate) not in requested:
                    continue
                selected.append(candidate)
    # An explicit engine selection should be useful even when detection was
    # incomplete; only select modules that have something to do.
    if requested:
        for requested_name in requested:
            candidate = ENGINE_ALIASES.get(requested_name, requested_name)
            if candidate in EXTRACTORS and candidate not in selected:
                selected.append(candidate)
    return selected


def extract_target(target, out_dir, engines: Optional[list[str]] = None,
                   progress: Optional[Progress] = None,
                   max_files: int = 20000
                   ) -> tuple[DetectionReport, list[ExtractionResult]]:
    """Detect *target*, run selected extractors, and write report.json."""
    report = detect_target(target, max_files=max_files)
    output = Path(out_dir).expanduser()
    output.mkdir(parents=True, exist_ok=True)
    names = selected_extractors(report, engines)
    results: list[ExtractionResult] = []
    if not names:
        result = ExtractionResult(
            engine="none", out_dir=output,
            warnings=["No in-tree extractor was selected. Native/IL2CPP/Unreal "
                      "builds need an external backend for further analysis; "
                      "see the detection report."])
        results.append(result)
    for name in names:
        module = EXTRACTORS[name]
        try:
            module_results = module.extract_path(target, output / name, progress)
            results.extend(module_results)
        except Exception as exc:
            results.append(ExtractionResult(
                engine=name, out_dir=output / name,
                errors=[f"extractor failed: {exc}"]))
    payload = report.as_dict()
    payload["output_dir"] = str(output)
    payload["extractors"] = names
    payload["results"] = [r.as_dict() for r in results]
    try:
        (output / "report.json").write_text(
            json.dumps(payload, indent=2, ensure_ascii=False), encoding="utf-8")
    except OSError as exc:
        report.errors.append(f"could not write report.json: {exc}")
    return report, results
