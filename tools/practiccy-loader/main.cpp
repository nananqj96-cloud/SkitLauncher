// THE PRACTICCY Loader — fancy loader for SkitLauncher (openVaim) installs.
// Win32, no dependencies, static runtime (/MT): runs anywhere, no console window.
// Flow: LOGIN (any username/password accepted) -> PRODUCT (openVaim) -> LOAD
// (progress + real injection) -> FEATURES panel (Silent Aim / ESP / Allies Fire,
// applied by injecting the payload into the game install; restart to apply).
// Right Shift (or F9) completely hides/shows this window on every screen —
// no window, no taskbar button while hidden. In game, Right Shift toggles
// THE PRACTICCY pill. Silent aim/ESP run through the game's own mod hooks
// (payload in resources\app, same mechanism as the built-in pill).
#include <windows.h>
#include <tlhelp32.h>
#include <commdlg.h>
#include <commctrl.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <utility>
#include <algorithm>
#include <cwctype>

namespace fs = std::filesystem;

static const wchar_t* kClass = L"PracticcyLoaderWindow";
static const UINT_PTR kTimerStatus = 1, kTimerLoad = 2, kTimerLogin = 3;
static const UINT WM_APP_TOGGLE = WM_APP + 10;

enum Screen { SCR_LOGIN = 0, SCR_PRODUCT = 1, SCR_MAIN = 2 };
enum CtrlId {
    IDC_TITLE = 100, IDC_LOGIN_SUB, IDC_USER, IDC_PASS, IDC_BTN_LOGIN, IDC_LOGIN_STATUS,
    IDC_PROD_TITLE, IDC_PROD_CARD1, IDC_PROD_NAME, IDC_PROD_STATUS, IDC_PROD_DESC,
    IDC_PROD_CARD2, IDC_PROD_SOON, IDC_BTN_LOAD, IDC_PROGRESS, IDC_LOAD_STATUS, IDC_BTN_LOGOUT_P,
    IDC_MAIN_TITLE, IDC_BTN_LOGOUT_M, IDC_CHK_SILENT, IDC_CHK_ESP, IDC_CHK_ALLIES,
    IDC_STATUS_PROC, IDC_STATUS_INST, IDC_BTN_RESTART, IDC_BTN_LAUNCH, IDC_BTN_BACK, IDC_BTN_QUIT, IDC_BTN_CHOOSE, IDC_BTN_INJECT, IDC_BTN_EXTRACT,
    IDC_LOG, IDC_HINT
};

static HWND g_hwnd = nullptr;
static HWND g_statusProc = nullptr, g_statusInst = nullptr, g_log = nullptr;
static HWND g_chkSilent = nullptr, g_chkEsp = nullptr, g_chkAllies = nullptr;
static HWND g_userEdit = nullptr, g_passEdit = nullptr, g_loginStatus = nullptr;
static HWND g_progress = nullptr, g_loadStatus = nullptr, g_btnLoad = nullptr, g_btnLogin = nullptr;
static HHOOK g_hook = nullptr;
static bool g_downShift = false, g_downF9 = false, g_visible = true;
static HBRUSH g_brushDark = nullptr;
static HFONT g_fontTitle = nullptr, g_fontHead = nullptr, g_fontBody = nullptr, g_fontSmall = nullptr, g_fontBtn = nullptr;
static std::wstring g_logText, g_username;
static fs::path g_iniPath, g_installRoot, g_appDir;
static bool g_cfgSilent = true, g_cfgEsp = true, g_cfgAllies = true;
static int g_loadStep = 0;
static std::vector<std::pair<HWND, int>> g_screenCtrls;

static const char* kPayload = R"JS(// THE PRACTICCY (SkitLauncher mod): silent aim toggle on Right Shift.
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
})();)JS";

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static std::string ReadAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return {};
    in.seekg(0, std::ios::end);
    std::streampos end = in.tellg();
    if (end < 0) return {};
    in.seekg(0, std::ios::beg);
    std::string s(static_cast<size_t>(end), '\0');
    if (!s.empty()) in.read(&s[0], static_cast<std::streamsize>(s.size()));
    return s;
}

static bool WriteAll(const fs::path& p, const std::string& data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return out.good();
}

static bool Contains(const std::string& hay, const std::string& needle) {
    return hay.find(needle) != std::string::npos;
}

static bool ReplaceOnce(std::string& s, const std::string& from, const std::string& to) {
    size_t pos = s.find(from);
    if (pos == std::string::npos) return false;
    s.replace(pos, from.size(), to);
    return true;
}

static std::wstring Lower(const std::wstring& s) {
    std::wstring out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    return out;
}

static std::string RenderPayload(bool silentDefault, bool alliesDefault, bool espDefault) {
    std::string js = kPayload;
    if (silentDefault)
        ReplaceOnce(js, "window.__aimPracticcyOn = false;", "window.__aimPracticcyOn = true; paint(true);");
    if (espDefault)
        ReplaceOnce(js, "window.__aimEspOn = false;", "window.__aimEspOn = true;");
    ReplaceOnce(js, "window.__aimCpuAlliesFire = alliesOn;",
                std::string("alliesOn = ") + (alliesDefault ? "true" : "false") + "; window.__aimCpuAlliesFire = alliesOn;");
    return js;
}

static void Log(const std::wstring& line) {
    g_logText += line + L"\r\n";
    if (g_logText.size() > 4000) g_logText.erase(0, g_logText.size() - 4000);
    if (g_log) {
        SetWindowTextW(g_log, g_logText.c_str());
        SendMessageW(g_log, EM_SETSEL, static_cast<WPARAM>(g_logText.size()), static_cast<LPARAM>(g_logText.size()));
        SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
    }
}

