// NxVaim payload for openVaim's native D3D11 engine.
//
// The payload deliberately uses the engine's public rendering/input interfaces:
//   - FrameConstants / SceneConstants / ActorConstants supply camera and actor data.
//   - GetRawInputBuffer and GetRawInputData supply the same raw mouse stream used by
//     the engine. A shot-time delta is restored on the following input batch.
//   - IDXGISwapChain::Present hosts a Dear ImGui D3D11 overlay.
//
// Layout constants come from unkwsr/open-aim v2.0.0 (native/engine/render and
// native/engine/input). No game memory signatures or hardcoded process offsets are
// required. The DLL is injected by SkitLoader.exe.

#include "common.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_3.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace nx {

// ---------------------------------------------------------------------------
// Engine layouts (see agent_renderer.cpp and static_map.cpp in open-aim).
// ---------------------------------------------------------------------------
constexpr UINT ACTOR_CB_BYTES = 16576;
constexpr UINT ACTOR_MODEL_OFFSET = 0;
constexpr UINT ACTOR_BONES_OFFSET = 64;
constexpr UINT ACTOR_OPTIONS_OFFSET = 16448;
constexpr UINT ACTOR_CONTACT_OFFSET = 16496;
constexpr UINT ACTOR_HEAD_MASK_OFFSET = 16528;
constexpr UINT SCENE_CB_BYTES = 176;
constexpr UINT FRAME_MIN_BYTES = 208; // through camera_forward
constexpr UINT FRAME_EYE_OFFSET = 64;
constexpr UINT FRAME_RIGHT_OFFSET = 160;
constexpr UINT FRAME_UP_OFFSET = 176;
constexpr UINT FRAME_FORWARD_OFFSET = 192;

// Zig's Windows headers expose the C COM declarations in C++ mode. These are
// the stable vtable slots (also verified against the SDK headers).
constexpr UINT VT_QUERYINTERFACE = 0;
constexpr UINT VT_GETPARENT = 6;
constexpr UINT VT_GETADAPTER = 7;
constexpr UINT VT_CREATE_BUFFER = 3;
constexpr UINT VT_IASETVERTEXBUFFERS = 18;
constexpr UINT VT_UPDATESUBRESOURCE = 48;
constexpr UINT VT_CREATESWAPCHAINFORHWND = 15;
constexpr UINT VT_PRESENT = 8;
// Some Windows SDK header sets omit this flag even though SendInput supports it.
constexpr DWORD NX_MOUSEEVENTF_VIRTUAL_DESKTOP = 0x4000;

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;
};
static inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline float length3(Vec3 v) { return std::sqrt(std::max(0.f, dot(v, v))); }
static inline bool finite3(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
static inline Vec3 normalize(Vec3 v, Vec3 fallback = {0.f, 0.f, -1.f}) {
    const float l = length3(v);
    return l > 1e-6f ? v * (1.f / l) : fallback;
}
static inline Vec3 transform_point(const float* m, Vec3 p) {
    return {
        m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
        m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
        m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]
    };
}
static inline float angle_delta(float a, float b) {
    float d = a - b;
    while (d > 3.14159265358979f) d -= 6.28318530717958f;
    while (d < -3.14159265358979f) d += 6.28318530717958f;
    return d;
}
static inline float yaw_of(Vec3 f) { return std::atan2(-f.x, -f.z); }
static inline float pitch_of(Vec3 f) { return std::asin(std::clamp(f.y, -1.f, 1.f)); }

struct Camera {
    Vec3 eye{};
    Vec3 forward{0.f, 0.f, -1.f};
    Vec3 right{1.f, 0.f, 0.f};
    Vec3 up{0.f, 1.f, 0.f};
    float tanY = 0.8f;
    float aspect = 16.f / 9.f;
    float eyeW = 1.f;
    float vp[16]{};
    bool valid = false;
};

struct Actor {
    Vec3 feet{};
    Vec3 head{};
    float scale = 1.f;
    std::uint32_t frame = 0;
    std::uint64_t serial = 0;
};

struct ActorRender {
    std::array<std::uint8_t, ACTOR_CB_BYTES> bytes{};
    std::uint64_t serial = 0;
    Vec3 feet{};
    bool valid = false;
    bool self = false;
};

// ---------------------------------------------------------------------------
// Shared state
// ---------------------------------------------------------------------------
static HMODULE g_self = nullptr;
static Config g_localConfig{};
static Config* g_config = &g_localConfig;
static HANDLE g_configMap = nullptr;
static Status* g_status = nullptr;
static HANDLE g_statusMap = nullptr;
static std::mutex g_configMu;
static std::mutex g_statusMu;
static std::mutex g_stateMu;
static std::mutex g_bufferMu;

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swapchain = nullptr;
static HWND g_hwnd = nullptr;
static WNDPROC g_originalWndProc = nullptr;
static std::atomic<bool> g_inImGui{false};
static std::atomic<std::uint32_t> g_frameId{0};
static std::uint32_t g_captureFrame = 0;

static Camera g_engineCamera;   // camera in the engine after input, before render patching
static Camera g_renderCamera;   // camera used for the visible image and ESP
static Camera g_restoreCamera;  // camera to restore while a shot correction is active
static bool g_haveRenderCamera = false;
static bool g_cameraFromFrame = false;
static bool g_restorePending = false;
static std::atomic<bool> g_restoreCameraEnabled{true};
static bool g_correctionApplied = false;
static LONG g_correctionDx = 0;
static LONG g_correctionDy = 0;
static bool g_inputModified = false;
static bool g_bufferedInputSeen = false;
static bool g_messageInputRequested = false;
static bool g_syntheticRestorePending = false;
static std::int64_t g_inputDx = 0;
static std::int64_t g_inputDy = 0;
static bool g_batchAimAdded = false;
static std::uint32_t g_rawFrame = 0;
static bool g_haveRawFrame = false;
static std::uint32_t g_correctionFrame = 0;

static std::vector<Actor> g_actors;
static std::vector<Actor> g_previousActors;
static ActorRender g_currentActorRender;
static bool g_currentActorBody = false;
static std::uint64_t g_actorSerial = 0;
static std::int64_t g_lastActorQpc = 0;

static float g_yawSensitivity = 0.0005f;   // radians / raw count, including invert sign
static float g_pitchSensitivity = 0.0005f;
static bool g_calibrated = false;
static bool g_calibratedYaw = false;
static bool g_calibratedPitch = false;
static float g_calibrationYaw = 0.f;
static float g_calibrationPitch = 0.f;
static bool g_haveCalibrationCamera = false;
static float g_fps = 0.f;

static LARGE_INTEGER g_frequency{};
static LARGE_INTEGER g_lastPresent{};
static LARGE_INTEGER g_lastOverlay{};
static bool g_lastRShift = false;
static bool g_lastInsert = false;
static bool g_imguiReady = false;
static bool g_imguiFailed = false;

// Captured immutable vertex buffers let us calculate the actual skinned head
// mesh center, rather than guessing a head position from a body rectangle.
struct BufferEntry {
    ID3D11Buffer* buffer = nullptr;
    std::vector<std::uint8_t> bytes;
};
static std::vector<BufferEntry> g_buffers;
static std::size_t g_bufferBytes = 0;
static ID3D11Buffer* g_currentVertexBuffer = nullptr;
static UINT g_currentVertexStride = 0;
static UINT g_currentVertexOffset = 0;
static std::uint64_t g_lastHeadSerial = 0;
static ID3D11Buffer* g_lastHeadBuffer = nullptr;
static UINT g_lastHeadStride = 0;

// ---------------------------------------------------------------------------
// Function pointer types and hook storage
// ---------------------------------------------------------------------------
using CreateDXGIFactory1_t = HRESULT(WINAPI*)(REFIID, void**);
using D3D11CreateDevice_t = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
using GetRawInputData_t = UINT(WINAPI*)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
using GetRawInputBuffer_t = UINT(WINAPI*)(PRAWINPUT, PUINT, UINT);
using PeekMessageW_t = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
using UpdateSubresource_t = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, ID3D11Resource*, UINT,
    const D3D11_BOX*, const void*, UINT, UINT);
using IASetVertexBuffers_t = void(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, UINT, UINT,
    ID3D11Buffer* const*, const UINT*, const UINT*);
using CreateBuffer_t = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_BUFFER_DESC*,
    const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer**);
using CreateSwapChainForHwnd_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND,
    const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using Present_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using ContextQueryInterface_t = HRESULT(STDMETHODCALLTYPE*)(ID3D11DeviceContext*, REFIID, void**);
using SwapChainQueryInterface_t = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, REFIID, void**);
using DeviceQueryInterface_t = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, REFIID, void**);
using GetAdapter_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIDevice*, IDXGIAdapter**);
using DxgiDeviceGetParent_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIDevice*, REFIID, void**);
using AdapterGetParent_t = HRESULT(STDMETHODCALLTYPE*)(IDXGIAdapter*, REFIID, void**);

static CreateDXGIFactory1_t originalCreateDXGIFactory1 = nullptr;
static D3D11CreateDevice_t originalD3D11CreateDevice = nullptr;
static GetRawInputData_t originalGetRawInputData = nullptr;
static GetRawInputBuffer_t originalGetRawInputBuffer = nullptr;
static PeekMessageW_t originalPeekMessageW = nullptr;
static UpdateSubresource_t originalUpdateSubresource = nullptr;
static IASetVertexBuffers_t originalIASetVertexBuffers = nullptr;
static CreateBuffer_t originalCreateBuffer = nullptr;
static CreateSwapChainForHwnd_t originalCreateSwapChainForHwnd = nullptr;
static Present_t originalPresent = nullptr;
static ContextQueryInterface_t originalContextQueryInterface = nullptr;
static SwapChainQueryInterface_t originalSwapChainQueryInterface = nullptr;
static DeviceQueryInterface_t originalDeviceQueryInterface = nullptr;
static DxgiDeviceGetParent_t originalDxgiDeviceGetParent = nullptr;
static GetAdapter_t originalGetAdapter = nullptr;
static AdapterGetParent_t originalAdapterGetParent = nullptr;

