// SkitLoader — compiled Win32 launcher for the NxVaim/openVaim payload.
// The username and password are intentionally accepted without validation, as
// requested. No credentials are transmitted or written to disk.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <tlhelp32.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

namespace {

using namespace nx;

constexpr int IDC_USERNAME = 1001;
constexpr int IDC_PASSWORD = 1002;
constexpr int IDC_PRODUCT = 1003;
constexpr int IDC_PATH = 1004;
constexpr int IDC_BROWSE = 1005;
constexpr int IDC_LOAD = 1006;
constexpr UINT WM_NX_MESSAGE = WM_APP + 1;
constexpr UINT TIMER_ANIMATION = 1;

struct UiMessage {
    int kind = 0; // 1 info, 2 success, 3 error
    wchar_t text[256]{};
};

struct SharedState {
    HANDLE configMap = nullptr;
    HANDLE statusMap = nullptr;
    Config* config = nullptr;
    Status* status = nullptr;

    ~SharedState() {
        if (config) UnmapViewOfFile(config);
        if (status) UnmapViewOfFile(status);
        if (configMap) CloseHandle(configMap);
        if (statusMap) CloseHandle(statusMap);
    }
};

HWND g_window = nullptr;
HWND g_username = nullptr;
HWND g_password = nullptr;
HWND g_product = nullptr;
HWND g_path = nullptr;
HWND g_browse = nullptr;
HWND g_load = nullptr;
HFONT g_fontSmall = nullptr;
HFONT g_font = nullptr;
HFONT g_fontLarge = nullptr;
HFONT g_fontTitle = nullptr;
HBRUSH g_editBrush = nullptr;
HBRUSH g_buttonBrush = nullptr;
HBRUSH g_loadBrush = nullptr;
std::atomic<bool> g_loading{false};
std::atomic<int> g_progress{0};
std::atomic<int> g_spinner{0};
wchar_t g_statusText[256] = L"Ready. Choose OPENVAIM and press Load.";
std::mutex g_statusMutex;

// ---------------------------------------------------------------------------
// Small Win32 helpers
// ---------------------------------------------------------------------------
bool file_exists(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool directory_exists(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring parent_path(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    if (slash == 0) return path.substr(0, 1);
    return path.substr(0, slash);
}

std::wstring join_path(const std::wstring& left, const std::wstring& right) {
    if (left.empty()) return right;
    if (left.back() == L'\\' || left.back() == L'/') return left + right;
    return left + L"\\" + right;
}

std::wstring file_name(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool iequals(const std::wstring& a, const wchar_t* b) {
    return _wcsicmp(a.c_str(), b) == 0;
}

std::wstring environment_path(const wchar_t* name) {
    wchar_t buffer[32768]{};
    const DWORD length = GetEnvironmentVariableW(name, buffer, static_cast<DWORD>(std::size(buffer)));
    return length && length < std::size(buffer) ? std::wstring(buffer, length) : std::wstring{};
}

std::wstring loader_directory() {
    wchar_t path[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return length ? parent_path(std::wstring(path, length)) : std::wstring{};
}

std::wstring payload_path() {
    const std::wstring directory = loader_directory();
    const std::wstring beside = join_path(directory, L"NxVaim.dll");
    if (file_exists(beside)) return beside;
    const std::wstring dist = join_path(directory, L"dist\\NxVaim.dll");
    if (file_exists(dist)) return dist;
    const std::wstring payload = join_path(directory, L"payload\\NxVaim.dll");
    if (file_exists(payload)) return payload;
    return beside;
}

std::wstring process_path(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t path[32768]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    return ok ? std::wstring(path, length) : std::wstring{};
}

DWORD find_process(const wchar_t* name) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD result = 0;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, name) == 0) {
                result = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return result;
}

struct EngineProcess {
    DWORD pid = 0;
    std::wstring path;
};

EngineProcess find_engine_process() {
    const DWORD pid = find_process(L"aimval-engine.exe");
    return pid ? EngineProcess{pid, process_path(pid)} : EngineProcess{};
}

std::wstring engine_beside(const std::wstring& start) {
    if (file_exists(join_path(start, L"resources\\native\\aimval-engine.exe")))
        return join_path(start, L"resources\\native\\aimval-engine.exe");
    if (file_exists(join_path(start, L"native\\build\\release\\apps\\client\\aimval-engine.exe")))
        return join_path(start, L"native\\build\\release\\apps\\client\\aimval-engine.exe");
    if (file_exists(join_path(start, L"aimval-engine.exe")))
        return join_path(start, L"aimval-engine.exe");
    return {};
}

std::wstring find_engine_near(std::wstring start) {
    for (int i = 0; i < 10 && !start.empty(); ++i) {
        if (const std::wstring found = engine_beside(start); !found.empty()) return found;
        const std::wstring parent = parent_path(start);
        if (parent == start) break;
        start = parent;
    }
    return {};
}

std::wstring app_in_directory(const std::wstring& directory) {
    const std::wstring installed = join_path(directory, L"openVaim.exe");
    if (file_exists(installed)) return installed;
    const std::wstring launcher = join_path(directory, L"Start openVaim.bat");
    if (file_exists(launcher)) return launcher;
    return {};
}

std::wstring find_app_near_engine(const std::wstring& engine) {
    std::wstring directory = parent_path(engine);
    for (int i = 0; i < 10 && !directory.empty(); ++i) {
        if (const std::wstring app = app_in_directory(directory); !app.empty()) return app;
        const std::wstring parent = parent_path(directory);
        if (parent == directory) break;
        directory = parent;
    }
    return {};
}

std::wstring auto_find_app() {
    const std::wstring local = environment_path(L"LOCALAPPDATA");
    const std::wstring program = environment_path(L"ProgramFiles");
    const std::wstring programx86 = environment_path(L"ProgramFiles(x86)");
    const std::wstring candidates[] = {
        join_path(local, L"Programs\\openVaim\\openVaim.exe"),
        join_path(local, L"openVaim\\openVaim.exe"),
        join_path(program, L"openVaim\\openVaim.exe"),
        join_path(programx86, L"openVaim\\openVaim.exe"),
        join_path(loader_directory(), L"openVaim.exe")
    };
    for (const auto& candidate : candidates) if (file_exists(candidate)) return candidate;
    return {};
}

std::wstring auto_find_engine() {
    const std::wstring local = environment_path(L"LOCALAPPDATA");
    const std::wstring program = environment_path(L"ProgramFiles");
    const std::wstring programx86 = environment_path(L"ProgramFiles(x86)");
    const std::wstring roots[] = {
        join_path(local, L"Programs\\openVaim"),
        join_path(local, L"openVaim"),
        join_path(program, L"openVaim"),
        join_path(programx86, L"openVaim"),
        loader_directory()
    };
    for (const auto& root : roots) {
        if (const std::wstring engine = find_engine_near(root); !engine.empty()) return engine;
    }
    return {};
}

std::wstring window_text(HWND window) {
    const int length = GetWindowTextLengthW(window);
    std::wstring result(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(window, result.data(), length + 1);
    result.resize(length);
    return result;
}

void set_window_text(HWND window, const std::wstring& text) {
    SetWindowTextW(window, text.c_str());
}

// ---------------------------------------------------------------------------
// UI messages and shared memory
// ---------------------------------------------------------------------------
void post_ui(int kind, const std::wstring& text) {
    if (!g_window) return;
    auto* message = new UiMessage{};
    message->kind = kind;
    wcsncpy_s(message->text, text.c_str(), _TRUNCATE);
    if (!PostMessageW(g_window, WM_NX_MESSAGE, kind, reinterpret_cast<LPARAM>(message))) delete message;
}

void post_ui(int kind, const wchar_t* text) { post_ui(kind, std::wstring(text ? text : L"")); }

bool create_shared_state(SharedState& shared) {
    shared.configMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, sizeof(Config), CONFIG_MAP_NAME);
    shared.statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, sizeof(Status), STATUS_MAP_NAME);
    if (!shared.configMap || !shared.statusMap) return false;
    shared.config = static_cast<Config*>(MapViewOfFile(shared.configMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Config)));
    shared.status = static_cast<Status*>(MapViewOfFile(shared.statusMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Status)));
    if (!shared.config || !shared.status) return false;
    if (shared.config->magic != 0x4E585641 || shared.config->version != 1) *shared.config = Config{};
    if (shared.status->magic != 0x53544154) *shared.status = Status{};
    shared.status->pid = 0;
    shared.status->actorsSeen = 0;
    shared.status->cameraMode = 0;
    shared.status->frames = 0;
    std::strncpy(shared.status->message, "waiting for injection", sizeof(shared.status->message) - 1);
    shared.status->message[sizeof(shared.status->message) - 1] = '\0';
    return true;
}

