// THE PRACTICCY Loader — silent-aim injector GUI for SkitLauncher (openVaim) installs.
// Win32, no dependencies, static runtime (/MT): runs anywhere, no console window.
//   * Finds the game install (running process, registry, default folder, or picker).
//   * Injects the silent-aim payload: writes practiccy-toggle.js into resources\app
//     and registers it in main.js UI_SCRIPTS (one-time main.js backup kept).
//     Idempotent — on installs that already ship the feature it just refreshes
//     the payload defaults (silent aim on/off at start, allies fire on/off).
//   * Right Shift (or F9) completely hides/shows this window — no window, no
//     taskbar button while hidden. In game, Right Shift toggles THE PRACTICCY pill.
// Silent aim itself runs through the game's own mod hooks (same mechanism as the
// built-in pill, web + native rounds); this loader does not memory-patch the engine.
#include <windows.h>
#include <tlhelp32.h>
#include <commdlg.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <algorithm>
#include <cwctype>

namespace fs = std::filesystem;

static const wchar_t* kClass = L"PracticcyLoaderWindow";
static const UINT_PTR kTimerStatus = 1;
static const UINT WM_APP_TOGGLE = WM_APP + 10;

enum CtrlId {
    IDC_TITLE = 100, IDC_STATUS_PROC, IDC_STATUS_INST, IDC_CHK_SILENT, IDC_CHK_ALLIES,
    IDC_BTN_INJECT, IDC_BTN_RESTART, IDC_BTN_LAUNCH, IDC_BTN_CHOOSE, IDC_BTN_QUIT,
    IDC_LOG, IDC_HINT
};

static HWND g_hwnd = nullptr;
static HWND g_statusProc = nullptr, g_statusInst = nullptr, g_log = nullptr;
static HWND g_chkSilent = nullptr, g_chkAllies = nullptr;
static HHOOK g_hook = nullptr;
static bool g_downShift = false, g_downF9 = false, g_visible = true;
static HBRUSH g_brushDark = nullptr;
static std::wstring g_logText;
static fs::path g_iniPath;
static fs::path g_installRoot;  // folder containing openVaim.exe (may be empty)
static fs::path g_appDir;       // resolved resources\app (may be empty)
static bool g_cfgSilent = true, g_cfgAllies = true;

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
)JS";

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

static std::string RenderPayload(bool silentDefault, bool alliesDefault) {
    std::string js = kPayload;
    if (silentDefault)
        ReplaceOnce(js, "window.__aimPracticcyOn = false;", "window.__aimPracticcyOn = true; paint(true);");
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
    std::wstring path;
    std::vector<wchar_t> buf(32768);
    DWORD size = static_cast<DWORD>(buf.size());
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
                if (rc == ERROR_NO_MORE_ITEMS) break;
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
        else candidates.push_back(dir.parent_path().parent_path()); // resources\native -> root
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
    if (GetPrivateProfileStringW(L"settings", L"install", L"", buf, 1024, g_iniPath.wstring().c_str())) {
        if (buf[0]) g_installRoot = fs::path(buf);
    }
    g_cfgSilent = GetPrivateProfileIntW(L"settings", L"silent", 1, g_iniPath.wstring().c_str()) != 0;
    g_cfgAllies = GetPrivateProfileIntW(L"settings", L"allies", 1, g_iniPath.wstring().c_str()) != 0;
}

static void SaveConfig() {
    if (!g_installRoot.empty())
        WritePrivateProfileStringW(L"settings", L"install", g_installRoot.wstring().c_str(), g_iniPath.wstring().c_str());
    WritePrivateProfileStringW(L"settings", L"silent", g_cfgSilent ? L"1" : L"0", g_iniPath.wstring().c_str());
    WritePrivateProfileStringW(L"settings", L"allies", g_cfgAllies ? L"1" : L"0", g_iniPath.wstring().c_str());
}

