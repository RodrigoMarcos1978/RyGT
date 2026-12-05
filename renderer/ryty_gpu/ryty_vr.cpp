// SPDX-FileCopyrightText: Copyright 2026 RyGT VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Thin adapter between the game's camera code and the OpenXR session in the renderer. Kept free of
// Vulkan/OpenXR headers so the camera translation unit stays light.

#include "ryty_gpu/ryty_vr.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif

#include "video_core/renderer_vulkan/vr/vr_openxr.h"

namespace Ryty::Vr {

namespace {

// vr.ini, written by the launcher's VR page next to the game executable. The renderer's module
// sits in <game>\libs, so the folder above it is the game's.
std::filesystem::path VrIniPath() {
    static const std::filesystem::path path = [] {
#ifdef _WIN32
        HMODULE module = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&VrIniPath), &module)) {
            wchar_t file[32768]{};
            if (GetModuleFileNameW(module, file, 32768) != 0) {
                return std::filesystem::path(file).parent_path().parent_path() / "vr.ini";
            }
        }
#endif
        return std::filesystem::path("vr.ini");
    }();
    return path;
}

std::string Trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

// vr.ini, re-read when the launcher changes it: the VR page's sliders (IPD, head movement, the 2D
// screen's distance and width, pitch offset) then apply while the game runs instead of only on the
// next start. The check is throttled, and only the values read per frame can change live; the ones
// copied once at start-up (layered_mono, vr_fill, res) still wait for a restart.
std::string IniValue(const char* key) {
    static std::vector<std::pair<std::string, std::string>> values;
    static std::uint64_t last_check = 0;
    static std::uint64_t last_stamp = 0;
    static bool loaded = false;
    const std::uint64_t now = GetTickCount64();
    if (!loaded || now - last_check >= 250) {
        last_check = now;
        WIN32_FILE_ATTRIBUTE_DATA data{};
        std::uint64_t stamp = 0;
        if (GetFileAttributesExW(VrIniPath().c_str(), GetFileExInfoStandard, &data)) {
            stamp = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                    data.ftLastWriteTime.dwLowDateTime;
        }
        if (!loaded || stamp != last_stamp) {
            loaded = true;
            last_stamp = stamp;
            values.clear();
            std::ifstream file(VrIniPath());
            std::string line;
            while (std::getline(file, line)) {
                const auto equals = line.find('=');
                if (equals == std::string::npos) continue;
                values.emplace_back(Trim(line.substr(0, equals)), Trim(line.substr(equals + 1)));
            }
        }
    }
    for (const auto& [name, value] : values) {
        if (name == key) return value;
    }
    return {};
}