// ---------------------------------------------------------------------------
// Process creation and real DLL injection
// ---------------------------------------------------------------------------
std::wstring windows_error(DWORD error = GetLastError()) {
    wchar_t* systemMessage = nullptr;
    const DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
        FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, reinterpret_cast<wchar_t*>(&systemMessage), 0, nullptr);
    std::wstring result = length && systemMessage ? std::wstring(systemMessage, length) : L"Windows error " + std::to_wstring(error);
    if (systemMessage) LocalFree(systemMessage);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n')) result.pop_back();
    return result;
}

bool launch_application(const std::wstring& application, HANDLE& process, std::wstring& error) {
    SHELLEXECUTEINFOW execute{};
    execute.cbSize = sizeof(execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE;
    execute.lpVerb = L"open";
    execute.lpFile = application.c_str();
    execute.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&execute)) {
        error = windows_error();
        return false;
    }
    process = execute.hProcess;
    return true;
}

bool launch_engine_suspended(const std::wstring& engine, PROCESS_INFORMATION& process, std::wstring& error) {
    std::wstring command = L"\"" + engine + L"\" --free-camera ascent";
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (!CreateProcessW(engine.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, nullptr,
                        parent_path(engine).c_str(), &startup, &process)) {
        error = windows_error();
        return false;
    }
    return true;
}