// Hook entry points are declared here because IAT installation happens before
// the function definitions below.
static UINT WINAPI hkGetRawInputData(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
static UINT WINAPI hkGetRawInputBuffer(PRAWINPUT, PUINT, UINT);
static BOOL WINAPI hkPeekMessageW(LPMSG, HWND, UINT, UINT, UINT);
static HRESULT WINAPI hkCreateDXGIFactory1(REFIID, void**);
static HRESULT WINAPI hkD3D11CreateDevice(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
static HRESULT STDMETHODCALLTYPE hkCreateSwapChainForHwnd(IDXGIFactory2*, IUnknown*, HWND,
    const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
static HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain*, UINT, UINT);
static HRESULT STDMETHODCALLTYPE hkDeviceQueryInterface(ID3D11Device*, REFIID, void**);
static HRESULT STDMETHODCALLTYPE hkGetAdapter(IDXGIDevice*, IDXGIAdapter**);
static HRESULT STDMETHODCALLTYPE hkDxgiDeviceGetParent(IDXGIDevice*, REFIID, void**);
static HRESULT STDMETHODCALLTYPE hkAdapterGetParent(IDXGIAdapter*, REFIID, void**);

struct VtableOriginalEntry {
    void** table = nullptr;
    UINT index = 0;
    void* original = nullptr;
};

static std::array<VtableOriginalEntry, 128> g_vtableOriginals{};
static std::mutex g_vtableOriginalsMu;

static void** object_vtable(void* object) {
    return object ? *reinterpret_cast<void***>(object) : nullptr;
}

static void* find_vtable_original(void* object, UINT index, void* fallback = nullptr) {
    void** table = object_vtable(object);
    if (!table) return fallback;
    std::lock_guard<std::mutex> lock(g_vtableOriginalsMu);
    for (const auto& entry : g_vtableOriginals) {
        if (entry.table == table && entry.index == index) return entry.original;
    }
    return fallback;
}

static bool remember_vtable_original(void** table, UINT index, void* original) {
    if (!table || !original) return false;
    std::lock_guard<std::mutex> lock(g_vtableOriginalsMu);
    for (auto& entry : g_vtableOriginals) {
        if (entry.table == table && entry.index == index) return true;
    }
    for (auto& entry : g_vtableOriginals) {
        if (!entry.table) {
            entry.table = table;
            entry.index = index;
            entry.original = original;
            return true;
        }
    }
    return false;
}

static bool write_pointer(void** slot, void* replacement, void** original = nullptr) {
    if (!slot) return false;
    if (*slot == replacement) return true;
    DWORD oldProtection = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldProtection)) return false;
    if (original && !*original) *original = *slot;
    *slot = replacement;
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), oldProtection, &ignored);
    return true;
}

static bool patch_vtable(void* object, UINT index, void* replacement, void** original) {
    void** table = object_vtable(object);
    if (!table) return false;
    void** slot = table + index;
    if (*slot == replacement) {
        // A shared vtable may already have been patched by another object.
        // Its per-table original record, or the first global original, is the
        // only safe way to call through the hook again.
        return find_vtable_original(object, index) != nullptr || (original && *original);
    }
    if (!remember_vtable_original(table, index, *slot)) return false;
    // Do not install a hook without a registered original to call through.
    return write_pointer(slot, replacement, original);
}

static void hook_iat_in_module(HMODULE module, const char* dll, const char* function,
                               void* replacement, void** original) {
    if (!module || !original || *original) return;
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(module);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(reinterpret_cast<std::uint8_t*>(module) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;
    const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!directory.VirtualAddress || !directory.Size) return;
    auto* descriptor = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(
        reinterpret_cast<std::uint8_t*>(module) + directory.VirtualAddress);
    for (; descriptor->Name; ++descriptor) {
        const char* name = reinterpret_cast<const char*>(reinterpret_cast<std::uint8_t*>(module) + descriptor->Name);
        if (_stricmp(name, dll) != 0) continue;
        auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(
            reinterpret_cast<std::uint8_t*>(module) + descriptor->FirstThunk);
        for (; thunk->u1.AddressOfData; ++thunk) {
            auto* import = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(
                reinterpret_cast<std::uint8_t*>(module) + thunk->u1.AddressOfData);
            if (_stricmp(reinterpret_cast<const char*>(import->Name), function) != 0) continue;
            write_pointer(reinterpret_cast<void**>(&thunk->u1.Function), replacement, original);
            return;
        }
    }
}

static void install_input_iat_hooks() {
    HMODULE executable = GetModuleHandleW(nullptr);
    hook_iat_in_module(executable, "user32.dll", "GetRawInputData",
        reinterpret_cast<void*>(&hkGetRawInputData), reinterpret_cast<void**>(&originalGetRawInputData));
    hook_iat_in_module(executable, "user32.dll", "GetRawInputBuffer",
        reinterpret_cast<void*>(&hkGetRawInputBuffer), reinterpret_cast<void**>(&originalGetRawInputBuffer));
    hook_iat_in_module(executable, "user32.dll", "PeekMessageW",
        reinterpret_cast<void*>(&hkPeekMessageW), reinterpret_cast<void**>(&originalPeekMessageW));
}

static void install_d3d_iat_hooks() {
    HMODULE executable = GetModuleHandleW(nullptr);
    hook_iat_in_module(executable, "dxgi.dll", "CreateDXGIFactory1",
        reinterpret_cast<void*>(&hkCreateDXGIFactory1), reinterpret_cast<void**>(&originalCreateDXGIFactory1));
    hook_iat_in_module(executable, "d3d11.dll", "D3D11CreateDevice",
        reinterpret_cast<void*>(&hkD3D11CreateDevice), reinterpret_cast<void**>(&originalD3D11CreateDevice));
}

// ---------------------------------------------------------------------------
// Shared mapping initialization and status
// ---------------------------------------------------------------------------
static void initialize_shared_state() {
    g_configMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, sizeof(Config), CONFIG_MAP_NAME);
    if (g_configMap) {
        g_config = static_cast<Config*>(MapViewOfFile(g_configMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Config)));
        if (g_config && (g_config->magic != 0x4E585641 || g_config->version != 1)) *g_config = Config{};
    }
    if (!g_config) g_config = &g_localConfig;

    g_statusMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, sizeof(Status), STATUS_MAP_NAME);
    if (g_statusMap) {
        g_status = static_cast<Status*>(MapViewOfFile(g_statusMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Status)));
        if (g_status && g_status->magic != 0x53544154) *g_status = Status{};
    }
    if (g_status) {
        std::lock_guard<std::mutex> lock(g_statusMu);
        g_status->magic = 0x53544154;
        g_status->pid = GetCurrentProcessId();
        std::snprintf(g_status->message, sizeof(g_status->message), "DLL loaded; installing hooks");
    }
}

static void set_status_message(const char* message) {
    if (!g_status) return;
    std::lock_guard<std::mutex> lock(g_statusMu);
    std::snprintf(g_status->message, sizeof(g_status->message), "%s", message);
}

static void update_status() {
    if (!g_status) return;
    int actorCount = 0;
    bool cameraValid = false;
    float sensitivity = 0.f;
    float fps = 0.f;
    {
        std::lock_guard<std::mutex> stateLock(g_stateMu);
        actorCount = static_cast<int>(g_previousActors.empty() ? g_actors.size() : g_previousActors.size());
        cameraValid = g_haveRenderCamera;
        sensitivity = g_yawSensitivity;
        fps = g_fps;
    }
    std::lock_guard<std::mutex> lock(g_statusMu);
    g_status->magic = 0x53544154;
    g_status->pid = GetCurrentProcessId();
    g_status->actorsSeen = actorCount;
    g_status->cameraMode = cameraValid ? 1 : 0;
    g_status->sensitivity = sensitivity;
    g_status->fps = fps;
    g_status->frames = g_frameId.load();
}

// ---------------------------------------------------------------------------
// Camera decoding and render-time restoration
// ---------------------------------------------------------------------------
static bool valid_projection(const float* m) {
    if (!m) return false;
    for (int i = 0; i < 16; ++i) if (!std::isfinite(m[i])) return false;
    // DirectXMath's RH view-projection is used as row_vector * matrix by the
    // engine shaders. In that layout the fourth column contains -R2 (the
    // camera forward vector), while the first two columns contain scaled
    // right/up basis vectors.
    const Vec3 forward{m[3], m[7], m[11]};
    const Vec3 right{m[0], m[4], m[8]};
    const Vec3 up{m[1], m[5], m[9]};
    const float forwardLength = length3(forward);
    const float rightLength = length3(right);
    const float upLength = length3(up);
    return forwardLength > 0.5f && forwardLength < 1.5f &&
        rightLength > 1e-5f && rightLength < 100.f &&
        upLength > 1e-5f && upLength < 100.f;
}

static Camera camera_from_projection(const float* m, Vec3 eye, float eyeW) {
    Camera result;
    for (int i = 0; i < 16; ++i) result.vp[i] = m[i];
    result.eye = eye;
    result.eyeW = eyeW;
    const Vec3 rightColumn{m[0], m[4], m[8]};
    const Vec3 upColumn{m[1], m[5], m[9]};
    const Vec3 forwardColumn{m[3], m[7], m[11]};
    const float xScale = length3(rightColumn);
    const float yScale = length3(upColumn);
    const float zScale = length3(forwardColumn);
    if (xScale < 1e-5f || yScale < 1e-5f || zScale < 0.5f) return result;
    result.right = rightColumn * (1.f / xScale);
    result.up = upColumn * (1.f / yScale);
    result.forward = forwardColumn * (1.f / zScale);
    result.tanY = 1.f / yScale;
    result.aspect = yScale / xScale;
    result.valid = finite3(result.forward) && result.tanY > 0.02f && result.tanY < 10.f &&
        result.aspect > 0.1f && result.aspect < 20.f;
    return result;
}

static bool decode_frame_constants(const std::uint8_t* data, UINT bytes, Camera& result) {
    if (!data || bytes < FRAME_MIN_BYTES) return false;
    const float* f = reinterpret_cast<const float*>(data);
    if (!valid_projection(f)) return false;
    const Vec3 eye{f[FRAME_EYE_OFFSET / 4], f[FRAME_EYE_OFFSET / 4 + 1], f[FRAME_EYE_OFFSET / 4 + 2]};
    if (!finite3(eye) || std::abs(f[FRAME_EYE_OFFSET / 4 + 3] - 1.f) > 0.05f) return false;
    const Vec3 scaledRight{f[FRAME_RIGHT_OFFSET / 4], f[FRAME_RIGHT_OFFSET / 4 + 1], f[FRAME_RIGHT_OFFSET / 4 + 2]};
    const Vec3 scaledUp{f[FRAME_UP_OFFSET / 4], f[FRAME_UP_OFFSET / 4 + 1], f[FRAME_UP_OFFSET / 4 + 2]};
    const Vec3 forward{f[FRAME_FORWARD_OFFSET / 4], f[FRAME_FORWARD_OFFSET / 4 + 1], f[FRAME_FORWARD_OFFSET / 4 + 2]};
    const float rightLength = length3(scaledRight);
    const float upLength = length3(scaledUp);
    const float forwardLength = length3(forward);
    if (rightLength < 0.02f || upLength < 0.02f || forwardLength < 0.5f || forwardLength > 1.5f ||
        upLength > 5.f || rightLength > 20.f) return false;

    result = camera_from_projection(f, eye, f[FRAME_EYE_OFFSET / 4 + 3]);
    result.right = scaledRight * (1.f / rightLength);
    result.up = scaledUp * (1.f / upLength);
    result.forward = forward * (1.f / forwardLength);
    result.tanY = upLength;
    result.aspect = rightLength / std::max(upLength, 1e-5f);
    result.valid = finite3(result.forward) && result.tanY > 0.02f && result.tanY < 5.f &&
        result.aspect > 0.1f && result.aspect < 20.f;
    return result.valid;
}

static bool decode_scene_constants(const std::uint8_t* data, UINT bytes, Camera& result) {
    if (!data || bytes < SCENE_CB_BYTES) return false;
    const float* f = reinterpret_cast<const float*>(data);
    if (!valid_projection(f)) return false;
    const Vec3 eye{f[16], f[17], f[18]};
    if (!finite3(eye)) return false;
    // SceneConstants::eye.w is the self-body clipping radius, not homogeneous
    // eye w. The scene camera has no frame-style eyeW field to preserve.
    result = camera_from_projection(f, eye, 1.f);
    return result.valid;
}

