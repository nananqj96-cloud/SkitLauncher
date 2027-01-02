"""Shared result types used by detectors and extractors."""
from __future__ import annotations

from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Optional


@dataclass
class Finding:
    """One technology detection result."""
    engine: str
    confidence: float = 0.0          # 0.0 - 1.0
    version: str = ""
    evidence: list[str] = field(default_factory=list)
    notes: list[str] = field(default_factory=list)
    recommend: list[str] = field(default_factory=list)   # extractor/backend ids

    def as_dict(self) -> dict:
        return {
            "engine": self.engine,
            "confidence": round(self.confidence, 2),
            "version": self.version,
            "evidence": self.evidence,
            "notes": self.notes,
            "recommend": self.recommend,
        }


@dataclass
class ExtractionResult:
    """Outcome of running one extractor."""
    engine: str
    out_dir: Optional[Path] = None
    files_written: int = 0
    files_skipped: int = 0
    bytes_written: int = 0
    errors: list[str] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)
    details: dict[str, Any] = field(default_factory=dict)
    artifacts: list[Path] = field(default_factory=list)

    def as_dict(self) -> dict:
        return {
            "engine": self.engine,
            "out_dir": str(self.out_dir) if self.out_dir else None,
            "files_written": self.files_written,
            "files_skipped": self.files_skipped,
            "bytes_written": self.bytes_written,
            "errors": self.errors,
            "warnings": self.warnings,
            "details": self.details,
            "artifacts": [str(p) for p in self.artifacts],
        }


@dataclass
class DetectionReport:
    """Everything found in a target."""
    target: str
    findings: list[Finding] = field(default_factory=list)
    source_files: dict[str, int] = field(default_factory=dict)
    archives: list[str] = field(default_factory=list)
    executable: str = ""
    size_bytes: int = 0
    errors: list[str] = field(default_factory=list)

    @property
    def primary(self) -> Optional[Finding]:
        if not self.findings:
            return None
        return max(self.findings, key=lambda f: f.confidence)

    def as_dict(self) -> dict:
        return {
            "target": self.target,
            "executable": self.executable,
            "size_bytes": self.size_bytes,
            "source_files": self.source_files,
            "archives": self.archives,
            "errors": self.errors,
            "findings": [f.as_dict() for f in
                         sorted(self.findings, key=lambda f: -f.confidence)],
        }
