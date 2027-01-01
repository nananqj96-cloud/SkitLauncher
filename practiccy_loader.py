#!/usr/bin/env python3
# THE PRACTICCY Loader — silent-aim injector GUI for SkitLauncher (openVaim) installs.
#
# What it does:
#   * Finds your game install (running process, registry, or the default folder).
#   * Injects the silent-aim payload into the install: writes practiccy-toggle.js
#     into resources\\app and registers it in main.js UI_SCRIPTS (with a one-time
#     main.js backup). Works on installs that already ship the feature too
#     (idempotent: it just refreshes the payload defaults).
#   * Right Shift press = this GUI disappears COMPLETELY (no window, no taskbar
#     button). Press Right Shift again (or F9) and it comes back.
#     In game, Right Shift already toggles THE PRACTICCY pill — you get both.
#   * No third-party packages: standard library only (tkinter must be present,
#     it ships with Python on Windows). Run with pythonw.exe for no console.
#
# Honest scope: silent aim itself runs through the game's own mod hooks inside
# the game (same mechanism as the built-in pill on web + native rounds). This
# loader does not memory-patch the engine — nothing needs offsets, and it works
# on the current version whose shooting system matches the newest build.
#
# CLI (no GUI):  python practiccy_loader.py --inject [--install DIR]
#                                        [--silent-default on|off] [--allies on|off]
#                python practiccy_loader.py --status
#                python practiccy_loader.py --launch / --restart
import argparse
import ctypes
import json
import os
import queue
import subprocess
import sys
import threading
import time
from pathlib import Path

IS_WIN = os.name == "nt"
CONFIG_PATH = Path(__file__).with_name("practiccy-loader.json")
GAME_EXE_NAMES = {"openvaim.exe", "aimval-engine.exe"}