// Seat offsets from the game's own eye point, metres (set by the numpad keys).
std::atomic<float> seat_left{0.0f};
std::atomic<float> seat_up{0.0f};
std::atomic<float> seat_forward{0.0f};
// Stereo: the eye the next frame is for, whether the cockpit is in use, and the game's own
// vertical field of view (degrees), shared with the renderer's projection layer.
std::atomic<int> eye_index{0};
std::atomic<bool> in_race{false};
// When the camera hook last said whether the cockpit is in use. The hook stops being called
// when the game pauses or leaves the race, and the last value then stayed forever (the pause
// menu, the results and the menus were shown as the giant VR frame).
std::atomic<std::uint64_t> in_race_ms{0};
std::atomic<float> last_fov{60.0f};
std::atomic<float> ipd_mm{0.0f};
// The launcher's sliders: -1/‑999 follow vr.ini; F7 and the presets set them. Kept here so a
// preset can restore them and Ctrl+B can save them with everything else.
std::atomic<float> position_pct{-1.0f};
std::atomic<float> yaw_arc_pct{0.0f};
constexpr float default_reprojection_margin_pct = 8.0f;
std::atomic<float> reprojection_margin_pct{default_reprojection_margin_pct};
std::atomic<float> distance_cm{-1.0f};
std::atomic<float> width_cm{-1.0f};
std::atomic<float> pitch_offset{-999.0f};
std::atomic<float> runtime_vfov{0.0f};
std::atomic<float> stereo_scale{1.0f};
std::atomic<float> fov_scale{1.0f};
std::atomic<float> game_fov_scale{1.0f};
std::atomic<int> fill_mode{0};
// 0 = 16:9, 1 = 4:3 (a centre crop of the 16:9 frame). -1 follows vr.ini; F6 / the launcher set it.
std::atomic<int> format_4x3{-1};
// Post-AA on the VR picture: 0 off, 1 FXAA, 2 SMAA-like. -1 follows vr.ini.
std::atomic<int> aa_mode{-1};
// Post-AA strength: 0..200 (%). -1 follows vr.ini (100).
std::atomic<float> aa_strength{-1.0f};
std::atomic<float> aspect_x{1.0f};
std::atomic<float> frame_offset_x{0.0f};
std::atomic<float> frame_offset_y{0.0f};
std::atomic<float> aspect_y{1.0f};
// -1: use vr.ini; otherwise the value the player set with the keys.
std::atomic<float> sharpness{-1.0f};
std::atomic<float> brightness{-1.0f};
std::atomic<float> contrast{-1.0f};
std::atomic<float> saturation{-1.0f};
// -1: follow vr.ini; otherwise what the player set with the keys.
std::atomic<float> depth_near{-1.0f};
std::atomic<float> depth_reversed{-1.0f};
std::atomic<float> stereo_depth{-1.0f};
// The cockpit camera pose written by the last frame (x, y, z, w; position in metres).
std::mutex injected_mutex;
float injected_q[4]{0.0f, 0.0f, 0.0f, 1.0f};
// The largest single-sample depth target bound by the rasterizer this frame (the scene's depth).
std::mutex scene_depth_mutex;
SceneDepth scene_depth;
// Item 1: per eye, the head pose that eye's picture was drawn with.
std::mutex frame_mutex;
float frame_q[2][4]{{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
float frame_p[2][3]{};
bool frame_valid[2]{};
float injected_p[3]{};
bool injected_valid = false;

float EnvFloat(const char* name, float fallback) {
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return fallback;
    }
    char* end = nullptr;
    const float parsed = std::strtof(value, &end);
    return end != value && std::isfinite(parsed) ? parsed : fallback;
}

void QuatMul(const float a[4], const float b[4], float out[4]) {
    out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
    out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
    out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
    out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

void QuatRotate(const float q[4], const float v[3], float out[3]) {
    const float tx = 2.0f * (q[1] * v[2] - q[2] * v[1]);
    const float ty = 2.0f * (q[2] * v[0] - q[0] * v[2]);
    const float tz = 2.0f * (q[0] * v[1] - q[1] * v[0]);
    out[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
    out[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
    out[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}

void Normalize(float q[4]) {
    const float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length <= 1e-6f) {
        q[0] = q[1] = q[2] = 0.0f;
        q[3] = 1.0f;
        return;
    }
    for (int i = 0; i < 4; ++i) {
        q[i] /= length;
    }
}

} // namespace

bool Active() {
    return Vulkan::Vr::Active();
}

HeadPose Head() {
    HeadPose pose{};
    if (!Vulkan::Vr::Active()) {
        return pose;
    }
    const Vulkan::Vr::Pose source = Vulkan::Vr::CurrentPose();
    pose.valid = source.valid;
    std::memcpy(pose.orientation.data(), source.orientation, sizeof(source.orientation));
    std::memcpy(pose.position.data(), source.position, sizeof(source.position));
    return pose;
}

void Recenter() {
    Vulkan::Vr::RequestRecenter();
}

int SettingInt(const char* key, int fallback) {
    const std::string value = IniValue(key);
    if (value.empty()) return fallback;
    char* end = nullptr;
    const long parsed = std::strtol(value.c_str(), &end, 10);
    return end != value.c_str() ? static_cast<int>(parsed) : fallback;
}

float SettingFloat(const char* key, float fallback) {
    const std::string value = IniValue(key);
    if (value.empty()) return fallback;
    char* end = nullptr;
    const float parsed = std::strtof(value.c_str(), &end);
    return end != value.c_str() && std::isfinite(parsed) ? parsed : fallback;
}

bool FrameRateUnlocked() {
    // Off by default: the 2026-11-30 test showed the higher vblank runs GT Sport's clock 1.5x
    // fast. Flat mode (or a failed OpenXR start) must never inherit it: Active() is false then.
    return Vulkan::Vr::Active() && SettingInt("fps_unlocked", 0) != 0;
}

int FrameRateHz() {
    // 90 is the Quest 3's default refresh. fps_hz is not shown in the launcher; it is a hidden
    // key for a future experiment. Raising this accelerates the game (see FrameRateUnlocked).
    return std::clamp(SettingInt("fps_hz", 90), 60, 144);
}

int FrameRateCap() {
    // Presentation only: 36 and 45 match a 72 and a 90 Hz headset at two refreshes per frame; 60
    // (or anything outside the range) means no cap, because the vblank already paces at 60 and
    // the game itself asks for 60. The guest clock is never touched here.
    if (!Vulkan::Vr::Active()) return 0;
    const int cap = SettingInt("fps_cap", 60);
    return (cap == 36 || cap == 45) ? cap : 0;
}

void SetFramePose(int eye, const float* base_q, const float* final_q, const float* position) {
    if (base_q == nullptr || final_q == nullptr || position == nullptr) return;
    const int index = eye == 1 ? 1 : 0;
    // q_local = conj(base) * final: the head's rotation relative to the camera the game built.
    const float conj_base[4] = {-base_q[0], -base_q[1], -base_q[2], base_q[3]};
    float local[4];
    QuatMul(conj_base, final_q, local);
    Normalize(local);
    std::lock_guard lock(frame_mutex);
    for (int i = 0; i < 4; ++i) frame_q[index][i] = local[i];
    for (int i = 0; i < 3; ++i) frame_p[index][i] = position[i];
    frame_valid[index] = true;
}

bool GetFramePose(int eye, float* orientation, float* position) {
    const int index = eye == 1 ? 1 : 0;
    std::lock_guard lock(frame_mutex);
    if (!frame_valid[index]) return false;
    for (int i = 0; i < 4; ++i) orientation[i] = frame_q[index][i];
    for (int i = 0; i < 3; ++i) position[i] = frame_p[index][i];
    return true;
}

void NoteSceneDepth(unsigned id, unsigned long long uid, unsigned width, unsigned height,
                    unsigned samples, int format) {
    // The scene's depth is the full-size one: shadow maps and effect buffers are square or small.
    if (id == 0 || width < 640 || height < 360 || width == height) {
        return;
    }
    std::lock_guard lock(scene_depth_mutex);
    if (scene_depth.valid && scene_depth.width * scene_depth.height > width * height) {
        return;
    }
    // The first depth target of each size/format is worth seeing in the log: the scene's depth is
    // not always a plain D32Sfloat and the choice is what makes the second eye possible.
    static unsigned told_width = 0, told_height = 0, told_samples = 0;
    static int told_format = -1;
    if (width != told_width || height != told_height || samples != told_samples ||
        format != told_format) {
        told_width = width;
        told_height = height;
        told_samples = samples;
        told_format = format;
        std::fprintf(stderr, "[vr] depth target %ux%u, %u sample(s), format %d\n", width, height,
                     samples, format);
    }
    scene_depth = SceneDepth{id, uid, width, height, samples, format, true};
}

SceneDepth GetSceneDepth() {
    std::lock_guard lock(scene_depth_mutex);
    return scene_depth;
}

std::mutex scene_depth_view_mutex;
SceneDepthView scene_depth_view;
unsigned long long scene_depth_view_time = 0;

void NoteSceneDepthImage(unsigned long long image, unsigned width, unsigned height,
                         unsigned samples, int format) {
    if (image == 0 || width < 640 || height < 360 || width == height) {
        return;
    }
    std::lock_guard lock(scene_depth_view_mutex);
    scene_depth_view = SceneDepthView{image, width, height, samples, format, 0, true};
    scene_depth_view_time = GetTickCount64();
}

SceneDepthView GetSceneDepthImage() {
    std::lock_guard lock(scene_depth_view_mutex);
    SceneDepthView note = scene_depth_view;
    if (!note.valid) {
        return {};
    }
    // The renderer recycles images; an old note may name one that is gone.
    note.age_ms = static_cast<unsigned>(GetTickCount64() - scene_depth_view_time);
    note.valid = note.age_ms <= 500;
    return note;
}

void SetInjectedCamera(const float* orientation, const float* position) {
    if (orientation == nullptr || position == nullptr) return;
    std::lock_guard lock(injected_mutex);
    for (int i = 0; i < 4; ++i) injected_q[i] = orientation[i];
    for (int i = 0; i < 3; ++i) injected_p[i] = position[i];
    injected_valid = true;
}

bool LastInjectedCamera(float* orientation, float* position) {
    std::lock_guard lock(injected_mutex);
    if (!injected_valid) return false;
    for (int i = 0; i < 4; ++i) orientation[i] = injected_q[i];
    for (int i = 0; i < 3; ++i) position[i] = injected_p[i];
    return true;
}

float StereoScale() {
    return stereo_scale.load(std::memory_order_relaxed);
}

void AdjustStereo(float delta) {
    const float value = std::clamp(StereoScale() + delta, -1.0f, 3.0f);
    stereo_scale.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] convergence %.2f\n", value);
}

float FovScale() {
    return fov_scale.load(std::memory_order_relaxed);
}

float Sharpness() {
    const float value = sharpness.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : std::clamp(SettingFloat("sharpness", 0.6f), 0.0f, 1.5f);
}

void AdjustSharpness(float delta) {
    const float value = std::clamp(Sharpness() + delta, 0.0f, 1.5f);
    sharpness.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] sharpness %.2f\n", value);
}

std::atomic<unsigned> shot_requests{0};

void RequestShot() {
    shot_requests.fetch_add(1, std::memory_order_relaxed);
}

unsigned TakeShotRequest() {
    return shot_requests.exchange(0, std::memory_order_relaxed);
}

static bool LoadTuned();   // defined below; used by the first poll and by F7
static bool ReloadTuned(); // reads the saved file again
static void WriteState();   // the current values, for the launcher's screen

void PollRecenterButton() {
    // Read every time: the button can be mapped in the launcher while the game runs.
    const int pad = SettingInt("recenter_pad", -1);
    const int mask = SettingInt("recenter_button", 0);
    if (pad < 0 || mask == 0) {
        return;
    }
    JOYINFOEX info{};
    info.dwSize = sizeof(info);
    info.dwFlags = JOY_RETURNALL;
    const MMRESULT result = joyGetPosEx(static_cast<UINT>(pad), &info);
    static bool told_open = false, told_fail = false;
    if (result != JOYERR_NOERROR) {
        if (!told_fail) {
            told_fail = true;
            std::fprintf(stderr,
                         "[vr] recenter pad %d cannot be read (joyGetPosEx %u): the game may have it "
                         "open exclusively\n",
                         pad, static_cast<unsigned>(result));
        }
        return;
    }
    if (!told_open) {
        told_open = true;
        std::fprintf(stderr, "[vr] recenter pad %d ready (mask 0x%x)\n", pad, mask);
    }
    static bool was_down = false;
    const bool down = (static_cast<int>(info.dwButtons) & mask) != 0;
    if (down && !was_down) {
        std::fprintf(stderr, "[vr] recenter by joystick (pad %d)\n", pad);
        Vulkan::Vr::RequestRecenter();
    }
    was_down = down;
}

void PollLiveSettings() {
    static std::uint64_t last_check = 0;
    static std::uint64_t last_stamp = 0;
    const std::uint64_t now = GetTickCount64();
    if (now - last_check < 250) {
        return;
    }
    last_check = now;
    LoadTuned();
    WriteState();
    std::string path;
    if (const char* env = std::getenv("RYGT_VR_LIVE"); env != nullptr && env[0] != '\0') {
        path = env;
    } else {
        char module[MAX_PATH]{};
        if (GetModuleFileNameA(nullptr, module, MAX_PATH) == 0) {
            return;
        }
        path = module;
        const auto slash = path.find_last_of("\\/");
        path = (slash == std::string::npos ? std::string{} : path.substr(0, slash + 1)) +
               "vr_live.ini";
    }
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExA(path.c_str(), GetFileExInfoStandard, &data)) {
        return;
    }
    const std::uint64_t stamp =
        (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
        data.ftLastWriteTime.dwLowDateTime;
    if (stamp == last_stamp) {
        return;
    }
    last_stamp = stamp;
    std::ifstream file(path);
    if (!file) {
        return;
    }
    std::string line;
    while (std::getline(file, line)) {
        const auto equals = line.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, equals);
        const float value = std::strtof(line.c_str() + equals + 1, nullptr);
        auto has = [&](const char* name) {
            return key.find(name) != std::string::npos;
        };
        // "fill_mode" also contains "mode": the stereo key must not be set by it.
        if (has("mode") && !has("fill_mode")) stereo_depth.store(value, std::memory_order_relaxed);
        if (has("near")) depth_near.store(value, std::memory_order_relaxed);
        if (has("reversed")) depth_reversed.store(value, std::memory_order_relaxed);
        if (has("sharpness")) sharpness.store(value, std::memory_order_relaxed);
        if (has("brightness")) brightness.store(value, std::memory_order_relaxed);
        if (has("contrast")) contrast.store(value, std::memory_order_relaxed);
        if (has("saturation")) saturation.store(value, std::memory_order_relaxed);
        if (has("fov_scale")) fov_scale.store(std::clamp(value, 0.20f, 1.60f), std::memory_order_relaxed);
        if (has("game_fov")) game_fov_scale.store(std::clamp(value, 0.50f, 2.00f), std::memory_order_relaxed);
        if (has("fill_mode")) fill_mode.store(value > 0.5f ? 1 : 0, std::memory_order_relaxed);
        if (has("format_4x3")) format_4x3.store(value > 0.5f ? 1 : 0, std::memory_order_relaxed);
        if (has("vr_aa")) aa_mode.store(value > 1.5f ? 2 : (value > 0.5f ? 1 : 0), std::memory_order_relaxed);
        if (has("vr_aa_strength")) aa_strength.store(std::clamp(value, 0.0f, 200.0f), std::memory_order_relaxed);
        if (has("aspect_x")) aspect_x.store(std::clamp(value, 0.50f, 1.50f), std::memory_order_relaxed);
        if (has("aspect_y")) aspect_y.store(std::clamp(value, 0.50f, 1.50f), std::memory_order_relaxed);
        // Presets write these to vr_live.ini too, so loading one applies without F7 or a restart.
        if (has("frame_offset_x")) frame_offset_x.store(value, std::memory_order_relaxed);
        if (has("frame_offset_y")) frame_offset_y.store(value, std::memory_order_relaxed);
        if (has("seat_left")) seat_left.store(value, std::memory_order_relaxed);
        if (has("seat_up")) seat_up.store(value, std::memory_order_relaxed);
        if (has("seat_forward")) seat_forward.store(value, std::memory_order_relaxed);
        if (has("ipd_mm")) ipd_mm.store(std::clamp(value, 30.0f, 120.0f), std::memory_order_relaxed);
        if (has("position_pct")) position_pct.store(value, std::memory_order_relaxed);
        if (has("yaw_arc_pct") && std::isfinite(value)) {
            yaw_arc_pct.store(std::clamp(value, 0.0f, 100.0f), std::memory_order_relaxed);
        }
        if (has("reprojection_margin_pct") && std::isfinite(value))
            reprojection_margin_pct.store(std::clamp(value, 0.0f, 60.0f));
        if (has("distance_cm")) distance_cm.store(value, std::memory_order_relaxed);
        if (has("width_cm")) width_cm.store(value, std::memory_order_relaxed);
        if (has("pitch_offset")) pitch_offset.store(value, std::memory_order_relaxed);
        if (has("shot") && value != 0.0f) RequestShot();
    }
    std::fprintf(stderr, "[vr] live: mode %.0f near %.2f reversed %.0f sharpness %.2f yaw_arc_pct %.1f\n",
                 StereoDepth(), DepthNear(), DepthReversed(), Sharpness(),
                 yaw_arc_pct.load(std::memory_order_relaxed));
}