bool inject_dll(DWORD pid, HANDLE process, HANDLE initialThread, const std::wstring& dll,
                const SharedState* shared, std::wstring& error) {
    if (!process || dll.empty() || !file_exists(dll)) {
        error = L"NxVaim.dll was not found beside SkitLoader.exe.";
        return false;
    }
    void* remoteMemory = VirtualAllocEx(process, nullptr, (dll.size() + 1) * sizeof(wchar_t),
        MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMemory) {
        error = L"VirtualAllocEx failed: " + windows_error();
        return false;
    }
    bool ok = WriteProcessMemory(process, remoteMemory, dll.c_str(), (dll.size() + 1) * sizeof(wchar_t), nullptr);
    if (!ok) error = L"WriteProcessMemory failed: " + windows_error();

    HANDLE remoteThread = nullptr;
    if (ok) {
        const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
        const auto loadLibrary = kernel ? GetProcAddress(kernel, "LoadLibraryW") : nullptr;
        if (!loadLibrary) {
            error = L"Could not resolve LoadLibraryW.";
            ok = false;
        } else {
            remoteThread = CreateRemoteThread(process, nullptr, 0,
                reinterpret_cast<LPTHREAD_START_ROUTINE>(loadLibrary), remoteMemory, 0, nullptr);
            if (!remoteThread) {
                error = L"CreateRemoteThread failed: " + windows_error();
                ok = false;
            }
        }
    }

    // For a CREATE_SUSPENDED process, give DllMain's bootstrap thread a short
    // handshake window. It installs the IAT hooks before the primary thread is
    // allowed to initialize the engine. If the remote thread cannot run yet,
    // the timeout still guarantees that the game is resumed.
    if (initialThread && ok && shared && shared->status) {
        for (int i = 0; i < 20; ++i) {
            if (shared->status->pid == pid &&
                std::strstr(shared->status->message, "Hooks installed")) break;
            Sleep(50);
        }
    }
    if (initialThread) ResumeThread(initialThread);
    if (ok && remoteThread) {
        if (WaitForSingleObject(remoteThread, 15000) != WAIT_OBJECT_0) {
            error = L"LoadLibraryW did not return; the target may have exited.";
            ok = false;
        } else {
            DWORD exitCode = 0;
            if (!GetExitCodeThread(remoteThread, &exitCode) || exitCode == 0) {
                error = L"LoadLibraryW returned NULL; NxVaim.dll could not be loaded.";
                ok = false;
            }
        }
    }
    if (remoteThread) CloseHandle(remoteThread);
    VirtualFreeEx(process, remoteMemory, 0, MEM_RELEASE);
    return ok;
}