PAYLOAD_JS = r'''
// THE PRACTICCY (SkitLauncher mod): silent aim toggle on Right Shift.
// When on, shots snap to the nearest visible enemy's head (no wall shots:
// visibility is raycast, so targets behind cover are never chosen). The flag
// rides the existing __aim* preference forwarding into the game worker.
(() => {
  const pill = document.createElement("div");
  pill.id = "practiccy-pill";
  pill.textContent = "THE PRACTICCY";
  pill.title = "Silent aim — toggle with Right Shift";
  Object.assign(pill.style, {
    position: "fixed", left: "14px", bottom: "14px", zIndex: "2147483647",
    padding: "6px 12px", borderRadius: "999px", font: "700 12px/1.4 system-ui, sans-serif",
    letterSpacing: "0.08em", color: "#0b0e14", background: "#8f97a3", opacity: "0.55",
    pointerEvents: "none", userSelect: "none", transition: "opacity .15s, background .15s",
  });
  document.documentElement.appendChild(pill);

  const paint = (on) => {
    pill.textContent = on ? "THE PRACTICCY • ON" : "THE PRACTICCY";
    pill.style.background = on ? "#ffd23f" : "#8f97a3";
    pill.style.opacity = on ? "1" : "0.55";
  };
  window.__aimPracticcyOn = false;

  window.addEventListener("keydown", (e) => {
    if (e.code !== "ShiftRight" || e.repeat) return;
    const on = !window.__aimPracticcyOn;
    window.__aimPracticcyOn = on;
    paint(on);
    try { window.__aimRefreshWorkerPreferences?.(); } catch {}
  }, true);

  // CPU Bots: turn allied bots' shooting on/off (they keep pushing either way).
  const alliesPill = document.createElement("button");
  alliesPill.id = "cpu-allies-fire-pill";
  alliesPill.type = "button";
  Object.assign(alliesPill.style, {
    position: "fixed", right: "14px", bottom: "14px", zIndex: "2147483647",
    padding: "6px 12px", borderRadius: "999px", border: "0", cursor: "pointer",
    font: "700 12px/1.4 system-ui, sans-serif", letterSpacing: "0.08em",
    color: "#0b0e14", background: "#8f97a3", opacity: "0.85",
  });
  const paintAllies = (on) => {
    alliesPill.textContent = on ? "ALLIES FIRE: ON" : "ALLIES FIRE: OFF";
    alliesPill.style.background = on ? "#8f97a3" : "#ff5a5a";
    alliesPill.style.opacity = on ? "0.85" : "1";
  };
  let alliesOn = true;
  try { alliesOn = localStorage.getItem("skit-cpu-allies-fire") !== "0"; } catch {}
  window.__aimCpuAlliesFire = alliesOn;
  paintAllies(alliesOn);
  alliesPill.title = "CPU Bots scenario: toggle whether your allied bots shoot (they still push)";
  alliesPill.addEventListener("click", () => {
    const on = window.__aimCpuAlliesFire === false; // currently off -> turn on
    window.__aimCpuAlliesFire = on;
    paintAllies(on);
    try { localStorage.setItem("skit-cpu-allies-fire", on ? "1" : "0"); } catch {}
    try { window.__aimRefreshWorkerPreferences?.(); } catch {}
  });
  document.documentElement.appendChild(alliesPill);
})();

// ESP overlay (loader feature): enemy boxes from the scene snapshot and/or the
// worker's streamed playerPose/botMarkers outputs. Web rounds only (native
// rounds render in the engine window above the page). Never throws.
window.__aimEspOn = false; // loader-baked default
(() => {
  try {
    const cv = document.createElement("canvas");
    cv.id = "practiccy-esp";
    Object.assign(cv.style, {
      position: "fixed", inset: "0", width: "100vw", height: "100vh",
      pointerEvents: "none", zIndex: "2147483646",
    });
    document.documentElement.appendChild(cv);
    const ctx = cv.getContext("2d");
    if (!ctx) return;
    const resize = () => { cv.width = innerWidth; cv.height = innerHeight; };
    addEventListener("resize", resize); resize();

    let pose = null, markers = null;
    try {
      const orig = Worker.prototype.addEventListener;
      if (!orig.__aimEspPatched) {
        orig.__aimEspPatched = true;
        Worker.prototype.addEventListener = function (type, listener, opts) {
          if (type !== "message" || typeof listener !== "function") return orig.apply(this, arguments);
          const wrap = (ev) => {
            try {
              const d = ev.data || {};
              const bag = d.values && typeof d.values === "object" ? d.values : d;
              if (bag.playerPose) pose = bag.playerPose;
              if (bag.botMarkers) markers = bag.botMarkers;
            } catch {}
            return listener.call(this, ev);
          };
          return orig.call(this, type, wrap, opts);
        };
      }
    } catch {}

    const isArr = (v) => Array.isArray(v) || ArrayBuffer.isView(v);
    const xyz = (v) => {
      if (!v || typeof v !== "object") return null;
      if (isArr(v) && v.length >= 3 && typeof v[0] === "number" && typeof v[1] === "number" && typeof v[2] === "number") return [v[0], v[1], v[2]];
      return [v.x, v.y, v.z].every((n) => typeof n === "number") ? [v.x, v.y, v.z] : null;
    };
    const num = (...cands) => { for (const c of cands) if (typeof c === "number" && isFinite(c)) return c; return null; };

    function draw() {
      requestAnimationFrame(draw);
      try {
        const W = cv.width, H = cv.height;
        if (window.__aimEspOn !== true) { ctx.clearRect(0, 0, W, H); return; }
        ctx.clearRect(0, 0, W, H);
        ctx.lineWidth = 1.5; ctx.font = "11px system-ui, sans-serif"; ctx.textAlign = "center";

        let camPos = null, yaw = null, pitch = null, fovV = null;
        const targets = []; // {p, head, label, sx, sy}
        let snap = null;
        try { snap = globalThis.__aimWorkerScene?.snapshot?.() || null; } catch {}
        if (snap && Array.isArray(snap.actors)) {
          const pl = snap.player || {};
          camPos = xyz(pl.position || pl.pos);
          yaw = num(pl.yaw); pitch = num(pl.pitch); fovV = num(pl.fov, pl.viewFov);
          const playerId = pl.id ?? null;
          for (const a of snap.actors) {
            if (!a || a.alive === false) continue;
            if (playerId !== null && a.id === playerId) continue;
            if (String(a.spawnerId || "").startsWith("cpu-ally")) continue;
            const p = xyz(a.position || a.pos); if (!p) continue;
            const off = xyz(a.offset) || [0, 0, 0];
            const sc = typeof a.scale === "number" ? a.scale : 1;
            targets.push({ p, head: [p[0] + off[0], p[1] + off[1] + 1.62 * sc, p[2] + off[2]], label: a.name || a.id || "" });
          }
        }
        if (!targets.length && markers && Array.isArray(markers.alive)) {
          for (const m of markers.alive) {
            if (!m || typeof m !== "object") continue;
            const p = xyz(m.pos || m.position || m.world);
            targets.push({ p, head: null, label: m.name || m.id || "", sx: num(m.sx, m.x), sy: num(m.sy, m.y) });
          }
        }
        if (!camPos && pose) camPos = xyz(pose.position || pose.pos);
        if (yaw === null && pose) yaw = num(pose.yaw);
        if (pitch === null && pose) pitch = num(pose.pitch);
        if (fovV === null && pose) fovV = num(pose.fov, pose.viewFov);
        if (fovV === null || fovV < 20 || fovV > 179) fovV = 103;

        const project = (p) => {
          if (!camPos || yaw === null || !p) return null;
          const cy = Math.cos(yaw), sy = Math.sin(yaw), cp = Math.cos(pitch || 0), sp = Math.sin(pitch || 0);
          const fwd = [-sy * cp, sp, -cy * cp];       // sim forward from yaw/pitch (y-up)
          const right = [cy, 0, -sy];
          const up = [sy * sp, cp, cy * sp];          // right x forward
          const dx = p[0] - camPos[0], dy = p[1] - camPos[1], dz = p[2] - camPos[2];
          const zc = dx * fwd[0] + dy * fwd[1] + dz * fwd[2];
          const xc = dx * right[0] + dy * right[1] + dz * right[2];
          const yc = dx * up[0] + dy * up[1] + dz * up[2];
          if (zc <= 0.1) return { behind: true, bearing: Math.atan2(xc, zc) };
          const tanV = Math.tan((fovV * Math.PI / 180) / 2), tanH = tanV * (W / H);
          return {
            x: (0.5 + 0.5 * (xc / zc) / tanH) * W,
            y: (0.5 - 0.5 * (yc / zc) / tanV) * H,
            dist: Math.hypot(dx, dy, dz),
          };
        };

        ctx.strokeStyle = "rgba(255,70,70,0.95)";
        ctx.fillStyle = "rgba(255,70,70,0.95)";
        for (const t of targets) {
          let feet = t.p ? project(t.p) : null;
          const scrX = typeof t.sx === "number" ? (t.sx <= 1 ? t.sx * W : t.sx) : null;
          const scrY = typeof t.sy === "number" ? (t.sy <= 1 ? t.sy * H : t.sy) : null;
          if ((!feet || feet.behind) && scrX !== null && scrY !== null) feet = { x: scrX, y: scrY, dist: 0 };
          if (!feet) continue;
          if (feet.behind) {
            if (typeof feet.bearing !== "number") continue;
            const R = Math.min(W, H) * 0.42, ang = feet.bearing;
            const ax = W / 2 + Math.sin(ang) * R, ay = H / 2 - Math.cos(ang) * R * 0.55;
            ctx.beginPath(); ctx.moveTo(ax, ay - 7); ctx.lineTo(ax + 6, ay + 5); ctx.lineTo(ax - 6, ay + 5); ctx.closePath(); ctx.fill();
            continue;
          }
          let bh = 54;
          if (t.head) {
            const hp = project(t.head);
            if (hp && !hp.behind) bh = Math.max(10, Math.min(420, feet.y - hp.y));
          } else if (feet.dist > 0) {
            bh = Math.max(18, Math.min(240, 1600 / Math.max(feet.dist, 1)));
          }
          const bw = bh * 0.45;
          if (feet.x < -90 || feet.x > W + 90 || feet.y < -90 || feet.y > H + 90) continue;
          ctx.strokeRect(feet.x - bw / 2, feet.y - bh, bw, bh);
          ctx.fillRect(feet.x - 1.5, feet.y - bh - 3, 3, 3);
          if (t.label) ctx.fillText(String(t.label), feet.x, feet.y - bh - 7);
        }
      } catch {}
    }
    requestAnimationFrame(draw);
  } catch {}
})();
'''