float Brightness() {
    const float value = brightness.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : std::clamp(SettingFloat("brightness", 1.0f), 0.2f, 2.5f);
}

float Contrast() {
    const float value = contrast.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : std::clamp(SettingFloat("contrast", 1.0f), 0.2f, 2.5f);
}

bool SrgbEye() {
    return SettingInt("srgb", 0) != 0;
}

float Saturation() {
    const float value = saturation.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : std::clamp(SettingFloat("saturation", 1.0f), 0.0f, 2.5f);
}

float FrameOffsetX() {
    return frame_offset_x.load(std::memory_order_relaxed);
}

float FrameOffsetY() {
    return frame_offset_y.load(std::memory_order_relaxed);
}

void AdjustFrameOffsetX(float delta) {
    const float value = std::clamp(FrameOffsetX() + delta, -0.20f, 0.20f);
    frame_offset_x.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] frame x %.3f\n", value);
}

void AdjustFrameOffsetY(float delta) {
    const float value = std::clamp(FrameOffsetY() + delta, -0.20f, 0.20f);
    frame_offset_y.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] frame y %.3f\n", value);
}

float AspectX() {
    return aspect_x.load(std::memory_order_relaxed);
}

float AspectY() {
    return aspect_y.load(std::memory_order_relaxed);
}

