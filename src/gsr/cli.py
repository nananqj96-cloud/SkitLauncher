"""Command-line interface for GameSourceRecover."""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Optional

from . import APP_NAME, APP_AUTHOR, __version__
from .detector import detect_target, extract_target
from .terms import TERMS, has_accepted, require_accepted, reset_acceptance
from .utils import human_size

BACKENDS = [
    ("ILSpy / dnSpy", "C# source from Unity Mono and .NET assemblies",
     "ilspycmd -p <project> <assembly.dll>"),
    ("Il2CppDumper / Cpp2IL", "IL2CPP metadata and native-code structure",
     "Il2CppDumper <global-metadata.dat> <GameAssembly.dll>"),
    ("gdsdecomp / GDRETools", "GDScript and Godot project recovery",
     "gdre_tools --headless --recover=<PCK|EXE|APK|DIR>"),
    ("jadx", "Java/Kotlin source from APK/DEX", "jadx -d <out> <app.apk>"),
    ("unluac / luadec", "Lua bytecode decompilation", "unluac <file.luac>"),
    ("CUE4Parse / umodel", "Unreal assets and packages",
     "umodel <game.pak>"),
    ("Dumper-7 / UE4SS + Ghidra", "Unreal reflection and native analysis",
     "external Windows tooling; follow the tool's licence"),
    ("AssetRipper / AssetStudio", "Unity serialized assets and scripts",
     "external tool; use a release matching the Unity version"),
]


def _add_common(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("-y", "--yes", action="store_true",
                        help="accept the terms and proceed without a prompt")
    parser.add_argument("--json", action="store_true",
                        help="emit a machine-readable JSON result")
    parser.add_argument("--max-files", type=int, default=20000,
                        help="maximum files in the final inventory scan (default: 20000)")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="gsr", description=(
            "Detect game engines and recover readable source, metadata and "
            "assets from builds you own or are authorised to analyse."))
    parser.add_argument("--version", action="version",
                        version=f"{APP_NAME} {__version__}")
    sub = parser.add_subparsers(dest="command")

    detect = sub.add_parser("detect", help="identify engines and recovery options")
    detect.add_argument("target", help="game executable, folder, or container")
    detect.add_argument("-o", "--output", help="write the JSON report here")
    _add_common(detect)

    extract = sub.add_parser("extract", help="extract supported code and assets")
    extract.add_argument("target", help="game executable, folder, or container")
    extract.add_argument("-o", "--output", default="gsr-output",
                         help="output directory (default: gsr-output)")
    extract.add_argument("--engine", action="append", default=[],
                         help="restrict extraction: godot, unity, dotnet, java, python, lua, generic")
    _add_common(extract)

    terms = sub.add_parser("terms", help="show terms or reset acceptance")
    terms.add_argument("--reset", action="store_true", help="forget saved acceptance")

    backends = sub.add_parser("backends", help="list recommended external tools")
    backends.add_argument("--json", action="store_true")

    signatures = sub.add_parser("signatures", help="show bundled magic signatures")
    signatures.add_argument("--json", action="store_true")
    return parser


def _print_report(report) -> None:
    print(f"{APP_NAME} {__version__}")
    print(f"Target: {report.target}")
    print(f"Size: {human_size(report.size_bytes)}")
    if report.executable:
        print(f"Executable: {report.executable}")
    if not report.findings:
        print("\nNo supported engine or readable source was detected.")
        print("A native build may still contain assets/metadata, but its original")
        print("source project was not shipped in the build.")
    else:
        print("\nFindings:")
        for finding in report.findings:
            print(f"  [{finding.engine}] {finding.confidence:.0%}"
                  + (f"  version={finding.version}" if finding.version else ""))
            for evidence in finding.evidence[:3]:
                print(f"    evidence: {evidence}")
            for note in finding.notes:
                print(f"    {note}")
            if finding.recommend:
                print(f"    next: {', '.join(finding.recommend)}")
    if report.source_files:
        print("\nReadable files: " + ", ".join(
            f"{ext} ({count})" for ext, count in sorted(report.source_files.items())))
    if report.archives:
        print(f"Archive/container candidates: {len(report.archives)}")
    for error in report.errors:
        print(f"warning: {error}", file=sys.stderr)


def _print_results(results) -> None:
    total_files = sum(r.files_written for r in results)
    total_bytes = sum(r.bytes_written for r in results)
    print(f"\nExtraction complete: {total_files} file(s), "
          f"{human_size(total_bytes)} written.")
    for result in results:
        print(f"  [{result.engine}] {result.files_written} file(s)")
        for warning in result.warnings:
            print(f"    warning: {warning}")
        for error in result.errors:
            print(f"    error: {error}", file=sys.stderr)
    print("Recovered code is a reconstruction, not the original project.")


def _result_payload(report, results) -> dict:
    payload = report.as_dict()
    payload["results"] = [r.as_dict() for r in results]
    return payload


def main(argv: Optional[list[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if not args.command:
        print(f"{APP_NAME} {__version__} — {APP_AUTHOR}")
        print("A recovery toolkit for builds you own or are authorised to analyse.")
        print("Original source is recoverable only when the build contains managed")
        print("or interpreted code; native/IL2CPP/Unreal builds require external analysis.")
        print()
        parser.print_help()
        return 0

    if args.command == "terms":
        print(TERMS)
        if args.reset:
            reset_acceptance()
            print("Saved acceptance reset.")
        else:
            print("Accepted on this machine:", "yes" if has_accepted() else "no")
        return 0

    if args.command == "backends":
        if args.json:
            print(json.dumps([{"tool": t, "use": u, "example": c}
                              for t, u, c in BACKENDS], indent=2))
        else:
            print("Optional external backends (not bundled with this executable):")
            for tool, use, command in BACKENDS:
                print(f"  {tool}\n    {use}\n    {command}")
        return 0

    if args.command == "signatures":
        from .detector import _load_signatures
        signatures = _load_signatures()
        if args.json:
            print(json.dumps(signatures, indent=2))
        else:
            for signature in signatures:
                print(f"  {signature.get('name')}: {signature.get('engine')} "
                      f"({signature.get('magic_hex') or signature.get('magic_ascii')})")
        return 0

    if not require_accepted(auto_accept=args.yes):
        return 1
    try:
        if args.command == "detect":
            report = detect_target(args.target, max_files=args.max_files)
            if args.output:
                output = Path(args.output)
                output.parent.mkdir(parents=True, exist_ok=True)
                output.write_text(json.dumps(report.as_dict(), indent=2,
                                             ensure_ascii=False), encoding="utf-8")
            if args.json:
                print(json.dumps(report.as_dict(), indent=2, ensure_ascii=False))
            else:
                _print_report(report)
            return 0 if not report.errors else 2

        if args.command == "extract":
            report, results = extract_target(
                args.target, args.output, engines=args.engine,
                max_files=args.max_files)
            if args.json:
                payload = _result_payload(report, results)
                payload["output_dir"] = str(Path(args.output))
                print(json.dumps(payload, indent=2, ensure_ascii=False))
            else:
                _print_report(report)
                _print_results(results)
                print(f"Output: {Path(args.output).resolve()}")
                print(f"Report: {(Path(args.output) / 'report.json').resolve()}")
            return 0 if not any(r.errors for r in results) else 2
    except (FileNotFoundError, PermissionError, OSError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("\nInterrupted.", file=sys.stderr)
        return 130
    return 2


if __name__ == "__main__":  # pragma: no cover
    raise SystemExit(main())