def render_payload(silent_default: bool, allies_default: bool, esp_default: bool = False) -> str:
    js = PAYLOAD_JS
    if silent_default:
        js = js.replace(
            "  window.__aimPracticcyOn = false;",
            "  window.__aimPracticcyOn = true; paint(true);",
            1,
        )
    if esp_default:
        js = js.replace(
            "window.__aimEspOn = false;",
            "window.__aimEspOn = true;",
            1,
        )
    js = js.replace(
        "  window.__aimCpuAlliesFire = alliesOn;",
        f"  alliesOn = {'true' if allies_default else 'false'}; window.__aimCpuAlliesFire = alliesOn;",
        1,
    )
    return js


def load_config() -> dict:
    try:
        return json.loads(CONFIG_PATH.read_text(encoding="utf-8"))
    except Exception:
        return {}


def save_config(cfg: dict) -> None:
    try:
        CONFIG_PATH.write_text(json.dumps(cfg, indent=2), encoding="utf-8")
    except Exception:
        pass


# --------------------------------------------------------------------------
# Windows helpers (ctypes / winreg). All guarded so CLI file-injection also
# works on non-Windows (used for testing).
# --------------------------------------------------------------------------

class _PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", ctypes.c_ulong), ("cntUsage", ctypes.c_ulong),
        ("th32ProcessID", ctypes.c_ulong), ("th32DefaultHeapID", ctypes.c_void_p),
        ("th32ModuleID", ctypes.c_ulong), ("cntThreads", ctypes.c_ulong),
        ("th32ParentProcessID", ctypes.c_ulong), ("pcPriClassBase", ctypes.c_long),
        ("dwFlags", ctypes.c_ulong), ("szExeFile", ctypes.c_wchar * 260),
    ]