static bool projections_close(const float* a, const float* b) {
    for (int i = 0; i < 16; ++i) {
        const float scale = std::max(1.f, std::max(std::abs(a[i]), std::abs(b[i])));
        if (std::abs(a[i] - b[i]) > 0.002f * scale) return false;
    }
    return true;
}

static void patch_frame_camera(std::uint8_t* data, const Camera& camera) {
    float* f = reinterpret_cast<float*>(data);
    for (int i = 0; i < 16; ++i) f[i] = camera.vp[i];
    f[FRAME_EYE_OFFSET / 4] = camera.eye.x;
    f[FRAME_EYE_OFFSET / 4 + 1] = camera.eye.y;
    f[FRAME_EYE_OFFSET / 4 + 2] = camera.eye.z;
    f[FRAME_EYE_OFFSET / 4 + 3] = camera.eyeW;
    f[FRAME_RIGHT_OFFSET / 4] = camera.right.x * camera.tanY * camera.aspect;
    f[FRAME_RIGHT_OFFSET / 4 + 1] = camera.right.y * camera.tanY * camera.aspect;
    f[FRAME_RIGHT_OFFSET / 4 + 2] = camera.right.z * camera.tanY * camera.aspect;
    f[FRAME_UP_OFFSET / 4] = camera.up.x * camera.tanY;
    f[FRAME_UP_OFFSET / 4 + 1] = camera.up.y * camera.tanY;
    f[FRAME_UP_OFFSET / 4 + 2] = camera.up.z * camera.tanY;
    f[FRAME_FORWARD_OFFSET / 4] = camera.forward.x;
    f[FRAME_FORWARD_OFFSET / 4 + 1] = camera.forward.y;
    f[FRAME_FORWARD_OFFSET / 4 + 2] = camera.forward.z;
}

static void patch_scene_camera(std::uint8_t* data, const Camera& camera) {
    float* f = reinterpret_cast<float*>(data);
    for (int i = 0; i < 16; ++i) f[i] = camera.vp[i];
    f[16] = camera.eye.x;
    f[17] = camera.eye.y;
    f[18] = camera.eye.z;
    // SceneConstants::direction is the sun direction used by agent lighting;
    // leave it (and the self-body clipping parameter at f[19]) intact.
}

// ---------------------------------------------------------------------------
// Actor constant-buffer capture
// ---------------------------------------------------------------------------
static void capture_actor(const std::uint8_t* data) {
    const float* m = reinterpret_cast<const float*>(data);
    for (int i = 0; i < 16; ++i) if (!std::isfinite(m[i])) return;
    const Vec3 feet{m[12], m[13], m[14]};
    if (!finite3(feet) || std::abs(feet.x) + std::abs(feet.y) + std::abs(feet.z) > 100000.f) return;
    const float scaleX = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    const float scale = (std::isfinite(scaleX) && scaleX > 0.05f && scaleX < 20.f) ? scaleX : 1.f;
    const float optionsY = m[ACTOR_OPTIONS_OFFSET / 4 + 1];
    const float contactScale = m[ACTOR_CONTACT_OFFSET / 4 + 1];
    const float selfDistance = m[ACTOR_CONTACT_OFFSET / 4 + 2];
    // ActorConstants::contact.y is the body scale. Equipment uploads clear
    // contact, while body/face/tracking passes retain it. This keeps guns and
    // other equipment from being reported as enemies.
    const bool body = contactScale > 0.001f && contactScale < 20.f;
    const bool self = selfDistance > 0.0001f || optionsY < -0.0001f;

    ActorRender render;
    std::memcpy(render.bytes.data(), data, ACTOR_CB_BYTES);
    render.serial = ++g_actorSerial;
    render.feet = feet;
    render.self = self;
    render.valid = body;

    std::lock_guard<std::mutex> lock(g_stateMu);
    // IASetVertexBuffers immediately follows each upload. Keep the current
    // upload separate from the last body so equipment cannot be mistaken for
    // the body mesh during head estimation.
    g_currentActorRender = render;
    g_currentActorBody = body;
    g_lastActorQpc = [] { LARGE_INTEGER q{}; QueryPerformanceCounter(&q); return q.QuadPart; }();
    if (!body || self) return;

    Actor actor;
    actor.feet = feet;
    actor.head = feet + Vec3{0.f, 1.65f * scale, 0.f};
    actor.scale = scale;
    actor.frame = g_captureFrame;
    actor.serial = render.serial;

    // Multiple passes upload the same actor. Replace the nearest capture instead
    // of drawing duplicate boxes for every pass.
    for (auto& old : g_actors) {
        const Vec3 d = old.feet - feet;
        if (old.frame == actor.frame && dot(d, d) < 0.16f) {
            old.head = actor.head;
            old.scale = scale;
            old.serial = actor.serial;
            return;
        }
    }
    g_actors.push_back(actor);
    if (g_actors.size() > 64) g_actors.erase(g_actors.begin());
}

// ---------------------------------------------------------------------------
// Exact skinned-head estimate from captured agent vertex buffers
// ---------------------------------------------------------------------------
static int vertex_layout_score(const std::vector<std::uint8_t>& bytes, UINT stride, UINT weightOffset) {
    if (weightOffset + 16 > stride || bytes.size() < stride * 4) return -10000;
    int score = 0;
    const std::size_t count = std::min<std::size_t>(bytes.size() / stride, 96);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* p = bytes.data() + i * stride;
        float sum = 0.f;
        bool valid = true;
        for (int j = 0; j < 4; ++j) {
            float w = 0.f;
            std::memcpy(&w, p + weightOffset + j * 4, sizeof(w));
            if (!std::isfinite(w) || w < -0.01f || w > 1.01f) valid = false;
            sum += w;
        }
        if (valid && sum > 0.5f && sum < 1.5f) ++score;
    }
    return score;
}

struct HeadEstimate {
    Vec3 center{};
    int vertices = 0;
};

struct HeadVertex {
    Vec3 world{};
    std::array<unsigned, 4> joints{};
    std::array<float, 4> weights{};
};

// Normal ActorConstants uploads do not necessarily contain a head mask (the
// engine only fills it for its optional tracking pass). In that case, find the
// dominant upper-mesh joint and use its skinned vertices as a head estimate.
static HeadEstimate estimate_head_geometric(const ActorRender& render,
    const std::vector<std::uint8_t>& bytes, UINT stride, UINT weightOffset) {
    HeadEstimate result;
    const std::size_t count = std::min<std::size_t>(bytes.size() / stride, 65536);
    const float* model = reinterpret_cast<const float*>(render.bytes.data() + ACTOR_MODEL_OFFSET);
    std::vector<HeadVertex> vertices;
    vertices.reserve(count);
    float minimumY = 1e30f, maximumY = -1e30f;

    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* p = bytes.data() + i * stride;
        HeadVertex sample;
        Vec3 position{};
        std::memcpy(&position, p, sizeof(position));
        if (!finite3(position)) continue;
        for (int j = 0; j < 4; ++j) {
            sample.joints[j] = p[32 + j];
            std::memcpy(&sample.weights[j], p + weightOffset + j * 4, sizeof(float));
        }
        Vec3 skinned{};
        float totalWeight = 0.f;
        for (int j = 0; j < 4; ++j) {
            const unsigned joint = sample.joints[j];
            const float weight = sample.weights[j];
            if (joint >= 256 || !std::isfinite(weight) || weight <= 0.f) continue;
            const float* bone = reinterpret_cast<const float*>(
                render.bytes.data() + ACTOR_BONES_OFFSET + joint * 64);
            const Vec3 transformed = transform_point(bone, position);
            if (!finite3(transformed)) continue;
            skinned = skinned + transformed * weight;
            totalWeight += weight;
        }
        if (totalWeight < 0.01f) continue;
        sample.world = transform_point(model, skinned * (1.f / totalWeight));
        if (!finite3(sample.world)) continue;
        minimumY = std::min(minimumY, sample.world.y);
        maximumY = std::max(maximumY, sample.world.y);
        vertices.push_back(sample);
    }
    if (vertices.size() < 4 || maximumY - minimumY < 0.25f) return result;

    const float height = maximumY - minimumY;
    const float upperThreshold = minimumY + height * 0.72f;
    std::array<float, 256> jointWeight{};
    std::array<float, 256> jointY{};
    std::array<int, 256> jointCount{};
    Vec3 upperSum{};
    int upperCount = 0;
    for (const auto& sample : vertices) {
        if (sample.world.y < upperThreshold) continue;
        upperSum = upperSum + sample.world;
        ++upperCount;
        for (int j = 0; j < 4; ++j) {
            const unsigned joint = sample.joints[j];
            const float weight = sample.weights[j];
            if (joint >= 256 || !std::isfinite(weight) || weight <= 0.f) continue;
            jointWeight[joint] += weight;
            jointY[joint] += sample.world.y * weight;
            ++jointCount[joint];
        }
    }
    if (upperCount < 4) return result;
    const Vec3 upperCenter = upperSum * (1.f / upperCount);

    int bestJoint = -1;
    float bestScore = -1.f;
    for (unsigned joint = 0; joint < 256; ++joint) {
        if (jointCount[joint] < 3 || jointWeight[joint] <= 0.f) continue;
        const float averageY = jointY[joint] / jointWeight[joint];
        // Prefer the joint covering the upper mesh, with average height as a
        // tie-breaker for hair/head accessories versus a raised hand.
        const float score = jointWeight[joint] + 0.02f * jointCount[joint] + 0.001f * averageY;
        if (score > bestScore) {
            bestScore = score;
            bestJoint = static_cast<int>(joint);
        }
    }

    Vec3 minimum{1e30f, 1e30f, 1e30f}, maximum{-1e30f, -1e30f, -1e30f};
    Vec3 sum{};
    int used = 0;
    if (bestJoint >= 0) {
        for (const auto& sample : vertices) {
            float weight = 0.f;
            for (int j = 0; j < 4; ++j) {
                if (sample.joints[j] == static_cast<unsigned>(bestJoint)) weight += sample.weights[j];
            }
            if (weight < 0.25f || sample.world.y < minimumY + height * 0.45f) continue;
            sum = sum + sample.world;
            minimum.x = std::min(minimum.x, sample.world.x); minimum.y = std::min(minimum.y, sample.world.y); minimum.z = std::min(minimum.z, sample.world.z);
            maximum.x = std::max(maximum.x, sample.world.x); maximum.y = std::max(maximum.y, sample.world.y); maximum.z = std::max(maximum.z, sample.world.z);
            ++used;
        }
    }
    if (used >= 4) {
        const Vec3 center = (minimum + maximum) * 0.5f;
        // A raised hand can win the upper-joint vote. Keep the estimate near
        // the upper-mesh center rather than targeting that hand.
        if (length3(center - upperCenter) <= height * 0.45f + 0.20f) {
            result.center = center;
            result.vertices = used;
            return result;
        }
    }
    result.center = upperCenter;
    result.vertices = upperCount;
    return result;
}