void AdjustAspectX(float delta) {
    const float value = std::clamp(AspectX() + delta, 0.50f, 1.50f);
    aspect_x.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] aspect x %.2f\n", value);
}

void AdjustAspectY(float delta) {
    const float value = std::clamp(AspectY() + delta, 0.50f, 1.50f);
    aspect_y.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] aspect y %.2f\n", value);
}

int FillMode() {
    return fill_mode.load(std::memory_order_relaxed);
}

void ToggleFillMode() {
    const int value = FillMode() == 0 ? 1 : 0;
    fill_mode.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] fill %s\n", value ? "width" : "height");
}

int AaMode() {
    const int value = aa_mode.load(std::memory_order_relaxed);
    if (value >= 0) return value;
    return std::clamp(SettingInt("vr_aa", 0), 0, 2);
}

float AaStrength() {
    const float value = aa_strength.load(std::memory_order_relaxed);
    if (value >= 0.0f) return value;
    return std::clamp(SettingFloat("vr_aa_strength", 100.0f), 0.0f, 200.0f);
}

int Format4x3() {
    const int value = format_4x3.load(std::memory_order_relaxed);
    if (value >= 0) return value;
    return SettingInt("format_4x3", 0) != 0 ? 1 : 0;
}

// F6 / the launcher's switch: the cockpit picture in 16:9 or 4:3. The complete picture is
// shown, so the format change is visible instead of being hidden by the old fill's crop.
void ToggleFormat4x3() {
    const int value = Format4x3() == 0 ? 1 : 0;
    format_4x3.store(value, std::memory_order_relaxed);
    fill_mode.store(1, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] picture format %s\n", value ? "4:3" : "16:9");
}