def find_game_processes() -> list:
    """[(pid, exe_name, exe_path_or_None)] for openVaim/aimval-engine."""
    if not IS_WIN:
        return []
    kernel32 = ctypes.windll.kernel32
    snap = kernel32.CreateToolhelp32Snapshot(0x2, 0)  # TH32CS_SNAPPROCESS
    if snap == -1:
        return []
    found = []
    entry = _PROCESSENTRY32W()
    entry.dwSize = ctypes.sizeof(entry)
    ok = kernel32.Process32FirstW(snap, ctypes.byref(entry))
    while ok:
        name = entry.szExeFile.lower()
        if name in GAME_EXE_NAMES:
            found.append((int(entry.th32ProcessID), entry.szExeFile, _process_path(int(entry.th32ProcessID))))
        ok = kernel32.Process32NextW(snap, ctypes.byref(entry))
    kernel32.CloseHandle(snap)
    return found


def _process_path(pid: int):
    if not IS_WIN:
        return None
    kernel32 = ctypes.windll.kernel32
    PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
    handle = kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
    if not handle:
        return None
    try:
        buf = ctypes.create_unicode_buffer(32768)
        size = ctypes.c_ulong(len(buf))
        if kernel32.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
            return buf.value
    finally:
        kernel32.CloseHandle(handle)
    return None


def registry_install_root():
    if not IS_WIN:
        return None
    import winreg
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        for sub in (r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall",
                    r"SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall"):
            try:
                base = winreg.OpenKey(hive, sub)
            except OSError:
                continue
            try:
                i = 0
                while True:
                    name = winreg.EnumKey(base, i)
                    i += 1
                    try:
                        key = winreg.OpenKey(base, name)
                        disp, _ = winreg.QueryValueEx(key, "DisplayName")
                        loc, _ = winreg.QueryValueEx(key, "InstallLocation")
                    except OSError:
                        continue
                    if "openvaim" in str(disp).lower() and loc:
                        return str(loc)
            except OSError:
                pass
            finally:
                winreg.CloseKey(base)
    return None


def resolve_app_dir(explicit=None):
    """Return (app_dir, install_root). explicit may be install root or resources/app."""
    candidates = []
    if explicit:
        candidates.append(Path(explicit))
    cfg = load_config()
    if cfg.get("install_root"):
        candidates.append(Path(cfg["install_root"]))
    for _pid, _name, path in find_game_processes():
        if path:
            candidates.append(Path(path).parent)
    reg = registry_install_root()
    if reg:
        candidates.append(Path(reg))
    local = os.environ.get("LOCALAPPDATA", "")
    if local:
        candidates.append(Path(local) / "Programs" / "openVaim")
    for cand in candidates:
        if (cand / "resources" / "app" / "main.js").is_file():
            return cand / "resources" / "app", cand
        if (cand / "main.js").is_file() and (cand / "aim-core.js").is_file():
            return cand, cand.parent
    return None, (candidates[0] if candidates else None)