bool inject_into_process(DWORD pid, HANDLE initialThread, const SharedState& shared,
                         std::wstring& error) {
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE |
        PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!process) {
        error = L"Could not open the game process: " + windows_error();
        return false;
    }
    const std::wstring dll = payload_path();
    const bool ok = inject_dll(pid, process, initialThread, dll, &shared, error);
    if (ok && initialThread) {
        // inject_dll already resumed the primary thread. Close our duplicate handle.
    }
    CloseHandle(process);
    if (!ok) return false;

    // Give DllMain's bootstrap thread a chance to publish its status. The payload
    // also creates the mappings itself if this loader has already closed them.
    for (int i = 0; i < 60; ++i) {
        if (shared.status && shared.status->pid == pid) {
            const std::string message(shared.status->message);
            if (message.find("ImGui overlay ready") != std::string::npos ||
                message.find("D3D11 swapchain hooked") != std::string::npos) break;
        }
        Sleep(100);
    }
    return true;
}

struct WorkerArgs {
    std::wstring requestedPath;
};

DWORD WINAPI loader_worker(LPVOID parameter) {
    std::unique_ptr<WorkerArgs> args(static_cast<WorkerArgs*>(parameter));
    SharedState shared;
    if (!create_shared_state(shared)) {
        post_ui(3, L"Could not create the loader/payload shared status mappings.");
        return 1;
    }

    post_ui(1, L"Checking for a running openVaim Native engine...");
    EngineProcess running = find_engine_process();
    if (running.pid) {
        std::wstring error;
        if (!inject_into_process(running.pid, nullptr, shared, error)) {
            post_ui(3, L"Injection failed: " + error);
            return 1;
        }
        post_ui(2, L"Injected into aimval-engine.exe (PID " + std::to_wstring(running.pid) +
            L"). Press RShift in the game.");
        return 0;
    }

    std::wstring requested = args->requestedPath;
    std::wstring engine;
    std::wstring application;
    if (!requested.empty()) {
        if (directory_exists(requested)) {
            engine = engine_beside(requested);
            application = app_in_directory(requested);
        } else if (iequals(file_name(requested), L"aimval-engine.exe")) {
            engine = requested;
            application = find_app_near_engine(engine);
        } else {
            application = requested;
            engine = find_engine_near(parent_path(requested));
        }
    }
    if (engine.empty()) engine = auto_find_engine();
    if (application.empty()) application = auto_find_app();
    if (application.empty() && !engine.empty()) application = find_app_near_engine(engine);

    if (!application.empty()) {
        post_ui(1, L"Launching openVaim; waiting for the Native engine...");
        HANDLE appProcess = nullptr;
        std::wstring error;
        if (!launch_application(application, appProcess, error)) {
            post_ui(3, L"Could not launch openVaim: " + error);
            return 1;
        }
        bool injected = false;
        for (int i = 0; i < 900; ++i) { // up to 45 seconds
            running = find_engine_process();
            if (running.pid) {
                std::wstring injectionError;
                if (!inject_into_process(running.pid, nullptr, shared, injectionError)) {
                    post_ui(3, L"Engine found, but injection failed: " + injectionError);
                } else {
                    post_ui(2, L"Injected into the Native engine (PID " + std::to_wstring(running.pid) +
                        L"). Press RShift in the game.");
                    injected = true;
                }
                break;
            }
            if (appProcess && WaitForSingleObject(appProcess, 0) == WAIT_OBJECT_0) {
                post_ui(3, L"openVaim exited before a Native round started. Start Video > 3D engine > Native and try again.");
                break;
            }
            if ((i % 20) == 0) post_ui(1, L"Waiting for aimval-engine.exe...");
            Sleep(50);
        }
        if (appProcess) CloseHandle(appProcess);
        if (injected) return 0;
        return 1;
    }

    if (!engine.empty()) {
        // The engine has no standalone interactive round without its Electron
        // host. Free-camera mode is a useful direct-launch fallback: it still
        // creates the real D3D11 engine and receives the real injected overlay.
        post_ui(1, L"Launching the Native engine in free-camera mode...");
        PROCESS_INFORMATION process{};
        std::wstring error;
        if (!launch_engine_suspended(engine, process, error)) {
            post_ui(3, L"Could not launch aimval-engine.exe: " + error);
            return 1;
        }
        const bool ok = inject_into_process(process.dwProcessId, process.hThread, shared, error);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        if (!ok) {
            post_ui(3, L"Injection failed: " + error);
            return 1;
        }
        post_ui(2, L"Injected into aimval-engine.exe (PID " + std::to_wstring(process.dwProcessId) +
            L"). Free-camera preview loaded; press RShift.");
        return 0;
    }

    post_ui(3, L"openVaim was not found. Install it or browse to openVaim.exe / aimval-engine.exe.");
    return 1;
}

