# NxVaim / SkitLoader

A compiled Windows x64 loader and injected Dear ImGui payload for the offline,
single-player **openVaim** native engine (`aimval-engine.exe`).

## Run

Keep these two files together in the extracted package folder:

- `SkitLoader.exe`
- `NxVaim.dll`

The rebuild script writes the same files to `dist/`. Install openVaim v2.0.0
and select **Video → 3D engine → Native**. Start
`SkitLoader.exe` and follow the three screens in order:

1. **Login:** enter any username and password and choose **Continue**.
2. **Select Product:** choose **OPENVAIM** or **AIMVAL ENGINE**, then choose **Select**.
3. **Load:** confirm or browse for the game executable and press **Load**.

Username and password fields intentionally accept any text; they are not
transmitted or saved. A successful Load is latched in that launcher window so a
second click cannot inject the payload again. If an attempt fails, Load can be
retried.

The loader first attaches to a running `aimval-engine.exe`. Otherwise it launches
openVaim and waits for the Native engine. If only an engine executable is
available, it can launch a real D3D11 free-camera preview for direct injection.
Injection uses `CreateRemoteThread` + `LoadLibraryW`; for a newly created engine
it uses `CREATE_SUSPENDED` and waits for the payload handshake before resuming.

In the game:

- **Right Shift** toggles the ImGui menu (Insert is an alternate toggle).
- **ESP** defaults to a 60 Hz refresh.
- **Silent Aim** chooses the enemy head closest to the crosshair and applies a
  shot-time raw-input correction, then restores the view for rendering.
- The **STATUS** tab shows camera capture, target count, sensitivity calibration,
  and frame progress.

## Rebuild

Zig 0.17.1 is used for the Windows cross-build:

```sh
ZIG=/path/to/zig ./build.sh
```

The script writes both PE binaries to `dist/`. Dear ImGui is vendored under
`vendor/imgui/` with its license. The payload uses the openVaim v2.0.0 D3D11
constant-buffer and raw-input layouts; it does not contain a Python loader or a
mock injection path.

## Source layout

- `src/loader.cpp` — Win32/GDI launcher UI, process discovery, launch, and injection.
- `src/payload.cpp` — D3D11/DXGI hooks, raw-input correction, ESP, and ImGui menu.
- `src/common.h` — shared loader/payload configuration and status ABI.
- `vendor/imgui/` — Dear ImGui and the Win32/D3D11 backends.

The binaries are cross-compiled x64 PE files and have been header-checked. This
environment has no Windows/Wine runtime or installed openVaim game, so actual
injection, ImGui rendering, ESP, and silent-aim behavior still require validation
on a Windows machine with openVaim and its Native engine assets. Attaching to an
already-running engine is best-effort: its pre-existing D3D11/DXGI objects cannot
be discovered through public DXGI APIs. For deterministic hook installation,
launch the Native engine through the loader or restart it after injection.

The payload hooks both upstream raw-input paths. For the message-driven path,
an absolute mouse trigger is converted back to a relative inverse delta before
the engine consumes it; for the buffered path, the inverse can be inserted as a
synthetic mouse record. These paths are implemented but not runtime-proven here.