static HeadEstimate estimate_head(const ActorRender& render, const std::vector<std::uint8_t>& bytes, UINT stride) {
    HeadEstimate result;
    if (!render.valid || render.self || stride < 52 || stride > 64 || bytes.size() < stride * 4) return result;
    const std::size_t count = std::min<std::size_t>(bytes.size() / stride, 65536);
    UINT weightOffset = 36;
    int bestScore = vertex_layout_score(bytes, stride, 36);
    for (UINT candidate : {40u, 48u}) {
        if (candidate + 16 > stride) continue;
        const int score = vertex_layout_score(bytes, stride, candidate);
        if (score > bestScore) { bestScore = score; weightOffset = candidate; }
    }
    if (bestScore < 4) return result;

    const float* model = reinterpret_cast<const float*>(render.bytes.data() + ACTOR_MODEL_OFFSET);
    const auto* mask = reinterpret_cast<const std::uint32_t*>(render.bytes.data() + ACTOR_HEAD_MASK_OFFSET);
    Vec3 sum{};
    Vec3 minimum{1e30f, 1e30f, 1e30f}, maximum{-1e30f, -1e30f, -1e30f};
    int used = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* p = bytes.data() + i * stride;
        float weights[4]{};
        std::memcpy(weights, p + weightOffset, sizeof(weights));
        float headWeight = 0.f;
        for (int j = 0; j < 4; ++j) {
            const unsigned joint = p[32 + j];
            if (joint < 256 && weights[j] > 0.f && (mask[joint >> 5] & (1u << (joint & 31)))) {
                headWeight += weights[j];
            }
        }
        if (headWeight < 0.30f) continue;
        Vec3 position{};
        std::memcpy(&position, p, sizeof(position));
        if (!finite3(position)) continue;
        Vec3 skinned{};
        float totalWeight = 0.f;
        for (int j = 0; j < 4; ++j) {
            const unsigned joint = p[32 + j];
            const float weight = weights[j];
            if (joint >= 256 || weight <= 0.f) continue;
            const float* bone = reinterpret_cast<const float*>(render.bytes.data() + ACTOR_BONES_OFFSET + joint * 64);
            skinned = skinned + transform_point(bone, position) * weight;
            totalWeight += weight;
        }
        if (totalWeight < 0.01f) continue;
        skinned = skinned * (1.f / totalWeight);
        const Vec3 world = transform_point(model, skinned);
        if (!finite3(world)) continue;
        sum = sum + world;
        minimum.x = std::min(minimum.x, world.x); minimum.y = std::min(minimum.y, world.y); minimum.z = std::min(minimum.z, world.z);
        maximum.x = std::max(maximum.x, world.x); maximum.y = std::max(maximum.y, world.y); maximum.z = std::max(maximum.z, world.z);
        ++used;
    }
    if (used >= 4) {
        result.center = (minimum + maximum) * 0.5f;
        result.vertices = used;
        return result;
    }
    return estimate_head_geometric(render, bytes, stride, weightOffset);
}