// ---------------------------------------------------------------------------
// GDI drawing helpers
// ---------------------------------------------------------------------------
COLORREF rgb(int r, int g, int b) { return RGB(r, g, b); }

void fill_rect(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, const_cast<RECT*>(&rect), brush);
    DeleteObject(brush);
}

void gradient_rect(HDC dc, const RECT& rect, COLORREF left, COLORREF right) {
    const int width = rect.right - rect.left;
    const int steps = std::max(1, width / 4);
    for (int i = 0; i < steps; ++i) {
        const float t = static_cast<float>(i) / std::max(1, steps - 1);
        const int r = static_cast<int>(GetRValue(left) + (GetRValue(right) - GetRValue(left)) * t);
        const int g = static_cast<int>(GetGValue(left) + (GetGValue(right) - GetGValue(left)) * t);
        const int b = static_cast<int>(GetBValue(left) + (GetBValue(right) - GetBValue(left)) * t);
        RECT strip{rect.left + i * width / steps, rect.top,
            rect.left + (i + 1) * width / steps + 1, rect.bottom};
        fill_rect(dc, strip, rgb(r, g, b));
    }
}

void rounded_rect(HDC dc, const RECT& rect, COLORREF fill, COLORREF border, int radius = 10) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(brush);
    DeleteObject(pen);
}

void draw_text(HDC dc, int x, int y, const wchar_t* text, HFONT font, COLORREF color) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, x, y, text, static_cast<int>(wcslen(text)));
    SelectObject(dc, old);
}

void draw_text_rect(HDC dc, const RECT& rect, const wchar_t* text, HFONT font,
                    COLORREF color, UINT format = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, const_cast<RECT*>(&rect), format);
    SelectObject(dc, old);
}

void draw_spinner(HDC dc, int cx, int cy) {
    const int active = g_spinner.load() % 12;
    for (int i = 0; i < 12; ++i) {
        const double angle = (i - active) * 3.14159265 / 6.0;
        const int x = cx + static_cast<int>(std::cos(angle) * 10.0);
        const int y = cy + static_cast<int>(std::sin(angle) * 10.0);
        const int alpha = 35 + i * 18;
        HBRUSH brush = CreateSolidBrush(rgb(120 + alpha / 3, 55 + alpha / 4, 190 + alpha / 5));
        HGDIOBJ old = SelectObject(dc, brush);
        Ellipse(dc, x - 2, y - 2, x + 3, y + 3);
        SelectObject(dc, old);
        DeleteObject(brush);
    }
}

// ---------------------------------------------------------------------------
// Window procedure
// ---------------------------------------------------------------------------
void layout_controls() {
    if (!g_window) return;
    RECT client{};
    GetClientRect(g_window, &client);
    const int width = client.right - client.left;
    const int mainX = 244;
    const int right = std::max(mainX + 300, width - 28);
    const int fieldWidth = std::max(220, (right - mainX - 18) / 2);
    SetWindowPos(g_username, nullptr, mainX, 264, fieldWidth, 32, SWP_NOZORDER);
    SetWindowPos(g_password, nullptr, mainX + fieldWidth + 18, 264, fieldWidth, 32, SWP_NOZORDER);
    SetWindowPos(g_product, nullptr, mainX, 365, fieldWidth, 32, SWP_NOZORDER);
    SetWindowPos(g_path, nullptr, mainX, 466, right - mainX - 122, 32, SWP_NOZORDER);
    SetWindowPos(g_browse, nullptr, right - 106, 466, 106, 32, SWP_NOZORDER);
    SetWindowPos(g_load, nullptr, mainX, 548, std::min(330, right - mainX), 48, SWP_NOZORDER);
}