def inject(app_dir: Path, silent_default: bool, allies_default: bool, esp_default: bool = False) -> list:
    """Write payload + register in main.js. Returns log lines."""
    log = []
    main_js = app_dir / "main.js"
    text = main_js.read_text(encoding="utf-8")
    payload_path = app_dir / "practiccy-toggle.js"
    payload = render_payload(silent_default, allies_default, esp_default)

    if payload_path.is_file() and payload_path.read_text(encoding="utf-8", errors="replace") != payload:
        payload_path.with_name("practiccy-toggle.js.pre-practiccy.bak").write_bytes(payload_path.read_bytes())
        log.append("backed up existing practiccy-toggle.js")
    payload_path.write_text(payload, encoding="utf-8")
    log.append(f"payload written: {payload_path} (silent default {'ON' if silent_default else 'OFF'}, ESP {'ON' if esp_default else 'OFF'}, allies {'ON' if allies_default else 'OFF'})")

    changed = False
    if "PRACTICCY_JS" not in text:
        anchor_const = 'const ADVANCED_TRACERS_JS = fs.readFileSync(path.join(__dirname, "advanced-tracers.js"), "utf-8");'
        if anchor_const not in text:
            raise RuntimeError("main.js anchor (ADVANCED_TRACERS_JS) not found — unexpected game version")
        text = text.replace(
            anchor_const,
            anchor_const + '\nconst PRACTICCY_JS = fs.readFileSync(path.join(__dirname, "practiccy-toggle.js"), "utf-8");',
            1,
        )
        anchor_ui = "const UI_SCRIPTS = ["
        if anchor_ui not in text:
            raise RuntimeError("main.js anchor (UI_SCRIPTS) not found — unexpected game version")
        text = text.replace(anchor_ui, anchor_ui + '\n  ["THE PRACTICCY", PRACTICCY_JS],', 1)
        changed = True
    if changed:
        backup = app_dir / "main.js.pre-practiccy.bak"
        if not backup.exists():
            backup.write_bytes(main_js.read_bytes())
            log.append(f"backup: {backup.name}")
        main_js.write_text(text, encoding="utf-8")
        log.append("main.js patched: PRACTICCY_JS registered in UI_SCRIPTS")
    else:
        log.append("main.js already registered (idempotent)")
    return log


def launch_game(install_root: Path):
    exe = install_root / "openVaim.exe"
    if not exe.is_file():
        raise RuntimeError(f"openVaim.exe not found in {install_root}")
    subprocess.Popen([str(exe)], cwd=str(install_root), close_fds=True)
    return exe


def kill_game():
    if not IS_WIN:
        return
    for name in ("openVaim.exe", "aimval-engine.exe"):
        subprocess.run(["taskkill", "/F", "/T", "/IM", name],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.2)



def extract_source(install_root: Path, zip_path: Path) -> str:
    """Zip the install tree (code + assets) to zip_path. Skips downloaded
    multi-GB content and compiled binaries; manifest inside the zip lists skips."""
    import zipfile
    resources = install_root / "resources"
    if not resources.is_dir():
        raise RuntimeError(f"resources folder not found at {install_root}")
    skip_dirs = {"site/aim-maps", "site/aim-viewmodel", "native/assets-local"}
    items, skipped = [], []
    for dirpath, dirnames, filenames in os.walk(resources):
        rel = Path(dirpath).relative_to(resources).as_posix()
        keep = []
        for d in dirnames:
            r = d if rel == "." else f"{rel}/{d}"
            if r in skip_dirs:
                skipped.append(r + "/ (downloaded content)")
            else:
                keep.append(d)
        dirnames[:] = keep
        for fn in filenames:
            fp = Path(dirpath) / fn
            rp = fp.relative_to(resources).as_posix()
            if fn.lower() == "node.exe" or fp.suffix.lower() == ".exe" or fp.stat().st_size > 512 * 1024 * 1024:
                skipped.append(rp)
                continue
            items.append((fp, rp))
    manifest = (
        "openVaim / SkitLauncher - extracted install tree\n"
        f"Generated by THE PRACTICCY Loader from: {install_root}\n\n"
        "WHAT IS SOURCE (readable)\n"
        "- resources/app/*.js, *.cjs, *.mjs : game main-process source\n"
        "- resources/site/local/*.mjs     : game modules (bridges, bots, screens)\n"
        "- *.html / *.css / *.json        : page assets and data\n\n"
        "WHAT IS BUNDLED (minified build output, included as-is)\n"
        "- resources/site/next/js/*.js, resources/site/_assets/**, resources/base/**\n\n"
        "NOT INCLUDED (see list below)\n"
        "- Downloaded content (site/aim-maps, site/aim-viewmodel, native/assets-local): fetched from upstream release packs on first start.\n"
        "- Compiled binaries (*.exe, node.exe): engine C++ source lives in the GitHub repo (native/):\n"
        "  https://github.com/nananqj96-cloud/SkitLauncher\n"
        "- Oversized files over 512 MB.\n\n"
        f"Files in zip: {len(items) + 1}\nSkipped: {len(skipped)}\n"
        + "".join(f"  SKIP {s}\n" for s in skipped)
    )
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("SOURCE-MANIFEST.txt", manifest)
        for fp, rp in items:
            z.write(fp, rp)
    return (f"Source ZIP written: {len(items) + 1} files ({zip_path.stat().st_size / 1048576:.1f} MB), "
            f"{len(skipped)} skipped (see SOURCE-MANIFEST.txt) -> {zip_path}")