static void maybe_estimate_head() {
    if (g_inImGui.load() || !g_currentVertexBuffer || g_currentVertexStride < 52) return;
    ActorRender render;
    ID3D11Buffer* vertexBuffer = nullptr;
    UINT stride = 0;
    {
        std::lock_guard<std::mutex> lock(g_stateMu);
        if (!g_currentActorBody || !g_currentActorRender.valid || g_currentActorRender.self) return;
        if (g_lastHeadSerial == g_currentActorRender.serial && g_lastHeadBuffer == g_currentVertexBuffer &&
            g_lastHeadStride == g_currentVertexStride) return;
        render = g_currentActorRender;
        vertexBuffer = g_currentVertexBuffer;
        stride = g_currentVertexStride;
        g_lastHeadSerial = render.serial;
        g_lastHeadBuffer = vertexBuffer;
        g_lastHeadStride = stride;
    }

    HeadEstimate estimate;
    {
        std::lock_guard<std::mutex> lock(g_bufferMu);
        for (const auto& entry : g_buffers) {
            if (entry.buffer == vertexBuffer) {
                estimate = estimate_head(render, entry.bytes, stride);
                break;
            }
        }
    }
    if (estimate.vertices < 4 || !finite3(estimate.center)) return;
    const Vec3 d = estimate.center - render.feet;
    if (length3(d) > 5.f) return;

    std::lock_guard<std::mutex> lock(g_stateMu);
    if (!g_currentActorBody || g_currentActorRender.serial != render.serial) return;
    for (auto& actor : g_actors) {
        if (actor.serial == render.serial || (actor.frame == g_captureFrame && dot(actor.feet - render.feet, actor.feet - render.feet) < 0.16f)) {
            actor.head = estimate.center;
            actor.serial = render.serial;
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// Raw input correction
// ---------------------------------------------------------------------------
static Config config_snapshot() {
    std::lock_guard<std::mutex> lock(g_configMu);
    Config config = *g_config;
    // Silent aim is defined as a headshot correction with a restored view;
    // do not allow the UI to turn those required behaviors off.
    config.restoreCamera = true;
    config.aimHead = true;
    return config;
}

static bool find_aim_target(const Camera& camera, const Config& config, Vec3& target,
                            float& yawDelta, float& pitchDelta, float& distance) {
    if (!camera.valid) return false;
    const float maxAngle = std::max(1.f, config.aimFovDeg) * 3.14159265358979f / 180.f;
    float best = maxAngle;
    bool found = false;
    // Input is drained between presented frames. Prefer the completed snapshot;
    // only use the current capture during the initial frame before one exists.
    const std::vector<Actor>* list = !g_previousActors.empty() ? &g_previousActors : &g_actors;
    {
        for (const auto& actor : *list) {
            Vec3 point = config.aimHead ? actor.head : actor.feet + (actor.head - actor.feet) * 0.68f;
            const Vec3 to = point - camera.eye;
            const float dist = length3(to);
            if (dist < 0.25f || dist > 250.f) continue;
            const Vec3 direction = to * (1.f / dist);
            if (dot(direction, camera.forward) <= 0.05f) continue;
            const float targetYaw = std::atan2(-direction.x, -direction.z);
            const float targetPitch = std::asin(std::clamp(direction.y, -1.f, 1.f));
            const float dy = angle_delta(targetYaw, yaw_of(camera.forward));
            const float dp = targetPitch - pitch_of(camera.forward);
            const float angle = std::sqrt(dy * dy + dp * dp);
            if (angle < best) {
                best = angle;
                target = point;
                yawDelta = dy;
                pitchDelta = dp;
                distance = dist;
                found = true;
            }
        }
    }
    return found;
}

static void accumulate_input(LONG dx, LONG dy) {
    std::lock_guard<std::mutex> lock(g_stateMu);
    g_inputDx += dx;
    g_inputDy += dy;
}

static void begin_raw_batch() {
    std::lock_guard<std::mutex> lock(g_stateMu);
    const std::uint32_t frame = g_frameId.load();
    if (!g_haveRawFrame || frame != g_rawFrame) {
        // A new Present starts a new input sample. Multiple GetRawInputBuffer /
        // WM_INPUT calls within one sample must not restore a correction early.
        g_rawFrame = frame;
        g_haveRawFrame = true;
        g_batchAimAdded = false;
    }
}

static bool peek_restoration(LONG& dx, LONG& dy) {
    std::lock_guard<std::mutex> lock(g_stateMu);
    if (!g_restoreCameraEnabled.load()) {
        g_correctionDx = g_correctionDy = 0;
        g_correctionApplied = false;
        g_restorePending = false;
        return false;
    }
    if (!g_correctionApplied || g_frameId.load() == g_correctionFrame) return false;
    dx = -g_correctionDx;
    dy = -g_correctionDy;
    return true;
}

static void commit_restoration() {
    std::lock_guard<std::mutex> lock(g_stateMu);
    if (!g_correctionApplied) return;
    g_correctionDx = g_correctionDy = 0;
    g_correctionApplied = false;
    g_restorePending = false;
    g_syntheticRestorePending = false;
    g_inputModified = true;
}

static void apply_aim_if_requested(RAWINPUT* input, const Config& config) {
    if (!input || input->header.dwType != RIM_TYPEMOUSE ||
        !(input->data.mouse.usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) ||
        (input->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) return;

    std::lock_guard<std::mutex> lock(g_stateMu);
    if (g_batchAimAdded || g_correctionApplied || !config.silentAim || config.showMenu || !g_renderCamera.valid) return;
    Vec3 target{};
    float yawDelta = 0.f, pitchDelta = 0.f, distance = 0.f;
    if (!find_aim_target(g_renderCamera, config, target, yawDelta, pitchDelta, distance)) return;
    // Keep the calibrated pitch sign: openVaim negates the pitch delta when
    // invertMouseY is enabled. Using abs() here would aim in the wrong direction.
    const float sensX = (std::abs(g_yawSensitivity) > 1e-7f ? g_yawSensitivity : 0.0005f) * config.sensScale;
    const float sensY = (std::abs(g_pitchSensitivity) > 1e-7f ? g_pitchSensitivity : 0.0005f) * config.sensScale;
    if (std::abs(sensX) < 1e-7f || std::abs(sensY) < 1e-7f) return;
    const float rawX = -yawDelta / sensX;
    const float rawY = -pitchDelta / sensY;
    if (!std::isfinite(rawX) || !std::isfinite(rawY) || std::abs(rawX) > 20000.f || std::abs(rawY) > 20000.f) return;
    const LONG dx = static_cast<LONG>(std::clamp(std::lround(rawX), -20000L, 20000L));
    const LONG dy = static_cast<LONG>(std::clamp(std::lround(rawY), -20000L, 20000L));
    if (!dx && !dy) return;
    input->data.mouse.lLastX += dx;
    input->data.mouse.lLastY += dy;
    g_correctionDx += dx;
    g_correctionDy += dy;
    g_correctionFrame = g_frameId.load();
    g_restoreCamera = g_renderCamera;
    g_correctionApplied = config.restoreCamera;
    g_restorePending = config.restoreCamera;
    if (!config.restoreCamera) g_correctionDx = g_correctionDy = 0;
    g_batchAimAdded = true;
    g_inputModified = true;
}

static std::size_t raw_stride(const RAWINPUT* input) {
    const std::size_t size = input->header.dwSize ? input->header.dwSize : sizeof(RAWINPUT);
    return (size + alignof(RAWINPUT) - 1) & ~(alignof(RAWINPUT) - 1);
}

static RAWINPUT* raw_at(PRAWINPUT base, std::size_t index) {
    std::uint8_t* p = reinterpret_cast<std::uint8_t*>(base);
    for (std::size_t i = 0; i < index; ++i) {
        auto* current = reinterpret_cast<RAWINPUT*>(p);
        const std::size_t stride = raw_stride(current);
        if (!stride) return nullptr;
        p += stride;
    }
    return reinterpret_cast<RAWINPUT*>(p);
}

static void make_synthetic_mouse(RAWINPUT* output, LONG dx, LONG dy) {
    std::memset(output, 0, sizeof(*output));
    output->header.dwType = RIM_TYPEMOUSE;
    output->header.dwSize = sizeof(RAWINPUT);
    output->data.mouse.usFlags = 0; // relative motion
    output->data.mouse.lLastX = dx;
    output->data.mouse.lLastY = dy;
}

// Convert the absolute trigger used by the message-path restoration hook into
// the pending relative inverse. The engine ignores absolute mouse motion, so
// an unconsumed trigger cannot move the view by itself.
static bool consume_synthetic_absolute(RAWINPUT* input) {
    if (!input || input->header.dwType != RIM_TYPEMOUSE ||
        !(input->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) return false;
    std::lock_guard<std::mutex> lock(g_stateMu);
    if (!g_syntheticRestorePending) return false;
    g_syntheticRestorePending = false;
    input->data.mouse.usFlags = 0;
    input->data.mouse.usButtonFlags = 0;
    input->data.mouse.lLastX = input->data.mouse.lLastY = 0;
    if (g_correctionApplied && g_frameId.load() != g_correctionFrame && g_restoreCameraEnabled.load()) {
        input->data.mouse.lLastX = -g_correctionDx;
        input->data.mouse.lLastY = -g_correctionDy;
        g_correctionDx = g_correctionDy = 0;
        g_correctionApplied = false;
        g_restorePending = false;
        g_inputModified = true;
    }
    return true;
}

static bool queue_synthetic_absolute() {
    {
        std::lock_guard<std::mutex> lock(g_stateMu);
        if (!g_messageInputRequested || g_bufferedInputSeen || g_syntheticRestorePending ||
            !g_correctionApplied || g_frameId.load() == g_correctionFrame ||
            !g_restoreCameraEnabled.load()) return false;
        g_syntheticRestorePending = true;
    }

    // SendInput with an absolute move at the current cursor position creates a
    // raw-input trigger without intentionally warping the pointer. The hook
    // replaces it with a relative inverse before the engine reads it.
    POINT cursor{};
    GetCursorPos(&cursor);
    const int left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const auto normalize = [](LONG value, int origin, int extent) -> LONG {
        if (extent <= 1) return 32768;
        const long long normalized = (static_cast<long long>(value) - origin) * 65535LL / (extent - 1);
        return static_cast<LONG>(std::clamp<long long>(normalized, 0, 65535));
    };
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = normalize(cursor.x, left, width);
    input.mi.dy = normalize(cursor.y, top, height);
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | NX_MOUSEEVENTF_VIRTUAL_DESKTOP;
    if (SendInput(1, &input, sizeof(input)) != 1) {
        std::lock_guard<std::mutex> lock(g_stateMu);
        g_syntheticRestorePending = false;
        return false;
    }
    return true;
}

static BOOL WINAPI hkPeekMessageW(LPMSG message, HWND hwnd, UINT minimum, UINT maximum, UINT remove) {
    if (!originalPeekMessageW) return FALSE;
    const bool inputRead = minimum == WM_INPUT && maximum == WM_INPUT && (remove & PM_REMOVE);
    if (inputRead) {
        std::lock_guard<std::mutex> lock(g_stateMu);
        g_messageInputRequested = true;
    }
    const BOOL result = originalPeekMessageW(message, hwnd, minimum, maximum, remove);
    if (result || !inputRead || !queue_synthetic_absolute()) return result;
    // SendInput queues the trigger; retrieve it through the original API so
    // normal message ordering and the engine's own message pump stay intact.
    return originalPeekMessageW(message, hwnd, minimum, maximum, remove);
}

static UINT WINAPI hkGetRawInputBuffer(PRAWINPUT data, PUINT size, UINT headerSize) {
    if (!originalGetRawInputBuffer) return 0;
    const UINT capacity = size ? *size : 0;
    const UINT result = originalGetRawInputBuffer(data, size, headerSize);
    if (result == static_cast<UINT>(-1) || !data || !size) return result;
    {
        std::lock_guard<std::mutex> lock(g_stateMu);
        g_bufferedInputSeen = true;
    }
    begin_raw_batch();

    std::size_t count = result;
    std::size_t offset = 0;
    bool syntheticHandled = false;
    if (count) {
        for (std::size_t i = 0; i < count; ++i) {
            RAWINPUT* current = raw_at(data, i);
            if (!current) break;
            if (current->header.dwType == RIM_TYPEMOUSE) {
                if (consume_synthetic_absolute(current)) {
                    syntheticHandled = true;
                } else if (!(current->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                    accumulate_input(current->data.mouse.lLastX, current->data.mouse.lLastY);
                }
            }
            const std::size_t stride = raw_stride(current);
            if (!stride) break;
            offset += stride;
        }
    }

    LONG restoreX = 0, restoreY = 0;
    // A consumed absolute trigger already carries the inverse. Do not add a
    // second inverse to the same batch.
    const bool restore = !syntheticHandled && peek_restoration(restoreX, restoreY);

    // If there is no mouse report, synthesize the inverse delta so the engine's
    // camera is restored even when the player held the mouse perfectly still.
    bool insertedRestore = false;
    if (restore) {
        RAWINPUT* firstMouse = nullptr;
        for (std::size_t i = 0; i < count; ++i) {
            RAWINPUT* current = raw_at(data, i);
            if (current && current->header.dwType == RIM_TYPEMOUSE &&
                !(current->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
                firstMouse = current;
                break;
            }
        }
        if (firstMouse) {
            firstMouse->data.mouse.lLastX += restoreX;
            firstMouse->data.mouse.lLastY += restoreY;
            insertedRestore = true;
        } else if (offset + sizeof(RAWINPUT) <= capacity) {
            make_synthetic_mouse(raw_at(data, count), restoreX, restoreY);
            ++count;
            insertedRestore = true;
        }
    }

    // Commit the old inverse before processing a possible new shot in this batch;
    // otherwise a new correction could be mistaken for the old one and erased.
    if (insertedRestore) commit_restoration();

    const Config config = config_snapshot();
    for (std::size_t i = 0; i < count; ++i) {
        RAWINPUT* current = raw_at(data, i);
        if (current) apply_aim_if_requested(current, config);
    }
    return static_cast<UINT>(count);
}

static UINT WINAPI hkGetRawInputData(HRAWINPUT raw, UINT command, LPVOID data, PUINT size, UINT headerSize) {
    if (!originalGetRawInputData) return static_cast<UINT>(-1);
    const UINT result = originalGetRawInputData(raw, command, data, size, headerSize);
    if (command != RID_INPUT || result == static_cast<UINT>(-1) || !data || !size) return result;
    auto* input = static_cast<RAWINPUT*>(data);
    if (input->header.dwType != RIM_TYPEMOUSE) return result;

    begin_raw_batch();
    if (consume_synthetic_absolute(input)) return result;
    if (!(input->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
        accumulate_input(input->data.mouse.lLastX, input->data.mouse.lLastY);
    }
    LONG restoreX = 0, restoreY = 0;
    if (!(input->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE) && peek_restoration(restoreX, restoreY)) {
        input->data.mouse.lLastX += restoreX;
        input->data.mouse.lLastY += restoreY;
        commit_restoration();
    }
    apply_aim_if_requested(input, config_snapshot());
    return result;
}

// ---------------------------------------------------------------------------
// D3D11 hooks
// ---------------------------------------------------------------------------
static void STDMETHODCALLTYPE hkUpdateSubresource(ID3D11DeviceContext* context,
    ID3D11Resource* resource, UINT subresource, const D3D11_BOX* box,
    const void* source, UINT rowPitch, UINT depthPitch) {
    const auto original = reinterpret_cast<UpdateSubresource_t>(
        find_vtable_original(context, VT_UPDATESUBRESOURCE, reinterpret_cast<void*>(originalUpdateSubresource)));
    if (!original) return;
    if (g_inImGui.load() || !source || !resource) {
        original(context, resource, subresource, box, source, rowPitch, depthPitch);
        return;
    }

    D3D11_RESOURCE_DIMENSION resourceDimension = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    if (source && resource) resource->GetType(&resourceDimension);
    if (source && resource && resourceDimension == D3D11_RESOURCE_DIMENSION_BUFFER) {
        auto* buffer = static_cast<ID3D11Buffer*>(resource);
        D3D11_BUFFER_DESC desc{};
        buffer->GetDesc(&desc);
        if (!(desc.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
            original(context, resource, subresource, box, source, rowPitch, depthPitch);
            return;
        }
        const UINT bytes = desc.ByteWidth;
        const auto* input = static_cast<const std::uint8_t*>(source);
        Camera decoded;
        const bool isActor = bytes == ACTOR_CB_BYTES;
        const bool isScene = bytes == SCENE_CB_BYTES;
        const bool isFrame = !isActor && bytes >= FRAME_MIN_BYTES && bytes <= 32768 &&
            decode_frame_constants(input, bytes, decoded);
        const bool isSceneCamera = !isActor && !isFrame && isScene &&
            decode_scene_constants(input, bytes, decoded);

        if (isActor) {
            capture_actor(input);
        } else {
            bool restoreFrame = false;
            bool restoreScene = false;
            Camera restoreCamera;
            {
                std::lock_guard<std::mutex> lock(g_stateMu);
                // Agent lighting also uploads a 176-byte SceneConstants buffer.
                // Its projection can be rolled, while FrameConstants explicitly
                // stores the unrolled aiming basis. Keep frame data authoritative
                // and use scene data only when no frame camera has been seen.
                const bool sceneMatches = isSceneCamera &&
                    (!g_haveRenderCamera || projections_close(decoded.vp, g_engineCamera.vp));
                const bool acceptScene = sceneMatches && (!g_haveRenderCamera || !g_cameraFromFrame);
                if (isFrame || acceptScene) {
                    const Camera previousEngine = g_engineCamera;
                    const bool hadCamera = g_haveRenderCamera;
                    g_engineCamera = decoded;
                    g_cameraFromFrame = isFrame;
                    if (g_restorePending && g_restoreCamera.valid && g_restoreCameraEnabled.load()) {
                        restoreCamera = g_restoreCamera;
                        if (isFrame) {
                            restoreFrame = true;
                            g_renderCamera = g_restoreCamera;
                        } else if (hadCamera && projections_close(decoded.vp, previousEngine.vp)) {
                            restoreScene = true;
                            g_renderCamera = g_restoreCamera;
                        } else {
                            g_renderCamera = decoded;
                        }
                    } else {
                        g_renderCamera = decoded;
                    }
                    g_haveRenderCamera = true;
                } else if (sceneMatches && g_cameraFromFrame &&
                           g_restorePending && g_restoreCamera.valid && g_restoreCameraEnabled.load()) {
                    // The scene pass uses the same rolled VP as the frame pass.
                    // Restore that VP without replacing the frame's explicit basis.
                    restoreCamera = g_restoreCamera;
                    restoreScene = true;
                    g_renderCamera = g_restoreCamera;
                }
            }

            // UpdateSubresource takes a const source pointer. Never modify the
            // engine-owned upload in place: it may be read-only.
            if (restoreFrame || restoreScene) {
                std::vector<std::uint8_t> patched(input, input + bytes);
                if (restoreFrame) patch_frame_camera(patched.data(), restoreCamera);
                else patch_scene_camera(patched.data(), restoreCamera);
                original(context, resource, subresource, box, patched.data(), rowPitch, depthPitch);
                return;
            }
        }
    }
    original(context, resource, subresource, box, source, rowPitch, depthPitch);
}

static HRESULT STDMETHODCALLTYPE hkCreateBuffer(ID3D11Device* device,
    const D3D11_BUFFER_DESC* desc, const D3D11_SUBRESOURCE_DATA* initial, ID3D11Buffer** output) {
    const auto original = reinterpret_cast<CreateBuffer_t>(
        find_vtable_original(device, VT_CREATE_BUFFER, reinterpret_cast<void*>(originalCreateBuffer)));
    if (!original) return E_FAIL;
    const HRESULT result = original(device, desc, initial, output);
    if (SUCCEEDED(result) && output && *output && desc && initial && initial->pSysMem &&
        (desc->BindFlags & D3D11_BIND_VERTEX_BUFFER) && desc->ByteWidth >= 52 &&
        desc->ByteWidth <= 4 * 1024 * 1024 && !g_inImGui.load()) {
        std::lock_guard<std::mutex> lock(g_bufferMu);
        if (g_bufferBytes + desc->ByteWidth < 64 * 1024 * 1024) {
            BufferEntry entry;
            entry.buffer = *output;
            entry.bytes.resize(desc->ByteWidth);
            std::memcpy(entry.bytes.data(), initial->pSysMem, desc->ByteWidth);
            g_bufferBytes += desc->ByteWidth;
            g_buffers.push_back(std::move(entry));
        }
    }
    return result;
}

static void STDMETHODCALLTYPE hkIASetVertexBuffers(ID3D11DeviceContext* context,
    UINT startSlot, UINT count, ID3D11Buffer* const* buffers, const UINT* strides, const UINT* offsets) {
    const auto original = reinterpret_cast<IASetVertexBuffers_t>(
        find_vtable_original(context, VT_IASETVERTEXBUFFERS, reinterpret_cast<void*>(originalIASetVertexBuffers)));
    if (original) original(context, startSlot, count, buffers, strides, offsets);
    if (startSlot == 0 && count && buffers && buffers[0] && !g_inImGui.load()) {
        {
            std::lock_guard<std::mutex> lock(g_stateMu);
            g_currentVertexBuffer = buffers[0];
            g_currentVertexStride = strides ? strides[0] : 0;
            g_currentVertexOffset = offsets ? offsets[0] : 0;
        }
        maybe_estimate_head();
    }
}

static void patch_context_methods(ID3D11DeviceContext* context) {
    if (!context) return;
    void** updateOriginal = originalUpdateSubresource ? nullptr : reinterpret_cast<void**>(&originalUpdateSubresource);
    void** vertexOriginal = originalIASetVertexBuffers ? nullptr : reinterpret_cast<void**>(&originalIASetVertexBuffers);
    patch_vtable(context, VT_UPDATESUBRESOURCE, reinterpret_cast<void*>(&hkUpdateSubresource), updateOriginal);
    patch_vtable(context, VT_IASETVERTEXBUFFERS, reinterpret_cast<void*>(&hkIASetVertexBuffers), vertexOriginal);
}

static HRESULT STDMETHODCALLTYPE hkContextQueryInterface(ID3D11DeviceContext* context,
    REFIID id, void** output) {
    const auto original = reinterpret_cast<ContextQueryInterface_t>(
        find_vtable_original(context, 0, reinterpret_cast<void*>(originalContextQueryInterface)));
    if (!original) return E_FAIL;
    const HRESULT result = original(context, id, output);
    if (SUCCEEDED(result) && output && *output) {
        // The engine asks for ID3D11DeviceContext1 after device creation. Patch
        // the returned interface as well as the initial immediate context.
        patch_context_methods(static_cast<ID3D11DeviceContext*>(*output));
    }
    return result;
}

static void patch_factory_methods(void* factory) {
    if (!factory) return;
    IDXGIFactory2* factory2 = nullptr;
    auto* unknown = static_cast<IUnknown*>(factory);
    if (SUCCEEDED(unknown->QueryInterface(IID_IDXGIFactory2,
            reinterpret_cast<void**>(&factory2))) && factory2) {
        patch_vtable(factory2, VT_CREATESWAPCHAINFORHWND,
            reinterpret_cast<void*>(&hkCreateSwapChainForHwnd),
            reinterpret_cast<void**>(&originalCreateSwapChainForHwnd));
        factory2->Release();
    }
}

static HRESULT STDMETHODCALLTYPE hkDeviceQueryInterface(ID3D11Device* device,
    REFIID id, void** output) {
    const auto original = reinterpret_cast<DeviceQueryInterface_t>(
        find_vtable_original(device, VT_QUERYINTERFACE, reinterpret_cast<void*>(originalDeviceQueryInterface)));
    if (!original) return E_FAIL;
    const HRESULT result = original(device, id, output);
    const bool dxgiDevice = IsEqualIID(id, IID_IDXGIDevice) ||
        IsEqualIID(id, IID_IDXGIDevice1) || IsEqualIID(id, IID_IDXGIDevice2);
    if (SUCCEEDED(result) && output && *output && dxgiDevice) {
        // The engine obtains its factory through IDXGIDevice -> IDXGIAdapter ->
        // GetParent, not necessarily through CreateDXGIFactory1. These slots
        // belong to IDXGIDevice, not to the ID3D11Device vtable.
        patch_vtable(*output, VT_GETADAPTER, reinterpret_cast<void*>(&hkGetAdapter),
            reinterpret_cast<void**>(&originalGetAdapter));
        patch_vtable(*output, VT_GETPARENT, reinterpret_cast<void*>(&hkDxgiDeviceGetParent),
            reinterpret_cast<void**>(&originalDxgiDeviceGetParent));
    }
    return result;
}

static HRESULT STDMETHODCALLTYPE hkGetAdapter(IDXGIDevice* device, IDXGIAdapter** adapter) {
    const auto original = reinterpret_cast<GetAdapter_t>(
        find_vtable_original(device, VT_GETADAPTER, reinterpret_cast<void*>(originalGetAdapter)));
    if (!original) return E_FAIL;
    const HRESULT result = original(device, adapter);
    if (SUCCEEDED(result) && adapter && *adapter) {
        patch_vtable(*adapter, VT_GETPARENT, reinterpret_cast<void*>(&hkAdapterGetParent),
            reinterpret_cast<void**>(&originalAdapterGetParent));
    }
    return result;
}

static HRESULT STDMETHODCALLTYPE hkDxgiDeviceGetParent(IDXGIDevice* device,
    REFIID id, void** output) {
    const auto original = reinterpret_cast<DxgiDeviceGetParent_t>(
        find_vtable_original(device, VT_GETPARENT, reinterpret_cast<void*>(originalDxgiDeviceGetParent)));
    if (!original) return E_FAIL;
    const HRESULT result = original(device, id, output);
    if (SUCCEEDED(result) && output && *output && IsEqualIID(id, IID_IDXGIAdapter)) {
        patch_vtable(*output, VT_GETPARENT, reinterpret_cast<void*>(&hkAdapterGetParent),
            reinterpret_cast<void**>(&originalAdapterGetParent));
    }
    return result;
}

static HRESULT STDMETHODCALLTYPE hkAdapterGetParent(IDXGIAdapter* adapter,
    REFIID id, void** output) {
    const auto original = reinterpret_cast<AdapterGetParent_t>(
        find_vtable_original(adapter, VT_GETPARENT, reinterpret_cast<void*>(originalAdapterGetParent)));
    if (!original) return E_FAIL;
    const HRESULT result = original(adapter, id, output);
    if (SUCCEEDED(result) && output && *output) {
        // GetParent on an adapter returns its DXGI factory. Patch the factory
        // before the engine calls CreateSwapChainForHwnd on it.
        patch_factory_methods(*output);
    }
    return result;
}

static void patch_device_methods(ID3D11Device* device) {
    if (!device) return;
    patch_vtable(device, VT_CREATE_BUFFER, reinterpret_cast<void*>(&hkCreateBuffer),
        reinterpret_cast<void**>(&originalCreateBuffer));
    patch_vtable(device, VT_QUERYINTERFACE, reinterpret_cast<void*>(&hkDeviceQueryInterface),
        reinterpret_cast<void**>(&originalDeviceQueryInterface));
}

static HRESULT WINAPI hkD3D11CreateDevice(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType,
    HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT levelCount, UINT sdkVersion,
    ID3D11Device** device, D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** immediateContext) {
    if (!originalD3D11CreateDevice) return E_FAIL;
    const HRESULT result = originalD3D11CreateDevice(adapter, driverType, software, flags, levels,
        levelCount, sdkVersion, device, featureLevel, immediateContext);
    if (SUCCEEDED(result) && device && *device) {
        ID3D11Device* created = *device;
        // Patch this device for the DXGI chain, but do not adopt it globally.
        // openVaim's capture mirror creates a second device; the top-level
        // swap chain will select the real game device later.
        patch_device_methods(created);
        ID3D11DeviceContext* context = nullptr;
        created->GetImmediateContext(&context);
        if (context) {
            patch_context_methods(context);
            patch_vtable(context, 0, reinterpret_cast<void*>(&hkContextQueryInterface),
                reinterpret_cast<void**>(&originalContextQueryInterface));
            context->Release();
        }
        set_status_message("D3D11 device hooked");
    }
    return result;
}

// ---------------------------------------------------------------------------
// DXGI hooks and ImGui overlay
// ---------------------------------------------------------------------------
static LRESULT WINAPI window_hook(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    if (g_imguiReady && ImGui_ImplWin32_WndProcHandler(hwnd, message, wParam, lParam)) return 1;
    if (g_originalWndProc) return CallWindowProcW(g_originalWndProc, hwnd, message, wParam, lParam);
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

static void style_overlay() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 12.f;
    s.FrameRounding = 7.f;
    s.PopupRounding = 8.f;
    s.ChildRounding = 9.f;
    s.ScrollbarRounding = 6.f;
    s.GrabRounding = 6.f;
    s.WindowBorderSize = 1.f;
    s.FrameBorderSize = 1.f;
    s.WindowPadding = ImVec2(16.f, 14.f);
    s.FramePadding = ImVec2(10.f, 6.f);
    s.ItemSpacing = ImVec2(10.f, 8.f);
    s.Colors[ImGuiCol_WindowBg] = ImVec4(0.045f, 0.035f, 0.075f, 0.97f);
    s.Colors[ImGuiCol_ChildBg] = ImVec4(0.065f, 0.050f, 0.105f, 0.95f);
    s.Colors[ImGuiCol_FrameBg] = ImVec4(0.105f, 0.080f, 0.165f, 0.90f);
    s.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.175f, 0.110f, 0.275f, 0.95f);
    s.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.300f, 0.130f, 0.500f, 0.98f);
    s.Colors[ImGuiCol_Header] = ImVec4(0.310f, 0.120f, 0.520f, 0.75f);
    s.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.470f, 0.200f, 0.780f, 0.90f);
    s.Colors[ImGuiCol_HeaderActive] = ImVec4(0.620f, 0.270f, 1.000f, 1.00f);
    s.Colors[ImGuiCol_Button] = ImVec4(0.290f, 0.110f, 0.500f, 0.85f);
    s.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.460f, 0.190f, 0.760f, 0.95f);
    s.Colors[ImGuiCol_ButtonActive] = ImVec4(0.620f, 0.270f, 1.000f, 1.00f);
    s.Colors[ImGuiCol_SliderGrab] = ImVec4(0.690f, 0.330f, 1.000f, 1.00f);
    s.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.850f, 0.600f, 1.000f, 1.00f);
    s.Colors[ImGuiCol_CheckMark] = ImVec4(0.780f, 0.450f, 1.000f, 1.00f);
    s.Colors[ImGuiCol_Border] = ImVec4(0.360f, 0.180f, 0.580f, 0.65f);
    s.Colors[ImGuiCol_TitleBg] = ImVec4(0.075f, 0.050f, 0.130f, 0.98f);
    s.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.150f, 0.075f, 0.280f, 0.98f);
    s.Colors[ImGuiCol_Separator] = ImVec4(0.330f, 0.160f, 0.540f, 0.60f);
    s.Colors[ImGuiCol_Text] = ImVec4(0.93f, 0.90f, 0.98f, 1.00f);
    s.Colors[ImGuiCol_TextDisabled] = ImVec4(0.55f, 0.48f, 0.66f, 1.00f);
    ImGui::GetIO().FontGlobalScale = 1.1f;
}

static bool project_point(const Camera& camera, Vec3 point, float width, float height,
                          float& x, float& y, float& depth) {
    if (!camera.valid) return false;
    const float* m = camera.vp;
    const float clipX = point.x * m[0] + point.y * m[4] + point.z * m[8] + m[12];
    const float clipY = point.x * m[1] + point.y * m[5] + point.z * m[9] + m[13];
    const float clipW = point.x * m[3] + point.y * m[7] + point.z * m[11] + m[15];
    if (clipW <= 0.05f || !std::isfinite(clipW)) return false;
    x = (clipX / clipW * 0.5f + 0.5f) * width;
    y = (0.5f - clipY / clipW * 0.5f) * height;
    depth = dot(point - camera.eye, camera.forward);
    return std::isfinite(x) && std::isfinite(y) && x > -300.f && x < width + 300.f &&
        y > -300.f && y < height + 300.f;
}

static void draw_esp(const std::vector<Actor>& actors, const Camera& camera, const Config& config,
                     float width, float height) {
    if (config.espMode == 0 || !camera.valid) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    const auto point = [&](float x, float y) { return ImVec2(origin.x + x, origin.y + y); };
    const float centerX = width * 0.5f, centerY = height * 0.5f;

    if (config.espFovCircle) {
        const float radius = std::tan(config.aimFovDeg * 3.14159265358979f / 180.f) /
            std::max(camera.tanY, 0.05f) * height * 0.5f;
        draw->AddCircle(point(centerX, centerY), radius, IM_COL32(168, 85, 247, 90), 64, 1.f);
    }

    for (const auto& actor : actors) {
        float footX = 0.f, footY = 0.f, headX = 0.f, headY = 0.f, footDepth = 0.f, headDepth = 0.f;
        if (!project_point(camera, actor.feet, width, height, footX, footY, footDepth)) continue;
        project_point(camera, actor.head, width, height, headX, headY, headDepth);
        const float boxHeight = std::max(12.f, footY - headY);
        const float halfWidth = std::max(4.f, boxHeight * 0.27f);
        const ImU32 color = actor.frame + 2 >= g_frameId.load()
            ? IM_COL32(185, 88, 255, 235) : IM_COL32(115, 78, 160, 170);
        if (config.espBox) {
            draw->AddRect(point(footX - halfWidth, headY - boxHeight * 0.06f),
                point(footX + halfWidth, footY), color, 2.f, 0, 1.4f);
            if (config.espMode == 2) {
                draw->AddLine(point(footX - halfWidth, headY + boxHeight * 0.42f),
                    point(footX + halfWidth, headY + boxHeight * 0.42f), color, 1.f);
                draw->AddLine(point(footX, headY), point(footX, footY), IM_COL32(185, 88, 255, 65), 1.f);
            }
        }
        if (config.espHead) {
            const float radius = std::clamp(boxHeight * 0.11f, 3.f, 18.f);
            draw->AddCircle(point(headX, headY), radius, IM_COL32(255, 64, 118, 245), 16, 1.6f);
            draw->AddCircleFilled(point(headX, headY), 1.5f, IM_COL32(255, 64, 118, 245));
        }
        if (config.espSnapline) {
            draw->AddLine(point(centerX, height), point(footX, footY), IM_COL32(168, 85, 247, 110), 1.f);
        }
        if (config.espDistance) {
            char text[32];
            std::snprintf(text, sizeof(text), "%.0fm", std::max(0.f, footDepth));
            draw->AddText(point(footX - halfWidth, footY + 3.f), IM_COL32(235, 220, 255, 230), text);
        }
    }

    Vec3 target{};
    float yaw = 0.f, pitch = 0.f, distance = 0.f;
    bool targetFound = false;
    if (config.silentAim) {
        std::lock_guard<std::mutex> lock(g_stateMu);
        targetFound = find_aim_target(camera, config, target, yaw, pitch, distance);
    }
    if (targetFound) {
        draw->AddCircle(point(centerX, centerY), 6.f, IM_COL32(255, 64, 118, 220), 16, 1.4f);
    }
}

static void draw_menu() {
    Config statusConfig;
    int actors = 0;
    bool cameraValid = false;
    float sensitivity = 0.f;
    bool calibrated = false;
    {
        std::lock_guard<std::mutex> lock(g_stateMu);
        actors = static_cast<int>(g_previousActors.size());
        cameraValid = g_haveRenderCamera;
        sensitivity = g_yawSensitivity;
        calibrated = g_calibrated;
    }
    {
        std::lock_guard<std::mutex> lock(g_configMu);
        statusConfig = *g_config;
    }
    if (!statusConfig.showMenu) return;

    std::lock_guard<std::mutex> lock(g_configMu);
    ImGui::SetNextWindowSize(ImVec2(440.f, 530.f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(24.f, 24.f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("NxVaim  //  OPENVAIM", nullptr,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 topLeft = ImGui::GetWindowPos();
    const ImVec2 topRight(topLeft.x + ImGui::GetWindowWidth(), topLeft.y + 64.f);
    draw->AddRectFilledMultiColor(topLeft, topRight, IM_COL32(78, 20, 140, 255),
        IM_COL32(30, 12, 56, 255), IM_COL32(30, 12, 56, 255), IM_COL32(78, 20, 140, 255));
    draw->AddRectFilled(ImVec2(topLeft.x, topRight.y - 2.f), topRight, IM_COL32(168, 85, 247, 255));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 30.f);
    ImGui::TextColored(ImVec4(0.80f, 0.48f, 1.f, 1.f), "N");
    ImGui::SameLine();
    ImGui::Text("NXVAIM");
    ImGui::SameLine(ImGui::GetWindowWidth() - 112.f);
    ImGui::TextColored(ImVec4(0.35f, 0.95f, 0.55f, 1.f), "INJECTED");
    ImGui::Separator();
    ImGui::TextDisabled("RShift toggles this menu  |  %.0f fps  |  %d targets", g_fps, actors);
    ImGui::Separator();

    if (ImGui::BeginTabBar("NxTabs")) {
        if (ImGui::BeginTabItem("AIM")) {
            ImGui::Spacing();
            ImGui::Checkbox("Silent Aim", &g_config->silentAim);
            ImGui::SameLine();
            ImGui::TextDisabled("(camera stays still)");
            ImGui::TextDisabled("Target: closest enemy head  |  camera restoration: always on");
            ImGui::SliderFloat("FOV radius", &g_config->aimFovDeg, 3.f, 90.f, "%.0f deg");
            ImGui::SliderFloat("Sensitivity scale", &g_config->sensScale, 0.25f, 4.f, "%.2fx");
            ImGui::Spacing();
            ImGui::TextDisabled("Auto sensitivity: %.6f rad/count (%s)", sensitivity,
                calibrated ? "calibrated" : "move mouse to calibrate");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("VISUALS")) {
            ImGui::Spacing();
            const char* modes[] = {"Off", "Boxes + Head", "Full ESP"};
            ImGui::Combo("ESP mode", &g_config->espMode, modes, IM_ARRAYSIZE(modes));
            ImGui::Checkbox("Bounding box", &g_config->espBox);
            ImGui::Checkbox("Head marker", &g_config->espHead);
            ImGui::Checkbox("Snapline", &g_config->espSnapline);
            ImGui::Checkbox("Distance", &g_config->espDistance);
            ImGui::Checkbox("FOV circle", &g_config->espFovCircle);
            ImGui::SliderInt("ESP refresh", &g_config->espHz, 30, 144, "%d Hz");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("STATUS")) {
            ImGui::Spacing();
            ImGui::Text("Engine PID: %lu", static_cast<unsigned long>(GetCurrentProcessId()));
            ImGui::Text("Camera: %s", cameraValid ? "FrameConstants OK" : "waiting for frame");
            ImGui::Text("Captured targets: %d", actors);
            ImGui::Text("Sensitivity: %.6f", sensitivity);
            ImGui::Text("Frames: %u", g_frameId.load());
            ImGui::Spacing();
            if (ImGui::Button("Reset calibration")) {
                std::lock_guard<std::mutex> stateLock(g_stateMu);
                g_calibrated = false;
                g_calibratedYaw = false;
                g_calibratedPitch = false;
                g_haveCalibrationCamera = false;
                g_yawSensitivity = 0.0005f;
                g_pitchSensitivity = 0.0005f;
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

static void calibrate_from_present(const Camera& camera, const Config& config) {
    // Called with g_stateMu held by render_overlay. Always advance the reference
    // camera, even on an aim/restoration frame, so the next normal mouse sample
    // is measured from the visible (restored) orientation.
    if (camera.valid) {
        const float yaw = yaw_of(camera.forward);
        const float pitch = pitch_of(camera.forward);
        const bool canMeasure = !g_inputModified && !g_restorePending && g_haveCalibrationCamera;
        if (canMeasure) {
            const float dyaw = angle_delta(yaw, g_calibrationYaw);
            const float dpitch = pitch - g_calibrationPitch;
            // X and Y calibrate independently; a horizontal-only mouse movement
            // is enough to calibrate yaw, and vice versa.
            if (std::abs(g_inputDx) >= 3) {
                const float measuredYaw = -dyaw / static_cast<float>(g_inputDx);
                if (std::isfinite(measuredYaw) && std::abs(measuredYaw) > 1e-6f && std::abs(measuredYaw) < 0.05f) {
                    g_yawSensitivity = g_calibratedYaw
                        ? g_yawSensitivity * 0.8f + measuredYaw * 0.2f : measuredYaw;
                    g_calibratedYaw = true;
                }
            }
            if (std::abs(g_inputDy) >= 3) {
                const float measuredPitch = -dpitch / static_cast<float>(g_inputDy);
                if (std::isfinite(measuredPitch) && std::abs(measuredPitch) > 1e-6f && std::abs(measuredPitch) < 0.05f) {
                    g_pitchSensitivity = g_calibratedPitch
                        ? g_pitchSensitivity * 0.8f + measuredPitch * 0.2f : measuredPitch;
                    g_calibratedPitch = true;
                }
            }
            g_calibrated = g_calibratedYaw || g_calibratedPitch;
        }
        g_calibrationYaw = yaw;
        g_calibrationPitch = pitch;
        g_haveCalibrationCamera = true;
    }
    g_inputDx = g_inputDy = 0;
    g_inputModified = false;
    (void)config;
}

static void render_overlay() {
    if (!g_device || !g_context || !g_hwnd || g_imguiFailed) return;
    const Config config = config_snapshot();
    g_restoreCameraEnabled.store(config.restoreCamera);

    const bool rShift = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
    const bool insert = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
    if ((rShift && !g_lastRShift) || (insert && !g_lastInsert)) {
        std::lock_guard<std::mutex> lock(g_configMu);
        g_config->showMenu = !g_config->showMenu;
    }
    g_lastRShift = rShift;
    g_lastInsert = insert;

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double frameMs = double(now.QuadPart - g_lastPresent.QuadPart) * 1000.0 / double(g_frequency.QuadPart);
    if (frameMs > 0.1f && frameMs < 1000.f) g_fps = g_fps * 0.85f + float(1000.0 / frameMs) * 0.15f;
    g_lastPresent = now;
    const double overlayMs = double(now.QuadPart - g_lastOverlay.QuadPart) * 1000.0 / double(g_frequency.QuadPart);
    const bool drawOverlay = overlayMs >= 1000.0 / std::max(1, config.espHz);

    Camera camera;
    std::vector<Actor> actors;
    {
        std::lock_guard<std::mutex> lock(g_stateMu);
        camera = g_renderCamera;
        // Present happens after the engine's render uploads, so prefer the
        // current capture and fall back to the last completed one for a frame
        // with no actor uploads.
        actors = !g_actors.empty() ? g_actors : g_previousActors;
        calibrate_from_present(camera, config);
    }

    const std::uint32_t frame = g_frameId.fetch_add(1) + 1;
    {
        std::lock_guard<std::mutex> lock(g_stateMu);
        g_captureFrame = frame;
        // This is the snapshot used by the next input drain. Do not combine it
        // with actors uploaded later in the next render pass.
        g_previousActors = g_actors;
        g_actors.clear();
    }
    update_status();
    if (!drawOverlay) return;
    g_lastOverlay = now;

    g_inImGui.store(true);
    if (!g_imguiReady) {
        ImGui::CreateContext();
        style_overlay();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 17.f)) {
            io.Fonts->AddFontDefault();
        }
        const bool win32Ready = ImGui_ImplWin32_Init(g_hwnd);
        const bool dx11Ready = win32Ready && ImGui_ImplDX11_Init(g_device, g_context);
        if (!dx11Ready) {
            if (win32Ready) ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            g_imguiFailed = true;
            g_inImGui.store(false);
            set_status_message("ImGui initialization failed; see loader status");
            return;
        }
        g_imguiReady = true;
        // Do not run the input hooks during engine startup. Enable them only
        // after the renderer and overlay are known to be initialized.
        install_input_iat_hooks();
        set_status_message("ImGui overlay ready; press RShift");
    }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();

    ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGui::Begin("##nx_esp", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    draw_esp(actors, camera, config, ImGui::GetIO().DisplaySize.x, ImGui::GetIO().DisplaySize.y);
    ImGui::End();
    draw_menu();
    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g_inImGui.store(false);
}

struct EngineWindowSearch {
    DWORD pid = 0;
    HWND found = nullptr;
};

static BOOL CALLBACK find_engine_window_proc(HWND hwnd, LPARAM parameter) {
    auto* search = reinterpret_cast<EngineWindowSearch*>(parameter);
    if (!IsWindowVisible(hwnd)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == search->pid && GetWindowTextLengthW(hwnd) > 0) {
        search->found = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND find_engine_window() {
    const DWORD pid = GetCurrentProcessId();
    if (HWND foreground = GetForegroundWindow()) {
        DWORD foregroundPid = 0;
        GetWindowThreadProcessId(foreground, &foregroundPid);
        if (foregroundPid == pid && IsWindowVisible(foreground)) return foreground;
    }
    EngineWindowSearch search{pid, nullptr};
    EnumWindows(&find_engine_window_proc, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

static void adopt_swapchain_device(IDXGISwapChain* swapchain) {
    if (!swapchain) return;
    ID3D11Device* adopted = nullptr;
    if (FAILED(swapchain->GetDevice(IID_ID3D11Device, reinterpret_cast<void**>(&adopted))) || !adopted) return;
    if (g_imguiReady && g_device && g_device != adopted) {
        // ImGui_ImplDX11 retains the device and context passed at initialization.
        // Never replace those behind its back; keep the game alive and disable
        // only the overlay if the engine recreates its renderer device.
        adopted->Release();
        g_imguiFailed = true;
        g_imguiReady = false;
        g_inImGui.store(false);
        set_status_message("Renderer device changed; overlay disabled");
        return;
    }
    if (g_device != adopted) {
        if (g_device) g_device->Release();
        g_device = adopted; // GetDevice returned an owned reference.
        if (g_context) {
            g_context->Release();
            g_context = nullptr;
        }
    } else {
        adopted->Release();
    }
    if (g_device) patch_device_methods(g_device);
    if (g_device && !g_context) {
        ID3D11DeviceContext* adoptedContext = nullptr;
        g_device->GetImmediateContext(&adoptedContext);
        if (adoptedContext) {
            g_context = adoptedContext;
            patch_context_methods(g_context);
            patch_vtable(g_context, 0, reinterpret_cast<void*>(&hkContextQueryInterface),
                reinterpret_cast<void**>(&originalContextQueryInterface));
        }
    }
}

static void adopt_present_runtime(IDXGISwapChain* swapchain) {
    if (!swapchain) return;
    if (!g_swapchain) {
        g_swapchain = swapchain;
        g_swapchain->AddRef();
    }
    if (!g_device || !g_context) adopt_swapchain_device(swapchain);
    if (!g_hwnd) {
        g_hwnd = find_engine_window();
        if (g_hwnd && !g_originalWndProc) {
            g_originalWndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(g_hwnd, GWLP_WNDPROC));
            SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_hook));
        }
    }
}

static bool is_overlay_window(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId()) return false;
    // openVaim's capture mirror is a WS_CHILD window. The real renderer window
    // is top-level (WS_OVERLAPPEDWINDOW or WS_POPUP).
    const LONG style = static_cast<LONG>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    return (style & WS_CHILD) == 0;
}

static bool is_overlay_swapchain(IDXGISwapChain* swapchain) {
    if (!swapchain) return false;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapchain->GetDesc(&desc))) return false;
    return is_overlay_window(desc.OutputWindow);
}

static HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* swapchain, UINT sync, UINT flags) {
    const auto original = reinterpret_cast<Present_t>(
        find_vtable_original(swapchain, VT_PRESENT, reinterpret_cast<void*>(originalPresent)));
    if (!original) return E_FAIL;
    try {
        if (is_overlay_swapchain(swapchain)) {
            adopt_present_runtime(swapchain);
            render_overlay();
        }
    } catch (...) {
        // An overlay failure must never prevent the game's own Present.
        g_inImGui.store(false);
        g_imguiFailed = true;
        g_imguiReady = false;
    }
    return original(swapchain, sync, flags);
}

static void patch_swapchain_present(IDXGISwapChain* swapchain) {
    if (!swapchain) return;
    void** presentOriginal = originalPresent ? nullptr : reinterpret_cast<void**>(&originalPresent);
    patch_vtable(swapchain, VT_PRESENT, reinterpret_cast<void*>(&hkPresent), presentOriginal);
}

static bool is_swapchain_interface(REFIID id) {
    return IsEqualIID(id, IID_IDXGISwapChain) || IsEqualIID(id, IID_IDXGISwapChain1) ||
        IsEqualIID(id, IID_IDXGISwapChain2);
}

static HRESULT STDMETHODCALLTYPE hkSwapChainQueryInterface(IDXGISwapChain* swapchain,
    REFIID id, void** output) {
    const auto original = reinterpret_cast<SwapChainQueryInterface_t>(
        find_vtable_original(swapchain, 0, reinterpret_cast<void*>(originalSwapChainQueryInterface)));
    if (!original) return E_FAIL;
    const HRESULT result = original(swapchain, id, output);
    if (SUCCEEDED(result) && output && *output && is_swapchain_interface(id) &&
        is_overlay_swapchain(static_cast<IDXGISwapChain*>(*output))) {
        // openVaim queries IDXGISwapChain2 immediately after creating the
        // IDXGISwapChain1 returned by CreateSwapChainForHwnd. Do not adopt the
        // hidden capture-mirror swap chain or cast unrelated QI results.
        patch_swapchain_present(static_cast<IDXGISwapChain*>(*output));
    }
    return result;
}

static HRESULT STDMETHODCALLTYPE hkCreateSwapChainForHwnd(IDXGIFactory2* factory, IUnknown* device,
    HWND hwnd, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen,
    IDXGIOutput* output, IDXGISwapChain1** swapchain) {
    const auto original = reinterpret_cast<CreateSwapChainForHwnd_t>(
        find_vtable_original(factory, VT_CREATESWAPCHAINFORHWND, reinterpret_cast<void*>(originalCreateSwapChainForHwnd)));
    if (!original) return E_FAIL;
    const HRESULT result = original(factory, device, hwnd, desc, fullscreen, output, swapchain);
    if (SUCCEEDED(result) && swapchain && *swapchain && is_overlay_window(hwnd)) {
        if (g_swapchain) g_swapchain->Release();
        g_swapchain = *swapchain;
        g_swapchain->AddRef();
        g_hwnd = hwnd;
        // Select the device from this top-level swap chain. This also replaces
        // any provisional device created by the capture-mirror thread.
        adopt_swapchain_device(g_swapchain);
        patch_swapchain_present(g_swapchain);
        patch_vtable(g_swapchain, 0, reinterpret_cast<void*>(&hkSwapChainQueryInterface),
            reinterpret_cast<void**>(&originalSwapChainQueryInterface));
        if (!g_originalWndProc) {
            g_originalWndProc = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC));
            SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_hook));
        }
        set_status_message("D3D11 swapchain hooked; waiting for Present");
    }
    return result;
}

static HRESULT WINAPI hkCreateDXGIFactory1(REFIID id, void** factory) {
    if (!originalCreateDXGIFactory1) return E_FAIL;
    const HRESULT result = originalCreateDXGIFactory1(id, factory);
    if (SUCCEEDED(result) && factory && *factory) {
        patch_factory_methods(*factory);
    }
    return result;
}

// ---------------------------------------------------------------------------
// DLL entry point
// ---------------------------------------------------------------------------
static DWORD WINAPI payload_thread(LPVOID) {
    QueryPerformanceFrequency(&g_frequency);
    QueryPerformanceCounter(&g_lastPresent);
    QueryPerformanceCounter(&g_lastOverlay);
    initialize_shared_state();
    install_d3d_iat_hooks();
    set_status_message("D3D hooks installed; waiting for D3D11");
    return 0;
}

} // namespace nx

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        nx::g_self = module;
        DisableThreadLibraryCalls(module);
        HANDLE bootstrap = CreateThread(nullptr, 0, nx::payload_thread, nullptr, 0, nullptr);
        if (bootstrap) CloseHandle(bootstrap);
    }
    return TRUE;
}