// ---------------------------------------------------------------------------
// Process / install discovery
// ---------------------------------------------------------------------------
struct ProcInfo { DWORD pid; std::wstring exe; fs::path path; };

#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif

static fs::path ProcessPath(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return {};
    std::vector<wchar_t> buf(32768);
    DWORD size = static_cast<DWORD>(buf.size());
    std::wstring path;
    if (QueryFullProcessImageNameW(h, 0, buf.data(), &size)) path.assign(buf.data(), size);
    CloseHandle(h);
    return fs::path(path);
}

static std::vector<ProcInfo> FindGameProcesses() {
    std::vector<ProcInfo> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            std::wstring name = Lower(entry.szExeFile);
            if (name == L"openvaim.exe" || name == L"aimval-engine.exe") {
                ProcInfo pi;
                pi.pid = entry.th32ProcessID;
                pi.exe = entry.szExeFile;
                pi.path = ProcessPath(entry.th32ProcessID);
                out.push_back(pi);
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return out;
}

static fs::path RegistryInstallRoot() {
    const HKEY hives[2] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    const wchar_t* subs[2] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall"
    };
    for (HKEY hive : hives) {
        for (const wchar_t* sub : subs) {
            HKEY base = nullptr;
            if (RegOpenKeyExW(hive, sub, 0, KEY_READ, &base) != ERROR_SUCCESS) continue;
            fs::path found;
            for (DWORD i = 0;; ++i) {
                wchar_t nameBuf[512];
                DWORD nameLen = static_cast<DWORD>(sizeof(nameBuf) / sizeof(nameBuf[0]));
                LONG rc = RegEnumKeyExW(base, i, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr);
                if (rc != ERROR_SUCCESS) break;
                HKEY key = nullptr;
                if (RegOpenKeyExW(base, nameBuf, 0, KEY_READ, &key) != ERROR_SUCCESS) continue;
                wchar_t disp[512] = {};
                wchar_t loc[1024] = {};
                DWORD dispBytes = sizeof(disp), locBytes = sizeof(loc);
                bool okDisp = RegQueryValueExW(key, L"DisplayName", nullptr, nullptr, reinterpret_cast<LPBYTE>(disp), &dispBytes) == ERROR_SUCCESS;
                bool okLoc = RegQueryValueExW(key, L"InstallLocation", nullptr, nullptr, reinterpret_cast<LPBYTE>(loc), &locBytes) == ERROR_SUCCESS;
                RegCloseKey(key);
                if (okDisp && okLoc && Lower(disp).find(L"openvaim") != std::wstring::npos && loc[0]) {
                    found = fs::path(loc);
                    break;
                }
            }
            RegCloseKey(base);
            if (!found.empty()) return found;
        }
    }
    return {};
}

static bool IsAppDir(const fs::path& cand, fs::path& appDirOut) {
    std::error_code ec;
    if (fs::is_regular_file(cand / L"resources" / L"app" / L"main.js", ec)) {
        appDirOut = cand / L"resources" / L"app";
        return true;
    }
    if (fs::is_regular_file(cand / L"main.js", ec) && fs::is_regular_file(cand / L"aim-core.js", ec)) {
        appDirOut = cand;
        return true;
    }
    return false;
}

static bool ResolveInstall(const fs::path& explicitRoot) {
    std::vector<fs::path> candidates;
    if (!explicitRoot.empty()) candidates.push_back(explicitRoot);
    if (!g_installRoot.empty()) candidates.push_back(g_installRoot);
    for (const auto& pi : FindGameProcesses()) {
        if (pi.path.empty()) continue;
        fs::path dir = pi.path.parent_path();
        if (Lower(pi.path.filename().wstring()) == L"openvaim.exe") candidates.push_back(dir);
        else candidates.push_back(dir.parent_path().parent_path());
    }
    fs::path reg = RegistryInstallRoot();
    if (!reg.empty()) candidates.push_back(reg);
    wchar_t local[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) {
        candidates.push_back(fs::path(local) / L"Programs" / L"openVaim");
    }
    for (const auto& cand : candidates) {
        fs::path appDir;
        if (IsAppDir(cand, appDir)) {
            g_installRoot = cand;
            g_appDir = appDir;
            return true;
        }
    }
    if (!candidates.empty()) g_installRoot = candidates[0];
    g_appDir.clear();
    return false;
}

// ---------------------------------------------------------------------------
// Config (ini next to the exe)
// ---------------------------------------------------------------------------
static void LoadConfig() {
    wchar_t buf[1024] = {};
    std::wstring ini = g_iniPath.wstring();
    if (GetPrivateProfileStringW(L"settings", L"install", L"", buf, 1024, ini.c_str()) && buf[0])
        g_installRoot = fs::path(buf);
    if (GetPrivateProfileStringW(L"settings", L"username", L"", buf, 1024, ini.c_str()))
        g_username = buf;
    g_cfgSilent = GetPrivateProfileIntW(L"settings", L"silent", 1, ini.c_str()) != 0;
    g_cfgEsp = GetPrivateProfileIntW(L"settings", L"esp", 1, ini.c_str()) != 0;
    g_cfgAllies = GetPrivateProfileIntW(L"settings", L"allies", 1, ini.c_str()) != 0;
}

static void SaveConfig() {
    std::wstring ini = g_iniPath.wstring();
    if (!g_installRoot.empty())
        WritePrivateProfileStringW(L"settings", L"install", g_installRoot.wstring().c_str(), ini.c_str());
    if (!g_username.empty())
        WritePrivateProfileStringW(L"settings", L"username", g_username.c_str(), ini.c_str());
    WritePrivateProfileStringW(L"settings", L"silent", g_cfgSilent ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"settings", L"esp", g_cfgEsp ? L"1" : L"0", ini.c_str());
    WritePrivateProfileStringW(L"settings", L"allies", g_cfgAllies ? L"1" : L"0", ini.c_str());
}