float GameFovScale() {
    return game_fov_scale.load(std::memory_order_relaxed);
}

void AdjustGameFov(float delta) {
    const float value = std::clamp(GameFovScale() + delta, 0.50f, 2.00f);
    game_fov_scale.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] game fov %.2f\n", value);
}

float DepthNear() {
    const float value = depth_near.load(std::memory_order_relaxed);
    return value > 0.0f ? value : std::clamp(SettingFloat("depth_near", 0.10f), 0.02f, 3.0f);
}

void AdjustDepthNear(float delta) {
    const float value = std::clamp(DepthNear() + delta, 0.02f, 3.0f);
    depth_near.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] depth near %.3f m\n", value);
}

float DepthReversed() {
    const float value = depth_reversed.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : SettingFloat("depth_reversed", 1.0f);
}

void ToggleDepthReversed() {
    const float value = DepthReversed() > 0.5f ? 0.0f : 1.0f;
    depth_reversed.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] depth reversed %.0f\n", value);
}

float StereoDepth() {
    const float value = stereo_depth.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : (SettingInt("stereo_depth", 1) != 0 ? 1.0f : 0.0f);
}

void ToggleStereoDepth() {
    // Two states only: one picture in both eyes, or the second eye from the depth. (The old third
    // state, "both eyes at the head's place", looked identical on the headset and only confused.)
    const float value = StereoDepth() < 0.5f ? 1.0f : 0.0f;
    stereo_depth.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] stereo depth %.0f\n", value);
}

void AdjustFov(float delta) {
    const float value = std::clamp(FovScale() + delta, 0.20f, 1.60f);
    fov_scale.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] zoom %.2f\n", value);
}

void SetRuntimeFov(float vertical_degrees) {
    runtime_vfov.store(vertical_degrees > 0.0f ? vertical_degrees : 0.0f, std::memory_order_relaxed);
}

float IpdMm() {
    const float value = ipd_mm.load(std::memory_order_relaxed);
    return value > 0.0f ? value : SettingFloat("ipd_mm", 63.0f);
}

float ReprojectionMarginPct() {
    return reprojection_margin_pct.load(std::memory_order_relaxed);
}

float PositionPct() {
    const float value = position_pct.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : SettingFloat("position_pct", 0.0f);
}

float DistanceCm() {
    const float value = distance_cm.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : SettingFloat("distance_cm", 160.0f);
}

float WidthCm() {
    const float value = width_cm.load(std::memory_order_relaxed);
    return value >= 0.0f ? value : SettingFloat("width_cm", 160.0f);
}

float PitchOffsetDeg() {
    const float value = pitch_offset.load(std::memory_order_relaxed);
    return value > -900.0f ? value : SettingFloat("pitch_offset", 0.0f);
}

void AdjustIpd(float millimetres) {
    const float value = std::clamp(IpdMm() + millimetres, 30.0f, 120.0f);
    ipd_mm.store(value, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] IPD %.1f mm\n", value);
}

void WriteDetectedHeadset(const char* name, unsigned width, unsigned height, const char* gpu,
                          unsigned vram_mb, int recommended_res) {
    std::ofstream file(VrIniPath().parent_path() / "vr-detected.ini", std::ios::trunc);
    file << "headset = " << (name != nullptr ? name : "") << "\n";
    file << "recommended_width = " << width << "\n";
    file << "recommended_height = " << height << "\n";
    file << "gpu = " << (gpu != nullptr ? gpu : "") << "\n";
    file << "vram_mb = " << vram_mb << "\n";
    file << "recommended_res = " << recommended_res << "\n";
}

void ResetView() {
    if (ReloadTuned()) {
        std::fprintf(stderr, "[vr] view reset to the saved defaults (Ctrl+B)\n");
        return;
    }
    fov_scale.store(1.0f, std::memory_order_relaxed);
    game_fov_scale.store(1.0f, std::memory_order_relaxed);
    fill_mode.store(0, std::memory_order_relaxed);
    format_4x3.store(0, std::memory_order_relaxed);
    aspect_x.store(1.0f, std::memory_order_relaxed);
    aspect_y.store(1.0f, std::memory_order_relaxed);
    depth_near.store(0.20f, std::memory_order_relaxed);
    depth_reversed.store(0.0f, std::memory_order_relaxed);
    brightness.store(1.18f, std::memory_order_relaxed);
    contrast.store(1.08f, std::memory_order_relaxed);
    saturation.store(1.30f, std::memory_order_relaxed);
    sharpness.store(0.60f, std::memory_order_relaxed);
    std::fprintf(stderr, "[vr] view reset to defaults\n");
}

// Where the player's own tuning lives (next to the game, like vr_live.ini).
static std::string TunedPath() {
    char module[MAX_PATH]{};
    if (GetModuleFileNameA(nullptr, module, MAX_PATH) != 0) {
        std::string path = module;
        const auto slash = path.find_last_of("\\/");
        if (slash != std::string::npos) {
            const std::string base = path.substr(0, slash + 1);
            // The launcher's selected preset is the default: Ctrl+B saves into it and F7
            // restores it. Slot 0 (or a missing file) keeps the old single-file default.
            const int slot = SettingInt("preset_slot", 0);
            if (slot >= 1 && slot <= 10) {
                const std::string preset = base + "vr_preset_" + std::to_string(slot) + ".ini";
                std::ifstream probe(preset);
                if (probe.good()) return preset;
            }
            return base + "vr_tuned.ini";
        }
    }
    return "vr_tuned.ini";
}