# --------------------------------------------------------------------------
# Global hotkey hook: Right Shift (and F9) toggle GUI visibility.
# --------------------------------------------------------------------------

VK_RSHIFT = 0xA1
VK_F9 = 0x78
WM_KEYDOWN = 0x0100
WM_KEYUP = 0x0101
WH_KEYBOARD_LL = 13


class _KBDLLHOOKSTRUCT(ctypes.Structure):
    _fields_ = [
        ("vkCode", ctypes.c_uint32), ("scanCode", ctypes.c_uint32),
        ("flags", ctypes.c_uint32), ("time", ctypes.c_uint32),
        ("dwExtraInfo", ctypes.c_uint64),
    ]


class HotkeyHook(threading.Thread):
    def __init__(self, on_toggle):
        super().__init__(daemon=True)
        self.on_toggle = on_toggle
        self._hook = None
        self._down = set()
        self.ok = False

    def run(self):
        if not IS_WIN:
            return
        user32 = ctypes.windll.user32
        kernel32 = ctypes.windll.kernel32
        HOOKPROC = ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_int, ctypes.c_size_t, ctypes.c_ssize_t)

        def proc(ncode, wparam, lparam):
            if ncode == 0:
                kb = ctypes.cast(lparam, ctypes.POINTER(_KBDLLHOOKSTRUCT)).contents
                if kb.vkCode in (VK_RSHIFT, VK_F9):
                    if wparam == WM_KEYDOWN and kb.vkCode not in self._down:
                        self._down.add(kb.vkCode)
                        self.on_toggle()
                    elif wparam == WM_KEYUP:
                        self._down.discard(kb.vkCode)
            return user32.CallNextHookEx(self._hook, ncode, wparam, lparam)

        self._proc = HOOKPROC(proc)  # keep alive for the thread's lifetime
        self._hook = user32.SetWindowsHookExW(WH_KEYBOARD_LL, self._proc, kernel32.GetModuleHandleW(None), 0)
        self.ok = bool(self._hook)
        msg = ctypes.wintypes.MSG() if hasattr(ctypes, "wintypes") else None
        # Minimal MSG struct via ctypes: use a buffer, GetMessageW fills it.
        buf = ctypes.create_unicode_buffer(512)
        while user32.GetMessageW(buf, None, 0, 0) > 0:
            user32.TranslateMessage(buf)
            user32.DispatchMessageW(buf)


# --------------------------------------------------------------------------
# GUI
# --------------------------------------------------------------------------