// ---------------------------------------------------------------------------
// Injection
// ---------------------------------------------------------------------------
static bool Inject(bool silentDefault, bool alliesDefault, bool espDefault, std::wstring& err) {
    fs::path mainJs = g_appDir / L"main.js";
    std::string text = ReadAll(mainJs);
    if (text.empty()) { err = L"Cannot read " + mainJs.wstring(); return false; }

    fs::path payloadPath = g_appDir / L"practiccy-toggle.js";
    std::string payload = RenderPayload(silentDefault, alliesDefault, espDefault);
    std::error_code ec;
    if (fs::is_regular_file(payloadPath, ec)) {
        std::string cur = ReadAll(payloadPath);
        if (cur != payload) {
            fs::path bak = payloadPath;
            bak += L".pre-practiccy.bak";
            if (!fs::exists(bak, ec)) fs::copy_file(payloadPath, bak, ec);
            Log(L"Backed up existing practiccy-toggle.js");
        }
    }
    if (!WriteAll(payloadPath, payload)) { err = L"Cannot write " + payloadPath.wstring(); return false; }
    Log(std::wstring(L"Payload written (silent ") + (silentDefault ? L"ON" : L"OFF") +
        L", ESP " + (espDefault ? L"ON" : L"OFF") + L", allies " + (alliesDefault ? L"ON" : L"OFF") + L")");

    if (!Contains(text, "PRACTICCY_JS")) {
        const std::string anchorConst = "const ADVANCED_TRACERS_JS = fs.readFileSync(path.join(__dirname, \"advanced-tracers.js\"), \"utf-8\");";
        const std::string addConst = "\nconst PRACTICCY_JS = fs.readFileSync(path.join(__dirname, \"practiccy-toggle.js\"), \"utf-8\");";
        if (!ReplaceOnce(text, anchorConst, anchorConst + addConst)) {
            err = L"main.js anchor (ADVANCED_TRACERS_JS) not found — unexpected game version";
            return false;
        }
        const std::string anchorUi = "const UI_SCRIPTS = [";
        if (!ReplaceOnce(text, anchorUi, anchorUi + "\n  [\"THE PRACTICCY\", PRACTICCY_JS],")) {
            err = L"main.js anchor (UI_SCRIPTS) not found — unexpected game version";
            return false;
        }
        fs::path backup = g_appDir / L"main.js.pre-practiccy.bak";
        if (!fs::exists(backup, ec)) {
            fs::copy_file(mainJs, backup, ec);
            Log(L"Backup: main.js.pre-practiccy.bak");
        }
        if (!WriteAll(mainJs, text)) { err = L"Cannot write " + mainJs.wstring(); return false; }
        Log(L"main.js patched: THE PRACTICCY registered");
    } else {
        Log(L"main.js already registered (payload refreshed)");
    }
    return true;
}

static void KillGame() {
    for (const auto& pi : FindGameProcesses()) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pi.pid);
        if (h) { TerminateProcess(h, 1); CloseHandle(h); }
    }
    Sleep(1200);
}

static bool LaunchGame(std::wstring& err) {
    fs::path exe = g_installRoot / L"openVaim.exe";
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                             g_installRoot.wstring().c_str(), &si, &pi);
    if (!ok) { err = L"Launch failed (Windows error " + std::to_wstring(GetLastError()) + L")"; return false; }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// ---------------------------------------------------------------------------
// Hotkey hook: Right Shift / F9 toggles visibility completely.
// ---------------------------------------------------------------------------
static LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        auto* kb = reinterpret_cast<KBDLLHOOKSTRUCT*>(lParam);
        if (kb->vkCode == VK_RSHIFT) {
            if (wParam == WM_KEYDOWN && !g_downShift) {
                g_downShift = true;
                PostMessageW(g_hwnd, WM_APP_TOGGLE, 0, 0);
            } else if (wParam == WM_KEYUP) {
                g_downShift = false;
            }
        } else if (kb->vkCode == VK_F9) {
            if (wParam == WM_KEYDOWN && !g_downF9) {
                g_downF9 = true;
                PostMessageW(g_hwnd, WM_APP_TOGGLE, 0, 0);
            } else if (wParam == WM_KEYUP) {
                g_downF9 = false;
            }
        }
    }
    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}


static void ReadChecks(); // defined in the GUI section below

// ---------------------------------------------------------------------------
// Source dump: zip the install tree (code + assets) to a chosen file.
// Skips downloaded multi-GB content and compiled binaries; the zip's
// SOURCE-MANIFEST.txt explains every skip. Store-only ZIP (no compression
// lib needed), UTF-8 names.
// ---------------------------------------------------------------------------
static uint32_t Crc32Update(const unsigned char* data, size_t len, uint32_t crc) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        init = true;
    }
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

static std::string ToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(need > 0 ? need : 0), '\0');
    if (need > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), need, nullptr, nullptr);
    return s;
}

static void Put16(std::ofstream& o, uint16_t v) {
    char b[2] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF)};
    o.write(b, 2);
}
static void Put32(std::ofstream& o, uint32_t v) {
    char b[4] = {static_cast<char>(v & 0xFF), static_cast<char>((v >> 8) & 0xFF),
                 static_cast<char>((v >> 16) & 0xFF), static_cast<char>((v >> 24) & 0xFF)};
    o.write(b, 4);
}

struct ZipEntryInfo {
    std::string name;
    uint32_t crc = 0, size = 0, offset = 0, dosTime = 0, dosDate = 0;
};