HWND make_control(const wchar_t* className, const wchar_t* text, DWORD style, int id, HFONT font) {
    HWND control = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style,
        0, 0, 10, 10, g_window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (control && font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return control;
}

void create_controls() {
    g_username = make_control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, IDC_USERNAME, g_font);
    g_password = make_control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, IDC_PASSWORD, g_font);
    g_product = make_control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, IDC_PRODUCT, g_font);
    if (g_product) {
        SendMessageW(g_product, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"OPENVAIM"));
        SendMessageW(g_product, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"AIMVAL ENGINE"));
        SendMessageW(g_product, CB_SETCURSEL, 0, 0);
    }
    std::wstring initialPath = auto_find_app();
    if (initialPath.empty()) initialPath = auto_find_engine();
    g_path = make_control(L"EDIT", initialPath.c_str(), WS_TABSTOP | ES_AUTOHSCROLL, IDC_PATH, g_fontSmall);
    g_browse = make_control(L"BUTTON", L"Browse...", WS_TABSTOP | BS_PUSHBUTTON, IDC_BROWSE, g_fontSmall);
    g_load = make_control(L"BUTTON", L"LOAD  >", WS_TABSTOP | BS_PUSHBUTTON | BS_DEFPUSHBUTTON, IDC_LOAD, g_fontLarge);
    layout_controls();
}

void browse_for_game() {
    wchar_t path[32768]{};
    wcsncpy_s(path, window_text(g_path).c_str(), _TRUNCATE);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = g_window;
    dialog.lpstrFile = path;
    dialog.nMaxFile = static_cast<DWORD>(std::size(path));
    dialog.lpstrFilter = L"openVaim programs\0*.exe;*.bat;*.cmd\0All files\0*.*\0\0";
    dialog.lpstrTitle = L"Choose openVaim.exe or aimval-engine.exe";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) set_window_text(g_path, path);
}

