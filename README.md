# GameSourceRecover / SkitExtractor

GameSourceRecover (`gsr`) is a small, stdlib-first recovery toolkit for game
builds that you own or are authorised to analyse. It detects common engines,
unpacks supported containers, and writes readable metadata, bytecode listings,
and assets. The standalone Windows executable is named **SkitExtractor.exe**.

> **Scope:** this is not a universal source-code recovery program. Original
> source is recoverable only when it was shipped as managed or interpreted
> code (for example Unity Mono C#, .NET, Godot scripts, Java, Python, or Lua).
> Native, IL2CPP, and Unreal builds do not contain their original source
> project. Recovered code is a reconstruction and may differ from the original.

## What works in the box

| Area | Built-in support | For fuller recovery |
| --- | --- | --- |
| Godot | PCK formats 1–4, embedded packs, safe asset/script extraction | GDRETools/gdsdecomp for GDScript decompilation |
| Unity | UnityFS/UnityWeb/UnityRaw bundle nodes; uncompressed, LZ4/LZ4HC and LZMA blocks; Mono/IL2CPP detection | ILSpy/dnSpy for C#, AssetRipper/AssetStudio for assets, Il2CppDumper/Cpp2IL for IL2CPP |
| .NET | PE/CLI metadata, types, fields, methods and CIL listings | ILSpy/dnSpy for C# source |
| Java / Android | `.class` parsing and JVM disassembly; JAR/AAR/WAR/APK zip walking | jadx for DEX and full Java/Kotlin decompilation |
| Python | CPython `.pyc` inspection/disassembly; PyInstaller CArchive/PYZ unpacking | A matching CPython version for cross-version marshal data |
| Lua | Lua 5.1–5.4/LuaJIT bytecode-header identification and collection | unluac/luadec for decompilation |
| Generic | Safe ZIP/TAR/GZIP extraction and readable source/text collection | Engine-specific tools for proprietary containers |
| Unreal | Detection of PAK/UCAS/UTOC/UASSET/UMAP files and guidance | CUE4Parse/umodel for assets; Dumper-7/UE4SS + Ghidra for native analysis |

External backends are **not bundled** and are not downloaded automatically.
The executable does not bypass DRM, decrypt protected containers, or circumvent
access controls.

## Use

### Windows executable

```bat
SkitExtractor.exe detect "C:\Games\MyGame"
SkitExtractor.exe extract "C:\Games\MyGame" -o "C:\Recovery\MyGame"
SkitExtractor.exe detect "C:\Games\MyGame" --json -o "C:\Recovery\detect.json"
```

On first use the program prints its terms and asks for acceptance. Only use it
with a build you own or have permission to analyse. For an automated/CI run,
`--yes` explicitly accepts those terms and skips the prompt:

```bat
SkitExtractor.exe extract "C:\Games\MyGame" -o "C:\Recovery\MyGame" --yes
```

`extract` writes a `report.json` beside the recovered files. `detect` is
read-only. `gsr backends` lists optional external tools and example commands.

### From source

Python 3.11+ is recommended; the runtime has no third-party dependencies.

```sh
python -m venv .venv
. .venv/bin/activate                 # Windows: .venv\Scripts\activate
python -m pip install pyinstaller
PYTHONPATH=src python -m unittest discover -s tests -v
pyinstaller --noconfirm --clean SkitExtractor.spec
```

The resulting executable is in `dist/` (`SkitExtractor.exe` on Windows).
To run without packaging:

```sh
PYTHONPATH=src python -m gsr detect /path/to/build --yes
```

## About skins and other runtime assets

A skin is an asset, not source code. If a game downloads skins at runtime, the
app does not fetch them for you. You must first obtain them through the game's
normal local cache or another authorised capture method, then point the tool at
that folder/container. Unity Addressables, Unreal pak/IoStore, and Godot PCK
files need different readers. Memory dumping or packet interception is a
different, riskier operation and may violate terms or anti-circumvention law;
redistributing proprietary skins is not authorised by this tool.

## Legal and ethical use

Use recovered material only for learning, modding, accessibility, bug fixes,
preservation, or interoperability where permitted. Respect the original
licence; do not redistribute proprietary code/assets as your own, cheat in
online games, bypass anti-cheat/DRM/licensing, or use recovered code for
malware. See `NOTICE.md` and the built-in terms.

## Release build

`.github/workflows/release.yml` runs the tests and builds a one-file Windows
x64 executable on `windows-latest`. A manual workflow run publishes the raw
`.exe`, a zip, and SHA-256 files to the corresponding GitHub release. The repository's GitHub
Actions permissions must allow `contents: write` for release publishing.
