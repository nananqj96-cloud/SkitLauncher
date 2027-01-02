#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

if [[ -n "${ZIG:-}" ]]; then
  ZIG_BIN="$ZIG"
elif [[ -x /tmp/zigtools/ziglang/zig ]]; then
  ZIG_BIN=/tmp/zigtools/ziglang/zig
elif command -v zig >/dev/null 2>&1; then
  ZIG_BIN="$(command -v zig)"
else
  echo "Zig 0.17.1 is required. Set ZIG=/path/to/zig and rerun." >&2
  exit 1
fi

mkdir -p dist
IMGUI=(vendor/imgui/imgui.cpp vendor/imgui/imgui_draw.cpp vendor/imgui/imgui_tables.cpp vendor/imgui/imgui_widgets.cpp)
INCLUDES=(-Isrc -Ivendor/imgui -Ivendor/imgui/backends)
COMMON=(-target x86_64-windows-gnu -DUNICODE -D_UNICODE -O2 -std=c++17 "${INCLUDES[@]}")

"$ZIG_BIN" c++ "${COMMON[@]}" -shared \
  src/payload.cpp "${IMGUI[@]}" \
  vendor/imgui/backends/imgui_impl_dx11.cpp \
  vendor/imgui/backends/imgui_impl_win32.cpp \
  -o dist/NxVaim.dll \
  -ld3d11 -ldxgi -luser32 -lgdi32 -ldwmapi

"$ZIG_BIN" c++ "${COMMON[@]}" \
  src/loader.cpp -o dist/SkitLoader.exe \
  -luser32 -lgdi32 -lcomdlg32 -lshell32 -ladvapi32

# PDB/lib files are useful to compiler developers but are not runtime requirements.
rm -f dist/*.pdb dist/*.lib

printf '\nBuilt:\n  %s\n  %s\n' "$ROOT/dist/SkitLoader.exe" "$ROOT/dist/NxVaim.dll"
printf 'Keep both files in the same folder when running SkitLoader.exe.\n'