void start_load() {
    if (g_loading.exchange(true)) return;
    g_progress.store(8);
    {
        std::lock_guard<std::mutex> lock(g_statusMutex);
        wcscpy_s(g_statusText, L"Preparing injection...");
    }
    EnableWindow(g_load, FALSE);
    EnableWindow(g_browse, FALSE);
    auto* args = new WorkerArgs{window_text(g_path)};
    HANDLE thread = CreateThread(nullptr, 0, loader_worker, args, 0, nullptr);
    if (!thread) {
        delete args;
        g_loading = false;
        EnableWindow(g_load, TRUE);
        EnableWindow(g_browse, TRUE);
        post_ui(3, L"Could not start the loader worker.");
        return;
    }
    CloseHandle(thread);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        g_window = window;
        g_fontSmall = CreateFontW(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        g_font = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        g_fontLarge = CreateFontW(19, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        g_fontTitle = CreateFontW(29, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        g_editBrush = CreateSolidBrush(rgb(24, 18, 36));
        g_buttonBrush = CreateSolidBrush(rgb(40, 28, 58));
        g_loadBrush = CreateSolidBrush(rgb(116, 48, 190));
        create_controls();
        SetTimer(window, TIMER_ANIMATION, 40, nullptr);
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wParam) == BN_CLICKED) {
            if (LOWORD(wParam) == IDC_LOAD) start_load();
            if (LOWORD(wParam) == IDC_BROWSE) browse_for_game();
        }
        return 0;
    case WM_NX_MESSAGE: {
        auto* uiMessage = reinterpret_cast<UiMessage*>(lParam);
        if (!uiMessage) return 0;
        {
            std::lock_guard<std::mutex> lock(g_statusMutex);
            wcscpy_s(g_statusText, uiMessage->text);
        }
        if (uiMessage->kind == 2) g_progress = 100;
        if (uiMessage->kind == 3) g_progress = 0;
        if (uiMessage->kind != 1) {
            g_loading = false;
            EnableWindow(g_load, TRUE);
            EnableWindow(g_browse, TRUE);
        } else if (g_progress.load() < 35) {
            g_progress = 35;
        }
        delete uiMessage;
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    }
    case WM_TIMER:
        if (wParam == TIMER_ANIMATION) {
            if (g_loading) {
                g_spinner.fetch_add(1);
                if (g_progress.load() < 92) g_progress.fetch_add(1);
            }
            InvalidateRect(window, nullptr, TRUE);
        }
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetBkColor(reinterpret_cast<HDC>(wParam), rgb(24, 18, 36));
        SetTextColor(reinterpret_cast<HDC>(wParam), rgb(235, 226, 248));
        return reinterpret_cast<LRESULT>(g_editBrush);
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(wParam), rgb(190, 175, 215));
        return reinterpret_cast<LRESULT>(GetStockObject(HOLLOW_BRUSH));
    case WM_CTLCOLORBTN: {
        HWND button = reinterpret_cast<HWND>(lParam);
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetBkMode(dc, TRANSPARENT);
        if (button == g_load) {
            SetTextColor(dc, rgb(255, 255, 255));
            return reinterpret_cast<LRESULT>(g_loadBrush);
        }
        SetTextColor(dc, rgb(225, 205, 245));
        return reinterpret_cast<LRESULT>(g_buttonBrush);
    }
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        // Product cards are clickable as well as the combo box.
        if (y >= 112 && y <= 218 && x >= 244 && x <= 580) {
            SendMessageW(g_product, CB_SETCURSEL, 0, 0);
            InvalidateRect(window, nullptr, TRUE);
        } else if (y >= 112 && y <= 218 && x > 594 && x <= 930) {
            SendMessageW(g_product, CB_SETCURSEL, 1, 0);
            InvalidateRect(window, nullptr, TRUE);
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right;
        const int height = client.bottom;
        fill_rect(dc, client, rgb(12, 9, 18));
        RECT sidebar{0, 0, 210, height};
        gradient_rect(dc, sidebar, rgb(20, 13, 32), rgb(13, 10, 22));
        RECT accent{0, 0, 3, height};
        fill_rect(dc, accent, rgb(139, 65, 218));

        rounded_rect(dc, RECT{24, 25, 66, 67}, rgb(126, 55, 196), rgb(177, 105, 236), 12);
        draw_text(dc, 39, 35, L"N", g_fontLarge, rgb(255, 255, 255));
        draw_text(dc, 80, 30, L"NXVAIM", g_fontLarge, rgb(239, 224, 255));
        draw_text(dc, 80, 61, L"LOCAL LAUNCHER", g_fontSmall, rgb(153, 126, 185));

        const wchar_t* nav[] = {L"Dashboard", L"Products", L"Settings", L"About"};
        for (int i = 0; i < 4; ++i) {
            const int y = 132 + i * 48;
            if (i == 1) rounded_rect(dc, RECT{18, y - 7, 192, y + 30}, rgb(50, 28, 76), rgb(80, 42, 116), 8);
            draw_text(dc, 38, y, nav[i], g_font, i == 1 ? rgb(222, 184, 255) : rgb(151, 137, 174));
        }
        draw_text(dc, 26, height - 74, L"OFFLINE  /  v2.0.0", g_fontSmall, rgb(118, 203, 151));
        draw_text(dc, 26, height - 48, L"No account required", g_fontSmall, rgb(112, 99, 135));

        draw_text(dc, 244, 30, L"OPENVAIM", g_fontTitle, rgb(242, 231, 255));
        draw_text(dc, 246, 72, L"Native engine loader  /  direct injection", g_font, rgb(158, 137, 190));
        rounded_rect(dc, RECT{width - 154, 30, width - 28, 60}, rgb(27, 40, 44), rgb(70, 42, 99), 18);
        draw_text(dc, width - 138, 40, L"READY", g_fontSmall, rgb(90, 220, 150));

        // Product cards.
        const RECT card1{244, 112, 580, 218};
        const RECT card2{594, 112, 930, 218};
        rounded_rect(dc, card1, rgb(40, 23, 60), rgb(143, 70, 205), 12);
        rounded_rect(dc, card2, rgb(25, 18, 38), rgb(60, 38, 88), 12);
        draw_text(dc, 264, 132, L"OPENVAIM", g_fontLarge, rgb(231, 201, 255));
        draw_text(dc, 264, 166, L"Native D3D11 engine", g_font, rgb(166, 143, 194));
        draw_text(dc, 264, 190, L"ESP  +  silent aim", g_fontSmall, rgb(190, 154, 229));
        draw_text(dc, 614, 132, L"AIMVAL ENGINE", g_fontLarge, rgb(211, 187, 239));
        draw_text(dc, 614, 166, L"Direct engine attach", g_font, rgb(151, 132, 177));
        draw_text(dc, 614, 190, L"Automatic process detection", g_fontSmall, rgb(145, 125, 170));

        // Form labels.
        draw_text(dc, 244, 238, L"Username", g_font, rgb(197, 178, 219));
        draw_text(dc, 244 + (std::max(220, (width - 28 - 244 - 18) / 2) + 18), 238, L"Password", g_font, rgb(197, 178, 219));
        draw_text(dc, 244, 339, L"Product", g_font, rgb(197, 178, 219));
        draw_text(dc, 244, 440, L"Game executable  (auto-detect or browse)", g_fontSmall, rgb(197, 178, 219));

        // Load/status panel.
        RECT statusPanel{244, 616, width - 28, height - 18};
        if (statusPanel.bottom > statusPanel.top) {
            rounded_rect(dc, statusPanel, rgb(20, 15, 30), rgb(48, 32, 68), 9);
            if (g_loading) draw_spinner(dc, statusPanel.left + 20, (statusPanel.top + statusPanel.bottom) / 2);
            RECT textRect{statusPanel.left + (g_loading ? 42 : 16), statusPanel.top + 4,
                statusPanel.right - 12, statusPanel.bottom - 4};
            {
                std::lock_guard<std::mutex> lock(g_statusMutex);
                draw_text_rect(dc, textRect, g_statusText, g_fontSmall,
                    g_loading ? rgb(195, 165, 230) : rgb(157, 211, 174), DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
            }
        }
        RECT progress{244, 594, width - 28, 604};
        rounded_rect(dc, progress, rgb(30, 23, 43), rgb(45, 29, 62), 5);
        const int progressWidth = static_cast<int>((progress.right - progress.left) * g_progress.load() / 100.0);
        if (progressWidth > 4) {
            RECT fill{progress.left + 2, progress.top + 2, progress.left + progressWidth, progress.bottom - 2};
            gradient_rect(dc, fill, rgb(102, 40, 177), rgb(190, 100, 245));
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_SIZE:
        layout_controls();
        return 0;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, TIMER_ANIMATION);
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int showCommand) {
    using SetDpiAwarenessContext_t = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (const auto setDpi = reinterpret_cast<SetDpiAwarenessContext_t>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"))) {
        setDpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }

    const wchar_t* className = L"NxVaimLoaderWindow";
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = window_proc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.lpszClassName = className;
    if (!RegisterClassExW(&windowClass)) return 1;

    RECT rectangle{0, 0, 980, 670};
    AdjustWindowRect(&rectangle, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    HWND window = CreateWindowExW(0, className, L"NxVaim  /  openVaim Loader",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, rectangle.right - rectangle.left, rectangle.bottom - rectangle.top,
        nullptr, nullptr, instance, nullptr);
    if (!window) return 1;
    ShowWindow(window, showCommand);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    if (g_fontSmall) DeleteObject(g_fontSmall);
    if (g_font) DeleteObject(g_font);
    if (g_fontLarge) DeleteObject(g_fontLarge);
    if (g_fontTitle) DeleteObject(g_fontTitle);
    if (g_editBrush) DeleteObject(g_editBrush);
    if (g_buttonBrush) DeleteObject(g_buttonBrush);
    if (g_loadBrush) DeleteObject(g_loadBrush);
    return 0;
}