// ---------------------------------------------------------------------------
// Injection
// ---------------------------------------------------------------------------
static bool Inject(bool silentDefault, bool alliesDefault, std::wstring& err) {
    fs::path mainJs = g_appDir / L"main.js";
    std::string text = ReadAll(mainJs);
    if (text.empty()) { err = L"Cannot read " + mainJs.wstring(); return false; }

    fs::path payloadPath = g_appDir / L"practiccy-toggle.js";
    std::string payload = RenderPayload(silentDefault, alliesDefault);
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
    Log(std::wstring(L"Payload written (silent ") + (silentDefault ? L"ON" : L"OFF") + L" at start, allies " + (alliesDefault ? L"ON" : L"OFF") + L")");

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

// ---------------------------------------------------------------------------
// GUI
// ---------------------------------------------------------------------------
static HWND MkCtrl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HWND parent, HFONT font) {
    HWND c = CreateWindowExW(0, cls, text, style | WS_CHILD | WS_VISIBLE, x, y, w, h, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (font) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return c;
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
        ? L"Install: not found — use Choose openVaim.exe…"
        : L"Install: " + g_installRoot.wstring();
    if (g_statusInst) SetWindowTextW(g_statusInst, inst.c_str());
}

static bool ReadChecks() {
    g_cfgSilent = SendMessageW(g_chkSilent, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_cfgAllies = SendMessageW(g_chkAllies, BM_GETCHECK, 0, 0) == BST_CHECKED;
    return true;
}

static void DoInject(bool restartAfter) {
    ReadChecks();
    SaveConfig();
    if (!ResolveInstall(g_installRoot) || g_appDir.empty()) {
        MessageBoxW(g_hwnd, L"Game install not found.\nUse “Choose openVaim.exe…” and pick openVaim.exe in your install folder.", L"THE PRACTICCY Loader", MB_OK | MB_ICONWARNING);
        return;
    }
    std::wstring err;
    if (!Inject(g_cfgSilent, g_cfgAllies, err)) {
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

static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        g_brushDark = CreateSolidBrush(RGB(0x0f, 0x13, 0x19));
        HFONT fontTitle = CreateFontW(-20, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                      DEFAULT_PITCH, L"Segoe UI");
        HFONT fontBody = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH, L"Segoe UI");
        MkCtrl(L"STATIC", L"THE PRACTICCY", SS_LEFT, 16, 10, 420, 28, IDC_TITLE, hwnd, fontTitle);
        g_statusProc = MkCtrl(L"STATIC", L"Game: …", SS_LEFT, 16, 42, 428, 18, IDC_STATUS_PROC, hwnd, fontBody);
        g_statusInst = MkCtrl(L"STATIC", L"Install: …", SS_LEFT, 16, 60, 428, 32, IDC_STATUS_INST, hwnd, fontBody);
        g_chkSilent = MkCtrl(L"BUTTON", L"Silent aim ON at game start",
                             BS_AUTOCHECKBOX | WS_TABSTOP, 16, 96, 320, 20, IDC_CHK_SILENT, hwnd, fontBody);
        g_chkAllies = MkCtrl(L"BUTTON", L"Allied bots fire (CPU Bots scenario)",
                             BS_AUTOCHECKBOX | WS_TABSTOP, 16, 118, 340, 20, IDC_CHK_ALLIES, hwnd, fontBody);
        SendMessageW(g_chkSilent, BM_SETCHECK, g_cfgSilent ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(g_chkAllies, BM_SETCHECK, g_cfgAllies ? BST_CHECKED : BST_UNCHECKED, 0);
        MkCtrl(L"BUTTON", L"Inject", BS_PUSHBUTTON | WS_TABSTOP, 16, 146, 96, 28, IDC_BTN_INJECT, hwnd, fontBody);
        MkCtrl(L"BUTTON", L"Inject + Restart", BS_PUSHBUTTON | WS_TABSTOP, 120, 146, 130, 28, IDC_BTN_RESTART, hwnd, fontBody);
        MkCtrl(L"BUTTON", L"Launch", BS_PUSHBUTTON | WS_TABSTOP, 258, 146, 80, 28, IDC_BTN_LAUNCH, hwnd, fontBody);
        MkCtrl(L"BUTTON", L"Choose openVaim.exe…", BS_PUSHBUTTON | WS_TABSTOP, 346, 146, 98, 28, IDC_BTN_CHOOSE, hwnd, fontBody);
        MkCtrl(L"BUTTON", L"Quit loader", BS_PUSHBUTTON | WS_TABSTOP, 16, 180, 110, 26, IDC_BTN_QUIT, hwnd, fontBody);
        g_log = MkCtrl(L"EDIT", L"", WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                       16, 214, 428, 62, IDC_LOG, hwnd, fontBody);
        MkCtrl(L"STATIC",
               L"Right Shift = hide/show this window completely (F9 too).\nIn game, Right Shift toggles THE PRACTICCY pill. Close (X) hides — Quit exits.",
               SS_LEFT, 16, 282, 428, 36, IDC_HINT, hwnd, fontBody);
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
        SetTimer(hwnd, kTimerStatus, 2500, nullptr);
        RefreshStatus();
        Log(L"Ready. Right Shift hides this window completely.");
        if (!g_hook) Log(L"Warning: hotkey hook failed to install — window buttons still work.");
        return 0;
    }
    case WM_APP_TOGGLE:
        g_visible = !g_visible;
        ShowWindow(hwnd, g_visible ? SW_SHOW : SW_HIDE);
        if (g_visible) { SetForegroundWindow(hwnd); SetFocus(hwnd); }
        return 0;
    case WM_TIMER:
        if (wParam == kTimerStatus) RefreshStatus();
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_BTN_INJECT) DoInject(false);
        else if (id == IDC_BTN_RESTART) DoInject(true);
        else if (id == IDC_BTN_LAUNCH) {
            ReadChecks();
            SaveConfig();
            if (ResolveInstall(g_installRoot)) {
                std::wstring err;
                if (LaunchGame(err)) Log(L"Game launched.");
                else MessageBoxW(hwnd, err.c_str(), L"THE PRACTICCY Loader", MB_OK | MB_ICONERROR);
            } else {
                MessageBoxW(hwnd, L"Install not found. Use “Choose openVaim.exe…”.", L"THE PRACTICCY Loader", MB_OK | MB_ICONWARNING);
            }
            RefreshStatus();
        } else if (id == IDC_BTN_CHOOSE) {
            ChooseExe();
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
        SetTextColor(hdc, id == IDC_TITLE ? RGB(255, 210, 63) : RGB(232, 236, 243));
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