static void DosNow(uint32_t& dosTime, uint32_t& dosDate) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    dosTime = static_cast<uint32_t>((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    dosDate = static_cast<uint32_t>(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);
}

static bool ExtractSourceZip(const fs::path& installRoot, const fs::path& zipPath, std::wstring& summary) {
    fs::path resources = installRoot / L"resources";
    std::error_code ec;
    if (!fs::is_directory(resources, ec)) {
        summary = L"resources folder not found at " + installRoot.wstring();
        return false;
    }
    struct Item { fs::path full; std::string rel; std::wstring relWide; };
    std::vector<Item> items;
    std::vector<std::string> skipped;
    for (auto it = fs::recursive_directory_iterator(resources, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path p = it->path();
        fs::path relPath = fs::relative(p, resources, ec);
        if (ec) continue;
        if (it->is_directory(ec)) {
            std::wstring r = Lower(relPath.wstring());
            if (r == L"site\\aim-maps" || r == L"site\\aim-viewmodel" || r == L"native\\assets-local") {
                skipped.push_back(ToUtf8(relPath.wstring()) + "/ (downloaded content, fetched on first start)");
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        std::wstring fname = Lower(p.filename().wstring());
        uint64_t sz = fs::file_size(p, ec);
        std::string relUtf8 = ToUtf8(relPath.wstring());
        if (fname == L"node.exe") { skipped.push_back(relUtf8 + " (runtime binary)"); continue; }
        if (p.extension() == L".exe") { skipped.push_back(relUtf8 + " (compiled binary; C++ source is in the GitHub repo)"); continue; }
        if (sz > 512ull * 1024 * 1024) { skipped.push_back(relUtf8 + " (oversized file skipped)"); continue; }
        items.push_back({p, relUtf8, relPath.wstring()});
    }
    if (items.size() + 1 > 65535) {
        summary = L"Too many files to zip (" + std::to_wstring(items.size()) + L").";
        return false;
    }
    std::string manifest;
    manifest += "openVaim / SkitLauncher - extracted install tree\n";
    manifest += "Generated by THE PRACTICCY Loader from: " + ToUtf8(installRoot.wstring()) + "\n\n";
    manifest += "WHAT IS SOURCE (readable)\n";
    manifest += "- resources/app/*.js, *.cjs, *.mjs : game main-process source\n";
    manifest += "- resources/site/local/*.mjs     : game modules (bridges, bots, screens)\n";
    manifest += "- *.html / *.css / *.json        : page assets and data\n\n";
    manifest += "WHAT IS BUNDLED (minified build output, included as-is)\n";
    manifest += "- resources/site/next/js/*.js, resources/site/_assets/**, resources/base/**\n\n";
    manifest += "NOT INCLUDED (see list below)\n";
    manifest += "- Downloaded content (site/aim-maps, site/aim-viewmodel, native/assets-local): fetched from upstream release packs on first start.\n";
    manifest += "- Compiled binaries (*.exe, node.exe): engine C++ source lives in the GitHub repo (native/):\n";
    manifest += "  https://github.com/nananqj96-cloud/SkitLauncher\n";
    manifest += "- Oversized files over 512 MB.\n\n";
    manifest += "Files in zip: " + std::to_string(items.size() + 1) + "\n";
    manifest += "Skipped: " + std::to_string(skipped.size()) + "\n";
    for (const auto& sk : skipped) manifest += "  SKIP " + sk + "\n";

    std::ofstream out(zipPath, std::ios::binary | std::ios::trunc);
    if (!out) { summary = L"Cannot create " + zipPath.wstring(); return false; }
    std::vector<ZipEntryInfo> entries;
    auto writeEntry = [&](const std::string& name, const fs::path* filePath, const std::string* dataPtr) -> bool {
        ZipEntryInfo e;
        e.name = name;
        DosNow(e.dosTime, e.dosDate);
        e.offset = static_cast<uint32_t>(out.tellp());
        uint32_t crc = 0xFFFFFFFFu;
        uint64_t total = 0;
        char buf[65536];
        if (dataPtr) {
            crc = Crc32Update(reinterpret_cast<const unsigned char*>(dataPtr->data()), dataPtr->size(), crc);
            total = dataPtr->size();
        } else {
            std::ifstream in(*filePath, std::ios::binary);
            if (!in) return false;
            while (in) {
                in.read(buf, sizeof(buf));
                std::streamsize n = in.gcount();
                if (n <= 0) break;
                crc = Crc32Update(reinterpret_cast<unsigned char*>(buf), static_cast<size_t>(n), crc);
                total += static_cast<uint64_t>(n);
            }
            if (total > 0xFFFFFFFFull) return false;
            in.clear();
            in.seekg(0, std::ios::beg);
        }
        e.size = static_cast<uint32_t>(total);
        e.crc = crc ^ 0xFFFFFFFFu;
        Put32(out, 0x04034b50u); Put16(out, 20); Put16(out, 0x0800); Put16(out, 0);
        Put16(out, static_cast<uint16_t>(e.dosTime)); Put16(out, static_cast<uint16_t>(e.dosDate));
        Put32(out, e.crc); Put32(out, e.size); Put32(out, e.size);
        Put16(out, static_cast<uint16_t>(name.size())); Put16(out, 0);
        out.write(name.data(), name.size());
        if (dataPtr) {
            out.write(dataPtr->data(), dataPtr->size());
        } else {
            std::ifstream in(*filePath, std::ios::binary);
            if (!in) return false;
            while (in) {
                in.read(buf, sizeof(buf));
                std::streamsize n = in.gcount();
                if (n <= 0) break;
                out.write(buf, n);
            }
        }
        entries.push_back(e);
        return out.good();
    };

    if (!writeEntry("SOURCE-MANIFEST.txt", nullptr, &manifest)) { summary = L"Write failed (manifest)."; return false; }
    for (const auto& it : items) {
        if (!writeEntry(it.rel, &it.full, nullptr)) {
            summary = L"Write failed at " + it.relWide + L" (file may be locked — close the game and retry).";
            return false;
        }
    }
    std::streampos cdStartPos = out.tellp();
    for (const auto& e : entries) {
        Put32(out, 0x02014b50u); Put16(out, 20); Put16(out, 20); Put16(out, 0x0800); Put16(out, 0);
        Put16(out, static_cast<uint16_t>(e.dosTime)); Put16(out, static_cast<uint16_t>(e.dosDate));
        Put32(out, e.crc); Put32(out, e.size); Put32(out, e.size);
        Put16(out, static_cast<uint16_t>(e.name.size())); Put16(out, 0); Put16(out, 0); Put16(out, 0); Put16(out, 0);
        Put32(out, 0); Put32(out, e.offset);
        out.write(e.name.data(), e.name.size());
    }
    std::streampos cdEndPos = out.tellp();
    Put32(out, 0x06054b50u); Put16(out, 0); Put16(out, 0);
    Put16(out, static_cast<uint16_t>(entries.size())); Put16(out, static_cast<uint16_t>(entries.size()));
    Put32(out, static_cast<uint32_t>(cdEndPos - cdStartPos)); Put32(out, static_cast<uint32_t>(cdStartPos));
    Put16(out, 0);
    out.close();
    uint64_t zipSize = fs::file_size(zipPath, ec);
    summary = L"Source ZIP written: " + std::to_wstring(items.size() + 1) + L" files (" +
              std::to_wstring(zipSize / (1024 * 1024)) + L" MB), " +
              std::to_wstring(skipped.size()) + L" skipped (see SOURCE-MANIFEST.txt).";
    return true;
}

static void DoExtractSource() {
    ReadChecks();
    SaveConfig();
    if (!ResolveInstall(g_installRoot) || g_appDir.empty()) {
        MessageBoxW(g_hwnd, L"Game install not found. Install SkitLauncher first (or use Choose openVaim.exe…).", L"THE PRACTICCY Loader", MB_OK | MB_ICONWARNING);
        return;
    }
    wchar_t fileBuf[32768] = {};
    std::wstring suggested = (g_installRoot / L"openvaim-source.zip").wstring();
    if (suggested.size() < 32000) wcscpy_s(fileBuf, suggested.c_str());
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"ZIP archive\0*.zip\0All files\0*.*\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 32768;
    ofn.lpstrDefExt = L"zip";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrTitle = L"Save full source ZIP";
    if (!GetSaveFileNameW(&ofn)) return;
    Log(L"Extracting source to " + std::wstring(fileBuf) + L" …");
    std::wstring summary;
    bool ok = ExtractSourceZip(g_installRoot, fs::path(fileBuf), summary);
    Log(summary);
    MessageBoxW(g_hwnd, summary.c_str(), L"THE PRACTICCY Loader", ok ? (MB_OK | MB_ICONINFORMATION) : (MB_OK | MB_ICONERROR));
}

// ---------------------------------------------------------------------------
// GUI: LOGIN -> PRODUCT -> MAIN screens, Right Shift hides everything.
// ---------------------------------------------------------------------------
static HWND MkCtrl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h,
                   int id, HWND parent, HFONT font, int screen, bool visible) {
    DWORD s = style | WS_CHILD | (visible ? WS_VISIBLE : 0);
    HWND c = CreateWindowExW(0, cls, text, s, x, y, w, h, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    g_screenCtrls.push_back({c, screen});
    return c;
}

static void ShowScreen(int screen) {
    for (const auto& pr : g_screenCtrls) {
        if (pr.first && pr.second == screen) ShowWindow(pr.first, SW_SHOW);
        else if (pr.first) ShowWindow(pr.first, SW_HIDE);
    }
    if (screen == SCR_MAIN) {
        SendMessageW(g_chkSilent, BM_SETCHECK, g_cfgSilent ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkEsp, BM_SETCHECK, g_cfgEsp ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkAllies, BM_SETCHECK, g_cfgAllies ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

static void RefreshStatus() {
    std::vector<ProcInfo> procs = FindGameProcesses();
    std::wstring t = procs.empty() ? L"Game: not running" : L"Game: RUNNING";
    if (!procs.empty()) {
        t += L"  (";
        for (size_t i = 0; i < procs.size(); ++i) { if (i) t += L", "; t += procs[i].exe; }
        t += L")";
    }
    if (g_statusProc) SetWindowTextW(g_statusProc, t.c_str());
    ResolveInstall(g_installRoot);
    std::wstring inst = g_appDir.empty()
        ? L"Install: not found — use Products → re-LOAD after installing SkitLauncher"
        : L"Install: " + g_installRoot.wstring();
    if (g_statusInst) SetWindowTextW(g_statusInst, inst.c_str());
}

static void ReadChecks() {
    g_cfgSilent = SendMessageW(g_chkSilent, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_cfgEsp = SendMessageW(g_chkEsp, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_cfgAllies = SendMessageW(g_chkAllies, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void DoInject(bool restartAfter) {
    ReadChecks();
    SaveConfig();
    if (!ResolveInstall(g_installRoot) || g_appDir.empty()) {
        MessageBoxW(g_hwnd, L"Game install not found. Install SkitLauncher first, then LOAD again.", L"THE PRACTICCY Loader", MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring err;
    if (!Inject(g_cfgSilent, g_cfgAllies, g_cfgEsp, err)) {
        MessageBoxW(g_hwnd, err.c_str(), L"THE PRACTICCY Loader", MB_OK | MB_ICONERROR);
        return;
    }
    Log(L"Injected. Restart the game if it is running (payload loads at game start).");
    if (restartAfter) {
        KillGame();
        std::wstring lerr;
        if (LaunchGame(lerr)) Log(L"Game restarted — payload is live.");
        else MessageBoxW(g_hwnd, lerr.c_str(), L"THE PRACTICCY Loader", MB_OK | MB_ICONERROR);
    }
    RefreshStatus();
}

static void ChooseExe() {
    wchar_t fileBuf[32768] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"openVaim.exe\0openVaim.exe\0Executable files\0*.exe\0";
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 32768;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    ofn.lpstrTitle = L"Choose openVaim.exe in your game install folder";
    if (GetOpenFileNameW(&ofn)) {
        g_installRoot = fs::path(fileBuf).parent_path();
        SaveConfig();
        RefreshStatus();
        Log(L"Install folder: " + g_installRoot.wstring());
    }
}

static void FinishLoad(bool ok) {
    KillTimer(g_hwnd, kTimerLoad);
    g_loadStep = 0;
    if (g_btnLoad) EnableWindow(g_btnLoad, TRUE);
    if (g_progress) { SendMessageW(g_progress, PBM_SETPOS, 0, 0); ShowWindow(g_progress, SW_HIDE); }
    if (!ok) return;
    ShowScreen(SCR_MAIN);
    Log(L"Loaded openVaim. Toggle features, then Inject (+ Restart if the game is open).");
    RefreshStatus();
}

static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        g_brushDark = CreateSolidBrush(RGB(0x0f, 0x13, 0x19));
        auto mkFont = [](int px, int weight) {
            return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH, L"Segoe UI");
        };
        g_fontTitle = mkFont(26, FW_BOLD);
        g_fontHead = mkFont(17, FW_BOLD);
        g_fontBody = mkFont(15, FW_NORMAL);
        g_fontSmall = mkFont(13, FW_NORMAL);
        g_fontBtn = mkFont(15, FW_BOLD);

        // ---- LOGIN ----
        MkCtrl(L"STATIC", L"THE PRACTICCY", SS_LEFT, 16, 14, 428, 36, IDC_TITLE, hwnd, g_fontTitle, SCR_LOGIN, true);
        MkCtrl(L"STATIC", L"Silent Aim Loader", SS_LEFT, 16, 54, 428, 18, IDC_LOGIN_SUB, hwnd, g_fontBody, SCR_LOGIN, true);
        g_userEdit = MkCtrl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL, 80, 88, 300, 26, IDC_USER, hwnd, g_fontBody, SCR_LOGIN, true);
        g_passEdit = MkCtrl(L"EDIT", L"", WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL, 80, 122, 300, 26, IDC_PASS, hwnd, g_fontBody, SCR_LOGIN, true);
        SendMessageW(g_userEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Username"));
        SendMessageW(g_passEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Password"));
        if (!g_username.empty()) SetWindowTextW(g_userEdit, g_username.c_str());
        g_btnLogin = MkCtrl(L"BUTTON", L"LOGIN", BS_OWNERDRAW | BS_PUSHBUTTON | WS_TABSTOP, 80, 160, 300, 34, IDC_BTN_LOGIN, hwnd, g_fontBtn, SCR_LOGIN, true);
        g_loginStatus = MkCtrl(L"STATIC", L"", SS_CENTER, 16, 202, 428, 18, IDC_LOGIN_STATUS, hwnd, g_fontSmall, SCR_LOGIN, true);
        MkCtrl(L"STATIC", L"Any username / password works. Right Shift hides this loader completely.",
               SS_CENTER, 16, 292, 428, 18, IDC_HINT, hwnd, g_fontSmall, SCR_LOGIN, true);

        // ---- PRODUCT ----
        MkCtrl(L"STATIC", L"Select your product", SS_LEFT, 16, 12, 428, 24, IDC_PROD_TITLE, hwnd, g_fontHead, SCR_PRODUCT, false);
        HWND card1 = MkCtrl(L"BUTTON", L"openVaim", BS_GROUPBOX, 16, 44, 428, 104, IDC_PROD_CARD1, hwnd, g_fontBody, SCR_PRODUCT, false);
        MkCtrl(L"STATIC", L"openVaim", SS_LEFT, 32, 66, 300, 22, IDC_PROD_NAME, hwnd, g_fontHead, SCR_PRODUCT, false);
        MkCtrl(L"STATIC", L"● Ready", SS_RIGHT, 324, 68, 104, 20, IDC_PROD_STATUS, hwnd, g_fontBody, SCR_PRODUCT, false);
        MkCtrl(L"STATIC", L"Silent aim • ESP • CPU Bots 5v5\r\nInjects into your SkitLauncher install.",
               SS_LEFT, 32, 94, 396, 36, IDC_PROD_DESC, hwnd, g_fontBody, SCR_PRODUCT, false);
        HWND card2 = MkCtrl(L"BUTTON", L"More products", BS_GROUPBOX, 16, 156, 428, 62, IDC_PROD_CARD2, hwnd, g_fontBody, SCR_PRODUCT, false);
        HWND soon = MkCtrl(L"STATIC", L"Coming soon", SS_LEFT, 32, 182, 396, 20, IDC_PROD_SOON, hwnd, g_fontBody, SCR_PRODUCT, false);
        EnableWindow(card2, FALSE);
        EnableWindow(soon, FALSE);
        (void)card1;
        g_btnLoad = MkCtrl(L"BUTTON", L"LOAD", BS_OWNERDRAW | BS_PUSHBUTTON | WS_TABSTOP, 130, 228, 200, 34, IDC_BTN_LOAD, hwnd, g_fontBtn, SCR_PRODUCT, false);
        g_progress = MkCtrl(L"msctls_progress_bar32", L"", WS_BORDER | PBS_SMOOTH, 80, 270, 300, 14, IDC_PROGRESS, hwnd, g_fontBody, SCR_PRODUCT, false);
        SendMessageW(g_progress, PBM_SETRANGE32, 0, 3);
        g_loadStatus = MkCtrl(L"STATIC", L"", SS_CENTER, 16, 288, 428, 18, IDC_LOAD_STATUS, hwnd, g_fontSmall, SCR_PRODUCT, false);
        MkCtrl(L"BUTTON", L"Log out", BS_PUSHBUTTON | WS_TABSTOP, 16, 296, 90, 24, IDC_BTN_LOGOUT_P, hwnd, g_fontBody, SCR_PRODUCT, false);

        // ---- MAIN ----
        MkCtrl(L"STATIC", L"openVaim — Features", SS_LEFT, 16, 10, 300, 24, IDC_MAIN_TITLE, hwnd, g_fontHead, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Log out", BS_PUSHBUTTON | WS_TABSTOP, 356, 10, 88, 24, IDC_BTN_LOGOUT_M, hwnd, g_fontBody, SCR_MAIN, false);
        g_chkSilent = MkCtrl(L"BUTTON", L"Silent Aim (Right Shift in game)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 42, 340, 20, IDC_CHK_SILENT, hwnd, g_fontBody, SCR_MAIN, false);
        g_chkEsp = MkCtrl(L"BUTTON", L"ESP overlay (web rounds)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 64, 340, 20, IDC_CHK_ESP, hwnd, g_fontBody, SCR_MAIN, false);
        g_chkAllies = MkCtrl(L"BUTTON", L"Allied bots fire (CPU Bots)", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 86, 340, 20, IDC_CHK_ALLIES, hwnd, g_fontBody, SCR_MAIN, false);
        SendMessageW(g_chkSilent, BM_SETCHECK, g_cfgSilent ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkEsp, BM_SETCHECK, g_cfgEsp ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkAllies, BM_SETCHECK, g_cfgAllies ? BST_CHECKED : BST_UNCHECKED, 0);
        g_statusProc = MkCtrl(L"STATIC", L"Game: …", SS_LEFT, 16, 112, 428, 18, IDC_STATUS_PROC, hwnd, g_fontBody, SCR_MAIN, false);
        g_statusInst = MkCtrl(L"STATIC", L"Install: …", SS_LEFT, 16, 130, 428, 30, IDC_STATUS_INST, hwnd, g_fontBody, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Inject + Restart", BS_OWNERDRAW | BS_PUSHBUTTON | WS_TABSTOP, 16, 164, 150, 30, IDC_BTN_RESTART, hwnd, g_fontBtn, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Launch Game", BS_PUSHBUTTON | WS_TABSTOP, 174, 164, 104, 30, IDC_BTN_LAUNCH, hwnd, g_fontBody, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Products", BS_PUSHBUTTON | WS_TABSTOP, 286, 164, 80, 30, IDC_BTN_BACK, hwnd, g_fontBody, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Quit", BS_PUSHBUTTON | WS_TABSTOP, 374, 164, 70, 30, IDC_BTN_QUIT, hwnd, g_fontBody, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Choose openVaim.exe…", BS_PUSHBUTTON | WS_TABSTOP, 16, 200, 180, 24, IDC_BTN_CHOOSE, hwnd, g_fontBody, SCR_MAIN, false);
        MkCtrl(L"BUTTON", L"Extract Source ZIP…", BS_PUSHBUTTON | WS_TABSTOP, 204, 200, 180, 24, IDC_BTN_EXTRACT, hwnd, g_fontBody, SCR_MAIN, false);
        g_log = MkCtrl(L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                       16, 230, 428, 52, IDC_LOG, hwnd, g_fontSmall, SCR_MAIN, false);
        MkCtrl(L"STATIC", L"Right Shift hides this loader completely. Feature changes apply on Inject.",
               SS_LEFT, 16, 288, 428, 18, IDC_HINT, hwnd, g_fontSmall, SCR_MAIN, false);

        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
        SetTimer(hwnd, kTimerStatus, 2500, nullptr);
        ResolveInstall(g_installRoot);
        RefreshStatus();
        Log(L"Ready. Right Shift hides this loader completely.");
        if (!g_hook) Log(L"Warning: hotkey hook failed to install — window buttons still work.");
        return 0;
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        int id = static_cast<int>(dis->CtlID);
        if (id == IDC_BTN_LOGIN || id == IDC_BTN_LOAD || id == IDC_BTN_RESTART) {
            HBRUSH br = CreateSolidBrush((dis->itemState & ODS_SELECTED) ? RGB(232, 190, 50) : RGB(255, 210, 63));
            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);
            wchar_t buf[64] = {};
            GetWindowTextW(dis->hwndItem, buf, 64);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, RGB(11, 14, 20));
            HFONT old = g_fontBtn ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_fontBtn)) : nullptr;
            DrawTextW(dis->hDC, buf, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (old) SelectObject(dis->hDC, old);
            if (dis->itemState & ODS_FOCUS) DrawFocusRect(dis->hDC, &dis->rcItem);
            return TRUE;
        }
        return FALSE;
    }
    case WM_APP_TOGGLE:
        g_visible = !g_visible;
        ShowWindow(hwnd, g_visible ? SW_SHOW : SW_HIDE);
        if (g_visible) { SetForegroundWindow(hwnd); SetFocus(hwnd); }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerStatus) {
            RefreshStatus();
        } else if (wParam == kTimerLogin) {
            KillTimer(hwnd, kTimerLogin);
            if (g_btnLogin) EnableWindow(g_btnLogin, TRUE);
            if (g_loginStatus) SetWindowTextW(g_loginStatus, L"");
            SetWindowTextW(g_passEdit, L"");
            SaveConfig();
            ShowScreen(SCR_PRODUCT);
        } else if (wParam == kTimerLoad) {
            ++g_loadStep;
            if (g_progress) SendMessageW(g_progress, PBM_SETPOS, g_loadStep, 0);
            if (g_loadStep == 1) {
                SetWindowTextW(g_loadStatus, L"Checking install…");
            } else if (g_loadStep == 2) {
                SetWindowTextW(g_loadStatus, L"Injecting payload…");
                if (!ResolveInstall(g_installRoot) || g_appDir.empty()) {
                    SetWindowTextW(g_loadStatus, L"Install not found — install SkitLauncher first.");
                    MessageBoxW(hwnd, L"Game install not found.\nInstall SkitLauncher (openVaim) first, then LOAD again.", L"THE PRACTICCY Loader", MB_OK | MB_ICONWARNING);
                    FinishLoad(false);
                    return 0;
                }
                std::wstring err;
                if (!Inject(g_cfgSilent, g_cfgAllies, g_cfgEsp, err)) {
                    SetWindowTextW(g_loadStatus, L"Inject failed.");
                    MessageBoxW(hwnd, err.c_str(), L"THE PRACTICCY Loader", MB_OK | MB_ICONERROR);
                    FinishLoad(false);
                    return 0;
                }
            } else if (g_loadStep >= 3) {
                SetWindowTextW(g_loadStatus, L"Done.");
                FinishLoad(true);
            }
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BTN_LOGIN) {
            wchar_t buf[256] = {};
            GetWindowTextW(g_userEdit, buf, 256);
            g_username = buf; // any username/password is accepted
            SaveConfig();
            if (g_btnLogin) EnableWindow(g_btnLogin, FALSE);
            SetWindowTextW(g_loginStatus, L"Verifying credentials…");
            SetTimer(hwnd, kTimerLogin, 700, nullptr);
        } else if (id == IDC_BTN_LOAD) {
            if (g_btnLoad) EnableWindow(g_btnLoad, FALSE);
            if (g_progress) { ShowWindow(g_progress, SW_SHOW); SendMessageW(g_progress, PBM_SETPOS, 0, 0); }
            ShowWindow(g_loadStatus, SW_SHOW);
            SetWindowTextW(g_loadStatus, L"Starting…");
            g_loadStep = 0;
            SetTimer(hwnd, kTimerLoad, 450, nullptr);
        } else if (id == IDC_BTN_LOGOUT_P || id == IDC_BTN_LOGOUT_M) {
            ShowScreen(SCR_LOGIN);
        } else if (id == IDC_BTN_INJECT) {
            DoInject(false);
        } else if (id == IDC_BTN_RESTART) {
            DoInject(true);
        } else if (id == IDC_BTN_LAUNCH) {
            ReadChecks();
            SaveConfig();
            if (ResolveInstall(g_installRoot)) {
                std::wstring err;
                if (LaunchGame(err)) Log(L"Game launched.");
                else MessageBoxW(hwnd, err.c_str(), L"THE PRACTICCY Loader", MB_OK | MB_ICONERROR);
            } else {
                MessageBoxW(hwnd, L"Install not found. Install SkitLauncher first.", L"THE PRACTICCY Loader", MB_OK | MB_ICONWARNING);
            }
            RefreshStatus();
        } else if (id == IDC_BTN_EXTRACT) {
            DoExtractSource();
        } else if (id == IDC_BTN_CHOOSE) {
            ChooseExe();
        } else if (id == IDC_BTN_BACK) {
            ShowScreen(SCR_PRODUCT);
        } else if (id == IDC_BTN_QUIT) {
            ReadChecks();
            SaveConfig();
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, RGB(0x0f, 0x13, 0x19));
        int id = GetDlgCtrlID(reinterpret_cast<HWND>(lParam));
        COLORREF col = RGB(232, 236, 243);
        if (id == IDC_TITLE) col = RGB(255, 210, 63);
        else if (id == IDC_PROD_STATUS) col = RGB(80, 220, 120);
        else if (id == IDC_LOGIN_SUB || id == IDC_HINT || id == IDC_LOAD_STATUS || id == IDC_LOGIN_STATUS) col = RGB(139, 149, 167);
        if (!IsWindowEnabled(reinterpret_cast<HWND>(lParam))) col = RGB(120, 128, 140);
        SetTextColor(hdc, col);
        return reinterpret_cast<LRESULT>(g_brushDark);
    }
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, RGB(0x0f, 0x13, 0x19));
        SetTextColor(hdc, IsWindowEnabled(reinterpret_cast<HWND>(lParam)) ? RGB(232, 236, 243) : RGB(120, 128, 140));
        return reinterpret_cast<LRESULT>(g_brushDark);
    }
    case WM_CTLCOLOREDIT: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, RGB(0x0f, 0x13, 0x19));
        SetTextColor(hdc, RGB(232, 236, 243));
        return reinterpret_cast<LRESULT>(g_brushDark);
    }
    case WM_ERASEBKGND: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, g_brushDark);
        return 1;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g_visible = false;
        return 0;
    case WM_DESTROY:
        if (g_hook) UnhookWindowsHookEx(g_hook);
        KillTimer(hwnd, kTimerStatus);
        KillTimer(hwnd, kTimerLoad);
        KillTimer(hwnd, kTimerLogin);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    wchar_t exeBuf[32768] = {};
    if (GetModuleFileNameW(nullptr, exeBuf, 32768)) {
        g_iniPath = fs::path(exeBuf).parent_path() / L"practiccy-loader.ini";
    }
    LoadConfig();

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
    wc.lpszClassName = kClass;
    if (!RegisterClassExW(&wc)) return 1;

    HWND hwnd = CreateWindowExW(0, kClass, L"THE PRACTICCY Loader",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                CW_USEDEFAULT, CW_USEDEFAULT, 460, 330, nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}