def run_gui():
    import tkinter as tk
    from tkinter import filedialog, messagebox

    if IS_WIN:
        try:
            ctypes.windll.kernel32.FreeConsole()  # no console window at all
        except Exception:
            pass

    cfg = load_config()
    root = tk.Tk()
    root.title("PRACTICCY Loader")
    root.configure(bg="#0f1319")
    root.resizable(False, False)
    try:
        root.attributes("-topmost", True)
    except Exception:
        pass

    visible = {"v": True}
    events: "queue.Queue[str]" = queue.Queue()

    def toggle_visibility():
        if visible["v"]:
            root.withdraw()  # completely hidden: no window, no taskbar button
            visible["v"] = False
        else:
            root.deiconify()
            root.lift()
            root.focus_force()
            visible["v"] = True

    hook = HotkeyHook(lambda: events.put("toggle"))
    hook.start()

    fg = "#e8ecf3"
    dim = "#8b95a7"
    accent = "#ffd23f"

    title = tk.Label(root, text="THE PRACTICCY", bg="#0f1319", fg=accent,
                     font=("Segoe UI", 16, "bold"))
    title.pack(padx=16, pady=(12, 0), anchor="w")
    status_proc = tk.Label(root, text="Game: …", bg="#0f1319", fg=fg, font=("Segoe UI", 10))
    status_proc.pack(padx=16, anchor="w")
    status_inst = tk.Label(root, text="Install: …", bg="#0f1319", fg=dim, font=("Segoe UI", 9), wraplength=400)
    status_inst.pack(padx=16, anchor="w")

    silent_var = tk.BooleanVar(value=bool(cfg.get("silent_default", True)))
    allies_var = tk.BooleanVar(value=bool(cfg.get("allies_default", True)))
    esp_var = tk.BooleanVar(value=bool(cfg.get("esp_default", True)))
    for var, text in ((silent_var, "Silent aim ON at game start"),
                      (esp_var, "ESP overlay ON (web rounds)"),
                      (allies_var, "Allied bots fire (CPU Bots scenario)")):
        tk.Checkbutton(root, text=text, variable=var, bg="#0f1319", fg=fg,
                       activebackground="#0f1319", activeforeground=fg,
                       selectcolor="#0f1319", font=("Segoe UI", 10)).pack(padx=16, anchor="w")

    btn_row = tk.Frame(root, bg="#0f1319")
    btn_row.pack(padx=16, pady=10, fill="x")

    def styled_button(parent, text, cmd):
        b = tk.Button(parent, text=text, command=cmd, bg="#1c2432", fg=fg,
                      activebackground="#2a3648", activeforeground=fg,
                      relief="flat", padx=10, pady=6, font=("Segoe UI", 10))
        b.pack(side="left", padx=(0, 8))
        return b

    log_box = tk.Label(root, text="", bg="#0f1319", fg=dim, font=("Segoe UI", 9), wraplength=410, justify="left")
    log_box.pack(padx=16, anchor="w")

    chosen = {"root": cfg.get("install_root")}

    def refresh_status():
        procs = find_game_processes()
        status_proc.config(text=f"Game: {'RUNNING' if procs else 'not running'}"
                                + (f"  ({', '.join(n for _p, n, _x in procs)})" if procs else ""))
        _app, inst_root = resolve_app_dir(chosen["root"])
        status_inst.config(text=f"Install: {inst_root}" if inst_root and (_app or chosen["root"]) else "Install: not found — use Choose folder")
        return _app, inst_root

    def do_inject(restart_after=False):
        app_dir, inst_root = resolve_app_dir(chosen["root"])
        if not app_dir:
            messagebox.showwarning("PRACTICCY Loader", "Game install not found.\nUse “Choose folder” and pick the folder containing openVaim.exe.")
            return
        cfg.update(silent_default=silent_var.get(), allies_default=allies_var.get(), esp_default=esp_var.get(), install_root=str(inst_root))
        save_config(cfg)
        try:
            lines = inject(app_dir, silent_var.get(), allies_var.get(), esp_var.get())
        except Exception as e:
            messagebox.showerror("PRACTICCY Loader", f"Inject failed:\n{e}")
            return
        log_box.config(text="\n".join(lines[-4:]))
        if restart_after:
            kill_game()
            try:
                launch_game(Path(inst_root))
                log_box.config(text=log_box.cget("text") + "\nGame restarted — payload live.")
            except Exception as e:
                messagebox.showerror("PRACTICCY Loader", f"Launch failed:\n{e}")

    def do_launch():
        _app, inst_root = resolve_app_dir(chosen["root"])
        if not inst_root:
            messagebox.showwarning("PRACTICCY Loader", "Install not found.")
            return
        try:
            launch_game(Path(inst_root))
        except Exception as e:
            messagebox.showerror("PRACTICCY Loader", str(e))

    def choose_folder():
        picked = filedialog.askdirectory(title="Choose the folder containing openVaim.exe")
        if picked:
            chosen["root"] = picked
            refresh_status()

    styled_button(btn_row, "Inject", lambda: do_inject(False)).pack_configure(padx=(0, 8))
    styled_button(btn_row, "Inject + Restart", lambda: do_inject(True))
    styled_button(btn_row, "Launch", do_launch)
    row2 = tk.Frame(root, bg="#0f1319")
    row2.pack(padx=16, pady=(0, 6), fill="x")
    def do_extract_source():
        _app, inst_root = resolve_app_dir(chosen["root"])
        if not inst_root or not (Path(inst_root) / "resources").is_dir():
            messagebox.showwarning("PRACTICCY Loader", "Game install not found. Install SkitLauncher first.")
            return
        dest = filedialog.asksaveasfilename(title="Save full source ZIP", defaultextension=".zip",
                                            initialfile="openvaim-source.zip",
                                            filetypes=[("ZIP archive", "*.zip"), ("All files", "*.*")])
        if not dest:
            return
        try:
            line = extract_source(Path(inst_root), Path(dest))
        except Exception as e:
            messagebox.showerror("PRACTICCY Loader", f"Extract failed:\n{e}")
            return
        log_box.config(text=line)
        messagebox.showinfo("PRACTICCY Loader", line)

    styled_button(row2, "Choose folder…", choose_folder)
    styled_button(row2, "Extract Source ZIP…", do_extract_source)

    def quit_all():
        cfg.update(silent_default=silent_var.get(), allies_default=allies_var.get(), esp_default=esp_var.get())
        save_config(cfg)
        root.destroy()
        os._exit(0)

    styled_button(row2, "Quit loader", quit_all)
    tk.Label(root, text="Right Shift = hide/show this window completely (F9 too).\nIn game, Right Shift toggles THE PRACTICCY pill.\nClose (X) hides — use Quit loader to exit.",
             bg="#0f1319", fg=dim, font=("Segoe UI", 9), justify="left").pack(padx=16, pady=(4, 12), anchor="w")

    root.protocol("WM_DELETE_WINDOW", toggle_visibility)  # X hides, never quits

    def poll():
        try:
            while True:
                events.get_nowait()
                toggle_visibility()
        except queue.Empty:
            pass
        refresh_status()
        root.after(120, poll)

    refresh_status()
    if not hook.ok and IS_WIN:
        log_box.config(text="Warning: hotkey hook failed to install (Windows may need pythonw allowed). GUI buttons still work.")
    root.after(120, poll)
    root.mainloop()


