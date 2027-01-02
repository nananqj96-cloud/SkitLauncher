#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstddef>

namespace nx {

constexpr wchar_t CONFIG_MAP_NAME[] = L"Local\\NxVaim_Config_v1";
constexpr wchar_t STATUS_MAP_NAME[] = L"Local\\NxVaim_Status_v1";

// Shared configuration: loader <-> injected DLL <-> in-game ImGui menu.
struct Config {
    std::uint32_t magic = 0x4E585641; // "NXVA"
    std::uint32_t version = 1;

    int espMode = 1;         // 0 off, 1 boxes+head, 2 full (bones + snaplines)
    bool espBox = true;
    bool espHead = true;
    bool espSnapline = true;
    bool espDistance = true;
    bool espFovCircle = false;
    bool espVisibleOnly = false;
    float espFov = 90.f;
    int espHz = 60;          // ESP refresh cap (60 Hz by default)

    bool silentAim = true;
    bool aimHead = true;     // head hitbox; false = upper chest
    float aimFovDeg = 35.f;  // angular radius around crosshair
    float sensScale = 1.f;   // manual multiplier on auto-calibrated sensitivity
    bool restoreCamera = true; // restore view in render CBs (true silent)

    bool showMenu = false;   // set by RShift inside the game
    bool debugLog = false;
    std::uint32_t frames = 0;
};

struct Status {
    std::uint32_t magic = 0x53544154; // "STAT"
    std::uint32_t pid = 0;
    int actorsSeen = 0;
    int cameraMode = 0;      // 1 = FrameConstants, 2 = SceneConstants
    float sensitivity = 0.f; // auto-calibrated rad / raw count
    float fps = 0.f;
    std::uint32_t frames = 0;
    char message[128] = "waiting";
};

inline Config* open_config(HANDLE& mapping) {
    mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, CONFIG_MAP_NAME);
    if (!mapping) return nullptr;
    auto* p = static_cast<Config*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Config)));
    if (p && (p->magic != 0x4E585641 || p->version != 1)) {
        UnmapViewOfFile(p);
        return nullptr;
    }
    return p;
}

inline Status* open_status(HANDLE& mapping) {
    mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, STATUS_MAP_NAME);
    if (!mapping) return nullptr;
    return static_cast<Status*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Status)));
}

} // namespace nx