// The current values, for the launcher's screen to follow the hotkeys. Not a default: Ctrl+B
// writes vr_tuned.ini for that.
void WriteState() {
    char module[MAX_PATH]{};
    std::string path = "vr_state.ini";
    if (GetModuleFileNameA(nullptr, module, MAX_PATH) != 0) {
        std::string base = module;
        const auto slash = base.find_last_of("\\/");
        if (slash != std::string::npos) path = base.substr(0, slash + 1) + "vr_state.ini";
    }
    std::ofstream file(path, std::ios::trunc);
    if (!file) return;
    file << "fov_scale = " << fov_scale.load() << "\n";
    file << "game_fov = " << game_fov_scale.load() << "\n";
    file << "frame_offset_x = " << frame_offset_x.load() << "\n";
    file << "frame_offset_y = " << frame_offset_y.load() << "\n";
    file << "aspect_x = " << aspect_x.load() << "\n";
    file << "aspect_y = " << aspect_y.load() << "\n";
    file << "near = " << depth_near.load() << "\n";
    file << "fill_mode = " << fill_mode.load() << "\n";
    file << "format_4x3 = " << Format4x3() << "\n";
    file << "vr_aa = " << AaMode() << "\n";
    file << "vr_aa_strength = " << AaStrength() << "\n";
    file << "brightness = " << brightness.load() << "\n";
    file << "contrast = " << contrast.load() << "\n";
    file << "saturation = " << saturation.load() << "\n";
    file << "sharpness = " << sharpness.load() << "\n";
    file << "stereo_depth = " << (StereoDepth() > 0.5f ? 1 : 0) << "\n";
    file << "seat_left = " << seat_left.load() << "\n";
    file << "seat_up = " << seat_up.load() << "\n";
    file << "seat_forward = " << seat_forward.load() << "\n";
    file << "ipd_mm = " << IpdMm() << "\n";
    file << "position_pct = " << PositionPct() << "\n";
    file << "distance_cm = " << DistanceCm() << "\n";
    file << "width_cm = " << WidthCm() << "\n";
    file << "pitch_offset = " << PitchOffsetDeg() << "\n";
    file << "yaw_arc_pct = " << yaw_arc_pct.load() << "\n";
    file << "reprojection_margin_pct = " << ReprojectionMarginPct() << "\n";
}

void SaveTuned() {
    std::ofstream file(TunedPath(), std::ios::trunc);
    if (!file) {
        return;
    }
    file << "seat_left = " << seat_left.load() << "\n";
    file << "seat_up = " << seat_up.load() << "\n";
    file << "seat_forward = " << seat_forward.load() << "\n";
    file << "fov_scale = " << fov_scale.load() << "\n";
    file << "game_fov = " << game_fov_scale.load() << "\n";
    file << "fill_mode = " << fill_mode.load() << "\n";
    file << "format_4x3 = " << Format4x3() << "\n";
    file << "vr_aa = " << AaMode() << "\n";
    file << "vr_aa_strength = " << AaStrength() << "\n";
    file << "aspect_x = " << aspect_x.load() << "\n";
    file << "aspect_y = " << aspect_y.load() << "\n";
    file << "frame_offset_x = " << frame_offset_x.load() << "\n";
    file << "frame_offset_y = " << frame_offset_y.load() << "\n";
    file << "near = " << depth_near.load() << "\n";
    file << "reversed = " << depth_reversed.load() << "\n";
    file << "brightness = " << brightness.load() << "\n";
    file << "contrast = " << contrast.load() << "\n";
    file << "saturation = " << saturation.load() << "\n";
    file << "sharpness = " << sharpness.load() << "\n";
    file << "stereo_depth = " << (StereoDepth() > 0.5f ? 1 : 0) << "\n";
    file << "seat_left = " << seat_left.load() << "\n";
    file << "seat_up = " << seat_up.load() << "\n";
    file << "seat_forward = " << seat_forward.load() << "\n";
    file << "ipd_mm = " << IpdMm() << "\n";
    file << "position_pct = " << PositionPct() << "\n";
    file << "distance_cm = " << DistanceCm() << "\n";
    file << "width_cm = " << WidthCm() << "\n";
    file << "pitch_offset = " << PitchOffsetDeg() << "\n";
    file << "yaw_arc_pct = " << yaw_arc_pct.load() << "\n";
    file << "reprojection_margin_pct = " << ReprojectionMarginPct() << "\n";
    std::fprintf(stderr, "[vr] tuned saved to %s\n", TunedPath().c_str());
}