def main():
    ap = argparse.ArgumentParser(description="THE PRACTICCY Loader — silent-aim injector for SkitLauncher")
    ap.add_argument("--inject", action="store_true", help="inject payload into the install (no GUI)")
    ap.add_argument("--launch", action="store_true")
    ap.add_argument("--restart", action="store_true", help="kill game, inject, relaunch")
    ap.add_argument("--status", action="store_true", help="print game/install status")
    ap.add_argument("--install", default=None, help="install folder (contains openVaim.exe) or resources\\app")
    ap.add_argument("--silent-default", choices=("on", "off"), default=None)
    ap.add_argument("--allies", choices=("on", "off"), default=None)
    ap.add_argument("--esp", choices=("on", "off"), default=None)
    ap.add_argument("--extract-source", default=None, metavar="ZIP", help="zip the install source tree to ZIP (no GUI)")
    args = ap.parse_args()

    cfg = load_config()
    silent_default = (args.silent_default != "off") if args.silent_default else bool(cfg.get("silent_default", True))
    allies_default = (args.allies != "off") if args.allies else bool(cfg.get("allies_default", True))
    esp_default = (args.esp != "off") if args.esp else bool(cfg.get("esp_default", True))

    if args.extract_source:
        _app, inst_root = resolve_app_dir(args.install)
        if not inst_root or not (Path(inst_root) / "resources").is_dir():
            print("ERROR: game install not found (looked in process, registry, default folder). Use --install DIR.", file=sys.stderr)
            return 2
        try:
            print(extract_source(Path(inst_root), Path(args.extract_source)))
        except Exception as e:
            print(f"ERROR: {e}", file=sys.stderr)
            return 2
        return 0

    if args.status or not (args.inject or args.launch or args.restart):
        if args.status:
            procs = find_game_processes()
            app_dir, inst_root = resolve_app_dir(args.install)
            print(f"game processes: {procs if procs else 'none'}")
            print(f"install root: {inst_root}")
            print(f"app dir: {app_dir}")
            if app_dir and (app_dir / "main.js").is_file():
                registered = "PRACTICCY_JS" in (app_dir / "main.js").read_text(encoding="utf-8", errors="replace")
                print(f"practicy registered in main.js: {registered}")
                print(f"payload present: {(app_dir / 'practiccy-toggle.js').is_file()}")
            return 0

    if args.restart:
        kill_game()
    if args.inject or args.restart:
        app_dir, inst_root = resolve_app_dir(args.install)
        if not app_dir:
            print("ERROR: game install not found (looked in process, registry, default folder). Use --install DIR.", file=sys.stderr)
            return 2
        cfg.update(silent_default=silent_default, allies_default=allies_default, esp_default=esp_default, install_root=str(inst_root))
        save_config(cfg)
        for line in inject(app_dir, silent_default, allies_default, esp_default):
            print(line)
        print("Injected. Restart the game if it is running (payload loads at game start).")
    if args.launch or args.restart:
        _app, inst_root = resolve_app_dir(args.install)
        if not inst_root:
            print("ERROR: install not found.", file=sys.stderr)
            return 2
        launch_game(Path(inst_root))
        print(f"Launched {inst_root}\\openVaim.exe")
    if not (args.inject or args.launch or args.restart):
        run_gui()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