// Read once, before anything else can overwrite the values; F7 reads it again.
static bool tuned_loaded = false;
static bool LoadTuned() {
    if (tuned_loaded) {
        return true;
    }
    std::ifstream file(TunedPath());
    if (!file) {
        // No default of the player's: fall back to the system default (vr_factory.ini), if any.
        char module2[MAX_PATH]{};
        std::string factory = "vr_factory.ini";
        if (GetModuleFileNameA(nullptr, module2, MAX_PATH) != 0) {
            std::string base = module2;
            const auto slash = base.find_last_of("\\/");
            if (slash != std::string::npos) factory = base.substr(0, slash + 1) + "vr_factory.ini";
        }
        file.open(factory);
        if (!file) {
            return false;
        }
    }
    tuned_loaded = true;
    reprojection_margin_pct.store(default_reprojection_margin_pct);
    std::string line;
    while (std::getline(file, line)) {
        const auto equals = line.find('=');
        if (equals == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, equals);
        const float value = std::strtof(line.c_str() + equals + 1, nullptr);
        auto has = [&](const char* name) { return key.find(name) != std::string::npos; };
        if (has("seat_left")) seat_left.store(value);
        if (has("seat_up")) seat_up.store(value);
        if (has("seat_forward")) seat_forward.store(value);
        if (has("fov_scale")) fov_scale.store(value);
        if (has("game_fov")) game_fov_scale.store(value);
        if (has("fill_mode")) fill_mode.store(value > 0.5f ? 1 : 0);
        if (has("format_4x3")) format_4x3.store(value > 0.5f ? 1 : 0);
        if (has("vr_aa")) aa_mode.store(std::clamp(int(value), 0, 2));
        if (has("vr_aa_strength")) aa_strength.store(std::clamp(value, 0.0f, 200.0f));
        if (has("aspect_x")) aspect_x.store(value);
        if (has("aspect_y")) aspect_y.store(value);
        if (has("frame_offset_x")) frame_offset_x.store(value);
        if (has("frame_offset_y")) frame_offset_y.store(value);
        if (has("near")) depth_near.store(value);
        if (has("reversed")) depth_reversed.store(value);
        if (has("brightness")) brightness.store(value);
        if (has("contrast")) contrast.store(value);
        if (has("saturation")) saturation.store(value);
        if (has("sharpness")) sharpness.store(value);
        if (has("stereo_depth")) stereo_depth.store(value > 0.5f ? 1.0f : 0.0f);
        if (has("ipd_mm")) ipd_mm.store(std::clamp(value, 30.0f, 120.0f));
        if (has("position_pct")) position_pct.store(value);
        if (has("distance_cm")) distance_cm.store(value);
        if (has("width_cm")) width_cm.store(value);
        if (has("pitch_offset")) pitch_offset.store(value);
        if (has("yaw_arc_pct")) yaw_arc_pct.store(std::clamp(value, 0.0f, 100.0f));
        if (has("reprojection_margin_pct") && std::isfinite(value))
            reprojection_margin_pct.store(std::clamp(value, 0.0f, 60.0f));
    }
    std::fprintf(stderr, "[vr] tuned settings loaded from %s\n", TunedPath().c_str());
    return true;
}

static bool ReloadTuned() {
    tuned_loaded = false;
    return LoadTuned();
}

void ResetSeat() {
    seat_left.store(0.0f);
    seat_up.store(0.0f);
    seat_forward.store(0.0f);
    SaveTuned();
    ipd_mm.store(0.0f); // back to vr.ini's ipd_mm
    std::fprintf(stderr, "[vr] camera reset: seat 0, IPD %.1f mm\n", IpdMm());
}

void AdjustSeat(float left, float up, float forward) {
    const auto clamp = [](float value) { return std::clamp(value, -1.5f, 1.5f);     SaveTuned();
};
    seat_left.store(clamp(seat_left.load() + left));
    seat_up.store(clamp(seat_up.load() + up));
    seat_forward.store(clamp(seat_forward.load() + forward));
    std::fprintf(stderr, "[vr] seat %.2f left, %.2f up, %.2f forward (metres)\n",
                 seat_left.load(), seat_up.load(), seat_forward.load());
}

void SetEye(int eye) {
    eye_index.store(eye == 0 ? 0 : 1, std::memory_order_relaxed);
}

int Eye() {
    return eye_index.load(std::memory_order_relaxed);
}

void SetInRace(bool value) {
    in_race.store(value, std::memory_order_relaxed);
    in_race_ms.store(GetTickCount64(), std::memory_order_relaxed);
}

bool InRace() {
    // Only while the cockpit camera is actually being built: the pause menu and the results
    // stop it, and the headset must go back to the 2D screen then, not keep the last frame
    // as a giant projection.
    return in_race.load(std::memory_order_relaxed) &&
           GetTickCount64() - in_race_ms.load(std::memory_order_relaxed) < 600;
}

float LastFov() {
    return last_fov.load(std::memory_order_relaxed);
}

void ApplyHeadPose(float* view, bool enabled) {
    if (view == nullptr || !enabled || !Vulkan::Vr::Active()) {
        return;
    }
    // Isolation switch: RYGT_VR_NO_POSE=1 leaves the game's cameras untouched while the session
    // keeps running, which tells whether a device fault comes from the injected pose.
    static const bool no_pose = [] {
        const char* value = std::getenv("RYGT_VR_NO_POSE");
        return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
    }();
    if (no_pose) {
        return;
    }
    const Vulkan::Vr::Pose pose = Vulkan::Vr::CurrentPose();
    if (!pose.valid) {
        return;
    }

    // A degenerate quaternion from either side would replace the game's orientation with garbage,
    // so both are checked before anything is written.
    const float pose_length = std::sqrt(pose.orientation[0] * pose.orientation[0] +
                                        pose.orientation[1] * pose.orientation[1] +
                                        pose.orientation[2] * pose.orientation[2] +
                                        pose.orientation[3] * pose.orientation[3]);
    const float camera_length = std::sqrt(view[4] * view[4] + view[5] * view[5] +
                                          view[6] * view[6] + view[7] * view[7]);
    if (!(pose_length > 0.5f && pose_length < 1.5f) || !(camera_length > 0.5f && camera_length < 1.5f) ||
        !std::isfinite(view[0]) || !std::isfinite(view[1]) || !std::isfinite(view[2])) {
        return;
    }
    // A view whose field of view is not a camera (menu, loading, partial build) is left alone.
    const float fov = view[22];
    if (!std::isfinite(fov) || fov < 10.0f || fov > 150.0f) {
        return;
    }
    last_fov.store(fov, std::memory_order_relaxed);
    // The headset's optics cover ~100 degrees, the game's camera ~50: drawing with the game's
    // angles and stating the headset's to the runtime puts the same thing at different places in
    // the two eyes (double image that slides while the head moves). Draw with the headset's.
    if (const float headset_vfov = runtime_vfov.load(std::memory_order_relaxed);
        headset_vfov >= 30.0f && headset_vfov <= 140.0f) {
        // The game's camera can be drawn wider than the headset's own view: that is what makes the
        // cockpit take the size it has in reality instead of a telephoto's.
        view[22] = std::clamp(headset_vfov * game_fov_scale.load(std::memory_order_relaxed), 10.0f,
                              170.0f);
    }

    // Yaw, pitch and roll can be inverted per axis while the headset's conventions are checked.
    float head[4] = {
        pose.orientation[0] * EnvFloat("RYGT_VR_PITCH", 1.0f),
        pose.orientation[1] * EnvFloat("RYGT_VR_YAW", 1.0f),
        pose.orientation[2] * EnvFloat("RYGT_VR_ROLL", 1.0f),
        pose.orientation[3],
    };
    Normalize(head);

    // A small constant pitch, for a headset whose neutral sits a few degrees off (degrees,
    // positive looks up). Recentring makes this unnecessary in the normal case.
    if (const float offset = EnvFloat("RYGT_VR_PITCH_OFFSET", PitchOffsetDeg());
        offset != 0.0f) {
        const float half = offset * 0.5f * 3.14159265358979f / 180.0f;
        const float q_offset[4] = {std::sin(half), 0.0f, 0.0f, std::cos(half)};
        float tilted[4];
        QuatMul(q_offset, head, tilted);
        for (int i = 0; i < 4; ++i) head[i] = tilted[i];
        Normalize(head);
    }

    const float camera[4] = {view[4], view[5], view[6], view[7]};
    float rotated[4];
    QuatMul(camera, head, rotated);
    Normalize(rotated);
    view[4] = rotated[0];
    view[5] = rotated[1];
    view[6] = rotated[2];
    view[7] = rotated[3];

    // Head translation, in the camera's own frame. Free 6DoF, as in any other VR game: the player
    // can stand up, lean out of the window and step away from the car. The old 0.25 m clamp kept
    // the eyes inside the seat; the limit below is only a guard against a tracking glitch.
    const float scale = EnvFloat("RYGT_VR_POSITION", PositionPct() / 100.0f);
    float local[3] = {pose.position[0] * scale, pose.position[1] * scale, pose.position[2] * scale};
    // The measured horizontal eye-to-pivot radius is 9.65 cm. Remove a fraction
    // of its yaw arc in recentered tracking space. A lean at fixed yaw passes through.
    const float arc_pct = yaw_arc_pct.load(std::memory_order_relaxed);
    if (arc_pct > 0.0f) {
        const auto& q = pose.orientation;
        const float sin_yaw = 2.0f * (q[3] * q[1] + q[0] * q[2]);
        const float cos_yaw = 1.0f - 2.0f * (q[0] * q[0] + q[1] * q[1]);
        const float horizontal = std::hypot(sin_yaw, cos_yaw);
        // Fade the correction when the forward vector becomes vertical and yaw is undefined.
        const float radius = 0.0965f * (arc_pct / 100.0f) * scale / std::max(horizontal, 0.1f);
        local[0] += radius * sin_yaw;
        local[2] += radius * (cos_yaw - horizontal);
    }
    const float length = std::sqrt(local[0] * local[0] + local[1] * local[1] + local[2] * local[2]);
    const float limit = EnvFloat("RYGT_VR_POSITION_LIMIT", 10.0f);
    if (length > limit && length > 1e-6f) {
        for (float& component : local) {
            component *= limit / length;
        }
    }
    // The seat keys move the eyes relative to the game's own eye point (x right, y up, z back;
    // the camera looks down -z, so "forward" subtracts).
    local[0] += seat_left.load(std::memory_order_relaxed);
    local[1] += seat_up.load(std::memory_order_relaxed);
    local[2] -= seat_forward.load(std::memory_order_relaxed);
    // Alternate-frame stereo: this frame is drawn for one eye, half an interpupillary distance to
    // its side (the camera's own x points right).
    const float ipd = EnvFloat("RYGT_VR_IPD", IpdMm() / 1000.0f);
    // The eye offset must use the SAME side as the projection layer's (OpenXR's x points right:
    // the left eye at -ipd/2). With the opposite sign the two pictures opened outwards and never
    // converged; this is what the DriveClub hook does (camera and layer both to the eye's side).
    static const bool one_picture = SettingInt("layered_mono", 1) != 0;
    if (!one_picture) {
        local[0] += eye_index.load(std::memory_order_relaxed) == 0 ? -ipd * 0.5f : ipd * 0.5f;
    }
    float world[3];
    QuatRotate(camera, local, world);
    view[0] += world[0];
    view[1] += world[1];
    view[2] += world[2];
#ifdef _WIN32
    static const bool trace = SettingInt("trace_head_position", 0) != 0;
    if (trace) {
        static thread_local ULONGLONG last_sample = 0;
        const auto now = GetTickCount64();
        if (now - last_sample >= 200) {
            last_sample = now;
            std::fprintf(stderr, "[vr-position] t=%llu camera head_m=%.4f,%.4f,%.4f "
                         "local_m=%.4f,%.4f,%.4f world_delta=%.4f,%.4f,%.4f "
                         "head_q=%.4f,%.4f,%.4f,%.4f scale=%.2f yaw_arc_pct=%.0f\n",
                         now, pose.position[0], pose.position[1], pose.position[2],
                         local[0], local[1], local[2], world[0], world[1], world[2],
                         head[0], head[1], head[2], head[3], scale, arc_pct);
        }
    }
#endif
}

} // namespace Ryty::Vr
