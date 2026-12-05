// SPDX-FileCopyrightText: Copyright 2026 RyGT VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Stage 0 OpenXR integration for the RyGT renderer. See vr_openxr.h for the scope.

#include "video_core/renderer_vulkan/vk_common.h" // Vulkan types for openxr_platform.h
#ifdef _WIN32
#include <windows.h>
#endif

#define XR_USE_GRAPHICS_API_VULKAN
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <SDL3/SDL_openxr.h>
#include <stb_image_write.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

#include "common/game_title.h"
#include "common/logging/log.h"
#include "common/types.h"
#include "ryty_gpu/ryty_vr.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vr/vr_openxr.h"
#include "video_core/renderer_vulkan/vr/vr_shaders.h"

namespace Vulkan::Vr {

namespace {

bool EnvFlag(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
}

float EnvFloat(const char* name, float fallback) {
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return fallback;
    }
    char* end = nullptr;
    const float parsed = std::strtof(value, &end);
    return end != value && std::isfinite(parsed) ? parsed : fallback;
}

template <typename T>
bool LoadXrFunction(XrInstance instance, PFN_xrGetInstanceProcAddr get_proc, const char* name,
                    T& function) {
    PFN_xrVoidFunction raw = nullptr;
    if (get_proc == nullptr || XR_FAILED(get_proc(instance, name, &raw)) || raw == nullptr) {
        return false;
    }
    function = reinterpret_cast<T>(raw);
    return true;
}

struct Api {
    PFN_xrGetInstanceProcAddr GetInstanceProcAddr{};
    PFN_xrDestroyInstance DestroyInstance{};
    PFN_xrGetSystem GetSystem{};
    PFN_xrGetSystemProperties GetSystemProperties{};
    PFN_xrEnumerateViewConfigurationViews EnumerateViewConfigurationViews{};
    PFN_xrCreateSession CreateSession{};
    PFN_xrDestroySession DestroySession{};
    PFN_xrBeginSession BeginSession{};
    PFN_xrEndSession EndSession{};
    PFN_xrPollEvent PollEvent{};
    PFN_xrWaitFrame WaitFrame{};
    PFN_xrBeginFrame BeginFrame{};
    PFN_xrEndFrame EndFrame{};
    PFN_xrLocateSpace LocateSpace{};
    PFN_xrLocateViews LocateViews{};
    PFN_xrCreateReferenceSpace CreateReferenceSpace{};
    PFN_xrDestroySpace DestroySpace{};
    PFN_xrEnumerateSwapchainFormats EnumerateSwapchainFormats{};
    PFN_xrCreateSwapchain CreateSwapchain{};
    PFN_xrDestroySwapchain DestroySwapchain{};
    PFN_xrEnumerateSwapchainImages EnumerateSwapchainImages{};
    PFN_xrAcquireSwapchainImage AcquireSwapchainImage{};
    PFN_xrWaitSwapchainImage WaitSwapchainImage{};
    PFN_xrReleaseSwapchainImage ReleaseSwapchainImage{};
    PFN_xrGetVulkanGraphicsRequirementsKHR GetVulkanGraphicsRequirements{};
    PFN_xrGetVulkanGraphicsDeviceKHR GetVulkanGraphicsDevice{};
    PFN_xrGetVulkanInstanceExtensionsKHR GetVulkanInstanceExtensions{};
    PFN_xrGetVulkanDeviceExtensionsKHR GetVulkanDeviceExtensions{};

    bool Load(XrInstance instance) {
        const bool ok =
            LoadXrFunction(instance, GetInstanceProcAddr, "xrDestroyInstance", DestroyInstance) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrGetSystem", GetSystem) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrGetSystemProperties",
                           GetSystemProperties) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrEnumerateViewConfigurationViews",
                           EnumerateViewConfigurationViews) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrCreateSession", CreateSession) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrDestroySession", DestroySession) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrBeginSession", BeginSession) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrEndSession", EndSession) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrPollEvent", PollEvent) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrWaitFrame", WaitFrame) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrBeginFrame", BeginFrame) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrEndFrame", EndFrame) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrLocateSpace", LocateSpace) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrLocateViews", LocateViews) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrCreateReferenceSpace",
                           CreateReferenceSpace) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrDestroySpace", DestroySpace) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrEnumerateSwapchainFormats",
                           EnumerateSwapchainFormats) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrCreateSwapchain", CreateSwapchain) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrDestroySwapchain", DestroySwapchain) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrEnumerateSwapchainImages",
                           EnumerateSwapchainImages) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrAcquireSwapchainImage",
                           AcquireSwapchainImage) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrWaitSwapchainImage",
                           WaitSwapchainImage) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrReleaseSwapchainImage",
                           ReleaseSwapchainImage) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrGetVulkanGraphicsRequirementsKHR",
                           GetVulkanGraphicsRequirements) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrGetVulkanGraphicsDeviceKHR",
                           GetVulkanGraphicsDevice) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrGetVulkanInstanceExtensionsKHR",
                           GetVulkanInstanceExtensions) &&
            LoadXrFunction(instance, GetInstanceProcAddr, "xrGetVulkanDeviceExtensionsKHR",
                           GetVulkanDeviceExtensions);
        return ok;
    }
};

struct SwapchainImage {
    vk::Image image;
};

struct State {
    std::mutex mutex; // serializes the OpenXR calls made from the present thread

    Instance* instance_source = nullptr;
    bool started = false;
    bool active = false;
    bool session_running = false;
    bool renderer_ready = false;

    Api api{};
    XrInstance instance{XR_NULL_HANDLE};
    XrSystemId system{XR_NULL_SYSTEM_ID};
    XrSession session{XR_NULL_HANDLE};
    XrSpace local_space{XR_NULL_HANDLE};
    XrSpace view_space{XR_NULL_HANDLE};
    XrSwapchain swapchain{XR_NULL_HANDLE};
    XrViewConfigurationType view_config{XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
    XrSessionState session_state{XR_SESSION_STATE_UNKNOWN};
    bool exit_requested = false;

    std::vector<SwapchainImage> images;
    u32 width = 0;
    u32 height = 0;
    vk::Format format{vk::Format::eUndefined};

    vk::Device device;
    vk::PhysicalDevice physical_device;
    vk::Instance vk_instance;
    vk::Queue queue;
    u32 queue_family = 0;

    vk::CommandPool command_pool;
    vk::CommandBuffer command_buffer;
    vk::Fence fence;
    vk::Sampler sampler;
    vk::DescriptorSetLayout descriptor_layout;
    vk::DescriptorPool descriptor_pool;
    std::vector<vk::DescriptorSet> descriptor_sets;
    vk::PipelineLayout pipeline_layout;
    vk::RenderPass render_pass;
    vk::Pipeline pipeline;
    vk::ImageView source_view;
    std::string device_name;

    // Depth stereo: each layer is a real eye, built by moving every pixel of the composited
    // picture by its own depth (see warp.frag). Both eyes then show the same frame.
    vk::Sampler depth_sampler;
    vk::DescriptorSetLayout warp_layout;
    vk::DescriptorPool warp_pool;
    std::vector<vk::DescriptorSet> warp_sets;
    vk::PipelineLayout warp_pipeline_layout;
    vk::Pipeline warp_pipeline;
    vk::Image warp[2]{};
    vk::DeviceMemory warp_memory[2]{};
    vk::ImageView warp_view[2]{};
    vk::Framebuffer warp_framebuffer[2]{};
    bool warp_ready = false;
    // Post-AA: the finished eye picture (copy or depth warp) is smoothed before the copy into the
    // runtime's image. One owned picture per eye, the same size as the eye.
    vk::Image aa[2]{};
    vk::DeviceMemory aa_memory[2]{};
    vk::ImageView aa_view[2]{};
    vk::Framebuffer aa_framebuffer[2]{};
    vk::Pipeline aa_pipeline;
    vk::DescriptorPool aa_pool;
    vk::DescriptorSet aa_sets[2]{};
    // A picture of what is being shown, written on request (the tuning window's button).
    vk::Buffer shot_buffer[2];
    vk::DeviceMemory shot_memory[2];
    // The picture is shrunk on the GPU first: copying the full eye (57 MB) stalled a frame.
    vk::Image shot_small[2];
    vk::DeviceMemory shot_small_memory[2];
    vk::ImageView shot_small_view[2];
    int shot_eye = 0;
    bool shot_pending = false;
    std::array<vk::Image, 2> submitted_eyes{};
    bool depth_eyes = false; // this frame's layers are a real left and right eye
    bool was_in_race = false; // the last frame drove the cockpit (to re-anchor the 2D screen)

    // The game frame is drawn here and then copied into the runtime's swapchain image, the way
    // the DriveClub VR implementation does it: the runtime's image comes from D3D11 memory and is
    // not safe to render into from Vulkan.
    // One picture per eye (alternate-frame stereo): each frame draws into its eye's picture and
    // keeps the other eye's last one, then both are copied side by side into the runtime image.
    vk::Image staging[2];
    vk::DeviceMemory staging_memory[2];
    vk::ImageView staging_view[2];
    vk::Framebuffer staging_framebuffer[2];
    u32 panel_width = 1920;
    XrPosef eye_pose[2]{};
    bool eye_valid[2]{};
    // The runtime's own per-eye fields of view: the picture must cover them or the headset shows a
    // rectangle in the middle (the game's own field of view is much narrower than a Quest 3's).
    XrFovf runtime_fov[2]{};
    XrFovf symmetric_fov{};
    bool runtime_fov_valid = false;
    // The eye's shape (recommended width / height) and the runtime's vertical field of view: the
    // picture is drawn and stated with them, so both eyes and the layer agree.
    float eye_aspect = 1.0f;
    float runtime_vfov = 60.0f;
    // What this GPU can hold at a comfortable frame rate, written for the launcher's VR page.
    int recommended_res = 1;
    // The runtime's own recommended picture size for one eye. Virtual Desktop's "VDXR Render
    // Resolution" scales this number, so the picture must be sized from it or that slider is
    // ignored (and the headset showed a 55% image).
    u32 recommended_width = 0;
    u32 recommended_height = 0;

    // Pose published to the camera hook. Guarded by pose_mutex; never touched by the XR calls.
    std::mutex pose_mutex;
    float pose_q[4]{0.0f, 0.0f, 0.0f, 1.0f};
    float pose_p[3]{0.0f, 0.0f, 0.0f};
    bool pose_valid = false;
    bool have_recenter = false;
    XrQuaternionf recenter_q{0.0f, 0.0f, 0.0f, 1.0f};
    XrVector3f recenter_p{0.0f, 0.0f, 0.0f};
    std::atomic<bool> recenter_requested{false};

    u32 submit_count = 0;
    bool frame_begun = false;
    bool image_acquired = false;
    bool layer_ready = false;
    bool race_picture = false;
    float submitted_fov_scale = 1.0f;
    u32 acquired_index = 0;
    XrTime display_time = 0;
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
};

#ifdef _WIN32
// The launcher is often in front between races: the game window then loses focus and Windows (or
// the game itself) can drop the frame rate. These put the game back in front when a race starts or
// resumes, which is when the player is in the headset anyway.
bool GameWindowInFront() {
    const HWND front = GetForegroundWindow();
    DWORD owner = 0;
    if (front != nullptr) {
        GetWindowThreadProcessId(front, &owner);
    }
    return owner == GetCurrentProcessId();
}

BOOL CALLBACK FocusGameWindowProc(HWND window, LPARAM process) {
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != DWORD(process) || !IsWindowVisible(window) || GetWindow(window, GW_OWNER) != nullptr) {
        return TRUE;
    }
    wchar_t title[256]{};
    if (GetWindowTextW(window, title, 256) == 0) {
        return TRUE;
    }
    ShowWindow(window, SW_RESTORE);
    SetForegroundWindow(window);
    BringWindowToTop(window);
    return FALSE;
}

void FocusGameWindow() {
    if (GameWindowInFront()) {
        return;
    }
    EnumWindows(FocusGameWindowProc, LPARAM(GetCurrentProcessId()));
    static unsigned told = 0;
    if (told++ < 4) {
        LOG_WARNING(Render_Vulkan, "VR: the game window was put back in front (it was not focused)");
    }
}
#endif

State& S() {
    static State state;
    return state;
}

bool CheckXr(const char* what, XrResult result) {
    if (XR_SUCCEEDED(result)) {
        return true;
    }
    LOG_ERROR(Render_Vulkan, "VR: {} failed with XrResult {}", what, static_cast<int>(result));
    return false;
}

// Hamilton product, (x, y, z, w).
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

// The horizontal part of an orientation: a real VR recenter turns the world so the player faces
// straight ahead, and leaves pitch and roll alone (looking up or down must not be "fixed").
XrQuaternionf YawOnly(const XrQuaternionf& q) {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    // Forward (0, 0, -1) rotated by q, flattened onto the horizontal plane.
    float fx = -2.0f * (x * z + w * y);
    float fz = -(1.0f - 2.0f * (x * x + y * y));
    const float length = std::sqrt(fx * fx + fz * fz);
    if (length < 1e-4f) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    fx /= length;
    fz /= length;
    // Recover the yaw of the forward vector. The QBasis rotation gives fx = -sin(yaw), so the
    // sign must be flipped here: with it inverted the recenter produced the conjugate of the
    // head's yaw, and turning 40 deg then recentring rotated the camera 80 deg (the car's side).
    const float yaw = std::atan2(-fx, -fz);
    return {0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
}

void PublishPose(State& s, const XrPosef& pose, bool tracked) {
    if (!tracked) {
        std::lock_guard lock(s.pose_mutex);
        s.pose_valid = false;
        return;
    }
    if (!s.have_recenter || s.recenter_requested.exchange(false)) {
        // Horizontal only, and the position reference is kept: recentring must not move the seat
        // or tilt the view (that is what pushed the picture into the black border).
        s.recenter_q = YawOnly(pose.orientation);
        if (!s.have_recenter) {
            s.recenter_p = pose.position;
        }
        s.have_recenter = true;
    }

    const float q0[4] = {-s.recenter_q.x, -s.recenter_q.y, -s.recenter_q.z, s.recenter_q.w};
    const float qp[4] = {pose.orientation.x, pose.orientation.y, pose.orientation.z,
                         pose.orientation.w};
    float relative[4];
    QuatMul(q0, qp, relative);

    const float delta[3] = {pose.position.x - s.recenter_p.x, pose.position.y - s.recenter_p.y,
                            pose.position.z - s.recenter_p.z};
    float position[3];
    QuatRotate(q0, delta, position);

    std::lock_guard lock(s.pose_mutex);
    std::memcpy(s.pose_q, relative, sizeof(s.pose_q));
    std::memcpy(s.pose_p, position, sizeof(s.pose_p));
    s.pose_valid = true;
}

vk::Format PickFormat(const std::vector<int64_t>& formats, bool& srgb) {
    static constexpr std::array preferred_unorm = {
        static_cast<int64_t>(VK_FORMAT_B8G8R8A8_UNORM),
        static_cast<int64_t>(VK_FORMAT_R8G8B8A8_UNORM),
        static_cast<int64_t>(VK_FORMAT_A2B10G10R10_UNORM_PACK32),
    };
    static constexpr std::array preferred_srgb = {
        static_cast<int64_t>(VK_FORMAT_B8G8R8A8_SRGB),
        static_cast<int64_t>(VK_FORMAT_R8G8B8A8_SRGB),
    };
    const auto has = [&](int64_t format) {
        return std::ranges::find(formats, format) != formats.end();
    };
    for (const auto format : preferred_srgb) {
        if (has(format)) {
            srgb = true;
            return static_cast<vk::Format>(format);
        }
    }
    for (const auto format : preferred_unorm) {
        if (has(format)) {
            srgb = false;
            return static_cast<vk::Format>(format);
        }
    }
    if (!formats.empty()) {
        srgb = false;
        return static_cast<vk::Format>(formats.front());
    }
    return vk::Format::eUndefined;
}

bool CreateSwapchain(State& s) {
    u32 format_count = 0;
    if (!CheckXr("xrEnumerateSwapchainFormats",
                 s.api.EnumerateSwapchainFormats(s.session, 0, &format_count, nullptr)) ||
        format_count == 0) {
        return false;
    }
    std::vector<int64_t> formats(format_count);
    if (!CheckXr("xrEnumerateSwapchainFormats",
                 s.api.EnumerateSwapchainFormats(s.session, format_count, &format_count,
                                                 formats.data()))) {
        return false;
    }
    formats.resize(format_count);
    std::string offered;
    for (const int64_t format : formats) {
        offered += " " + vk::to_string(static_cast<vk::Format>(format));
    }
    LOG_WARNING(Render_Vulkan, "VR: the runtime offers these swapchain formats:{}", offered);
    bool srgb = false;
    const vk::Format format = PickFormat(formats, srgb);
    if (format == vk::Format::eUndefined) {
        LOG_ERROR(Render_Vulkan, "VR: the runtime offers no usable swapchain format");
        return false;
    }

    const auto create = [&](XrSwapchainUsageFlags usage) {
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = usage;
        info.format = static_cast<int64_t>(format);
        info.sampleCount = 1;
        info.width = s.width;
        info.height = s.height;
        info.faceCount = 1;
        info.arraySize = 2; // one layer per eye (stereo)
        info.mipCount = 1;
        return s.api.CreateSwapchain(s.session, &info, &s.swapchain);
    };
    XrResult result = create(XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                             XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT);
    if (XR_FAILED(result)) {
        LOG_WARNING(Render_Vulkan,
                    "VR: the runtime refused a transfer-destination swapchain; retrying without it");
        result = create(XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT);
    }
    if (!CheckXr("xrCreateSwapchain", result)) {
        return false;
    }

    u32 image_count = 0;
    if (!CheckXr("xrEnumerateSwapchainImages",
                 s.api.EnumerateSwapchainImages(s.swapchain, 0, &image_count, nullptr)) ||
        image_count == 0) {
        return false;
    }
    std::vector<XrSwapchainImageVulkanKHR> xr_images(image_count);
    for (auto& image : xr_images) {
        image.type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
    }
    if (!CheckXr("xrEnumerateSwapchainImages",
                 s.api.EnumerateSwapchainImages(
                     s.swapchain, image_count, &image_count,
                     reinterpret_cast<XrSwapchainImageBaseHeader*>(xr_images.data())))) {
        return false;
    }

    s.format = format;
    s.images.clear();
    s.images.reserve(image_count);
    for (auto& xr_image : xr_images) {
        SwapchainImage image{};
        image.image = vk::Image{xr_image.image};
        s.images.push_back(image);
    }
    LOG_WARNING(Render_Vulkan, "VR: swapchain {}x{}, {} images, format {} (sRGB {})", s.width,
             s.height, image_count, vk::to_string(format), srgb);
    return true;
}

// Depth stereo: a pass over the composed picture that moves every pixel along its row by its own
// depth, so layer 0 is the left eye and layer 1 the right, both from this frame (the camera is at
// the centre of the head). Needs the scene depth the presenter hands over with the frame.
bool CreateWarpObjects(State& s) {
    s.depth_sampler = Check<"create the VR depth sampler">(
        s.device.createSampler(vk::SamplerCreateInfo{
            .magFilter = vk::Filter::eNearest,
            .minFilter = vk::Filter::eNearest,
            .mipmapMode = vk::SamplerMipmapMode::eNearest,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge,
            .maxLod = 0.0f,
        }));

    const vk::DescriptorSetLayoutBinding warp_bindings[2]{
        {.binding = 0,
         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
         .descriptorCount = 1,
         .stageFlags = vk::ShaderStageFlagBits::eFragment},
        {.binding = 1,
         .descriptorType = vk::DescriptorType::eCombinedImageSampler,
         .descriptorCount = 1,
         .stageFlags = vk::ShaderStageFlagBits::eFragment},
    };
    s.warp_layout = Check<"create the VR warp descriptor layout">(
        s.device.createDescriptorSetLayout(vk::DescriptorSetLayoutCreateInfo{
            .bindingCount = 2,
            .pBindings = warp_bindings,
        }));
    const u32 set_count = static_cast<u32>(s.images.size());
    const std::vector<vk::DescriptorSetLayout> layouts(set_count, s.warp_layout);
    const vk::DescriptorPoolSize warp_pool_size{
        .type = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = set_count * 2,
    };
    s.warp_pool = Check<"create the VR warp descriptor pool">(
        s.device.createDescriptorPool(vk::DescriptorPoolCreateInfo{
            .maxSets = set_count,
            .poolSizeCount = 1,
            .pPoolSizes = &warp_pool_size,
        }));
    s.warp_sets = Check<"allocate the VR warp descriptor set">(
        s.device.allocateDescriptorSets(vk::DescriptorSetAllocateInfo{
            .descriptorPool = s.warp_pool,
            .descriptorSetCount = set_count,
            .pSetLayouts = layouts.data(),
        }));

    const vk::PushConstantRange warp_push{
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
        .offset = 0,
        .size = 64,
    };
    s.warp_pipeline_layout = Check<"create the VR warp pipeline layout">(
        s.device.createPipelineLayout(vk::PipelineLayoutCreateInfo{
            .setLayoutCount = 1,
            .pSetLayouts = &s.warp_layout,
            .pushConstantRangeCount = 1,
            .pPushConstantRanges = &warp_push,
        }));

    auto [vert_result, vert] = s.device.createShaderModule(
        vk::ShaderModuleCreateInfo{.codeSize = sizeof(kQuadVertSpv), .pCode = kQuadVertSpv});
    auto [frag_result, frag] = s.device.createShaderModule(
        vk::ShaderModuleCreateInfo{.codeSize = sizeof(kWarpFragSpv), .pCode = kWarpFragSpv});
    if (vert_result != vk::Result::eSuccess || frag_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "VR: could not create the warp shader modules");
        return false;
    }
    const vk::PipelineShaderStageCreateInfo stages[2] = {
        {.stage = vk::ShaderStageFlagBits::eVertex, .module = vert, .pName = "main"},
        {.stage = vk::ShaderStageFlagBits::eFragment, .module = frag, .pName = "main"},
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = vk::PrimitiveTopology::eTriangleList,
    };
    const vk::PipelineViewportStateCreateInfo viewport_state{
        .viewportCount = 1,
        .scissorCount = 1,
    };
    const vk::PipelineRasterizationStateCreateInfo raster{
        .depthClampEnable = vk::False,
        .rasterizerDiscardEnable = vk::False,
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .frontFace = vk::FrontFace::eCounterClockwise,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::PipelineColorBlendAttachmentState blend_attachment{
        .blendEnable = vk::False,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blend{
        .attachmentCount = 1,
        .pAttachments = &blend_attachment,
    };
    const vk::DynamicState warp_dynamic_states[] = {vk::DynamicState::eViewport,
                                                    vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{
        .dynamicStateCount = 2,
        .pDynamicStates = warp_dynamic_states,
    };
    const vk::GraphicsPipelineCreateInfo pipeline_info{
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = s.warp_pipeline_layout,
        .renderPass = s.render_pass,
        .subpass = 0,
    };
    auto [result, pipelines] = s.device.createGraphicsPipelines(nullptr, {pipeline_info});
    s.device.destroyShaderModule(vert);
    s.device.destroyShaderModule(frag);
    if (result != vk::Result::eSuccess || pipelines.empty()) {
        LOG_ERROR(Render_Vulkan, "VR: could not create the warp pipeline: {}", vk::to_string(result));
        return false;
    }
    s.warp_pipeline = pipelines.front();

    const vk::PhysicalDeviceMemoryProperties memory = s.physical_device.getMemoryProperties();
    for (int e = 0; e < 2; ++e) {
        s.warp[e] = Check<"create the VR eye image">(s.device.createImage(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = s.format,
            .extent = {s.panel_width, s.height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eColorAttachment |
                     vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled,
        }));
        const vk::MemoryRequirements requirements = s.device.getImageMemoryRequirements(s.warp[e]);
        std::uint32_t memory_type = ~0u;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if ((requirements.memoryTypeBits & (1u << i)) != 0 &&
                (memory.memoryTypes[i].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal) !=
                    vk::MemoryPropertyFlags{}) {
                memory_type = i;
                break;
            }
        }
        if (memory_type == ~0u) {
            LOG_ERROR(Render_Vulkan, "VR: no device-local memory for the eye image");
            return false;
        }
        s.warp_memory[e] = Check<"allocate the VR eye memory">(s.device.allocateMemory(
            vk::MemoryAllocateInfo{
                .allocationSize = requirements.size,
                .memoryTypeIndex = memory_type,
            }));
        Check<"bind the VR eye memory">(
            s.device.bindImageMemory(s.warp[e], s.warp_memory[e], 0));
        s.warp_view[e] = Check<"create the VR eye view">(s.device.createImageView(
            vk::ImageViewCreateInfo{
                .image = s.warp[e],
                .viewType = vk::ImageViewType::e2D,
                .format = s.format,
                .subresourceRange{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            }));
        s.warp_framebuffer[e] = Check<"create the VR eye framebuffer">(
            s.device.createFramebuffer(vk::FramebufferCreateInfo{
                .renderPass = s.render_pass,
                .attachmentCount = 1,
                .pAttachments = &s.warp_view[e],
                .width = s.panel_width,
                .height = s.height,
                .layers = 1,
            }));
    }
    s.warp_ready = true;
    LOG_WARNING(Render_Vulkan, "VR: depth stereo ready ({}x{} per eye)", s.panel_width, s.height);
    return true;
}

bool CreateVulkanObjects(State& s) {
    s.command_pool = Check<"create the VR command pool">(s.device.createCommandPool(vk::CommandPoolCreateInfo{
        .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
        .queueFamilyIndex = s.queue_family,
    }));
    s.command_buffer = Check<"allocate the VR command buffer">(s.device.allocateCommandBuffers(vk::CommandBufferAllocateInfo{
        .commandPool = s.command_pool,
        .level = vk::CommandBufferLevel::ePrimary,
        .commandBufferCount = 1,
    })).front();
    s.fence = Check<"create the VR fence">(s.device.createFence(vk::FenceCreateInfo{}));

    s.sampler = Check<"create the VR sampler">(s.device.createSampler(vk::SamplerCreateInfo{
        .magFilter = vk::Filter::eLinear,
        .minFilter = vk::Filter::eLinear,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        .maxLod = 0.25f,
    }));

    const vk::DescriptorSetLayoutBinding binding{
        .binding = 0,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment,
    };
    s.descriptor_layout = Check<"create the VR descriptor layout">(s.device.createDescriptorSetLayout(vk::DescriptorSetLayoutCreateInfo{
        .bindingCount = 1,
        .pBindings = &binding,
    }));
    const u32 set_count = static_cast<u32>(s.images.size());
    const std::vector<vk::DescriptorSetLayout> layouts(set_count, s.descriptor_layout);
    const vk::DescriptorPoolSize pool_size{
        .type = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = set_count * 1,
    };
    s.descriptor_pool = Check<"create the VR descriptor pool">(s.device.createDescriptorPool(vk::DescriptorPoolCreateInfo{
        .maxSets = set_count,
        .poolSizeCount = 1,
        .pPoolSizes = &pool_size,
    }));
    s.descriptor_sets = Check<"allocate the VR descriptor set">(s.device.allocateDescriptorSets(vk::DescriptorSetAllocateInfo{
        .descriptorPool = s.descriptor_pool,
        .descriptorSetCount = set_count,
        .pSetLayouts = layouts.data(),
    }));

    const vk::PushConstantRange sharpness_range{vk::ShaderStageFlagBits::eFragment, 0,
                                                sizeof(std::array<float, 8>)};
    const vk::PipelineLayoutCreateInfo layout_info{
        .setLayoutCount = 1,
        .pSetLayouts = &s.descriptor_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &sharpness_range,
    };
    s.pipeline_layout = Check<"create the VR pipeline layout">(s.device.createPipelineLayout(layout_info));

    const vk::AttachmentDescription attachment{
        .format = s.format,
        .samples = vk::SampleCountFlagBits::e1,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .stencilLoadOp = vk::AttachmentLoadOp::eDontCare,
        .stencilStoreOp = vk::AttachmentStoreOp::eDontCare,
        .initialLayout = vk::ImageLayout::eUndefined,
        .finalLayout = vk::ImageLayout::eTransferSrcOptimal,
    };
    const vk::AttachmentReference color_reference{
        .attachment = 0,
        .layout = vk::ImageLayout::eColorAttachmentOptimal,
    };
    const vk::SubpassDescription subpass{
        .pipelineBindPoint = vk::PipelineBindPoint::eGraphics,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_reference,
    };
    s.render_pass = Check<"create the VR render pass">(s.device.createRenderPass(vk::RenderPassCreateInfo{
        .attachmentCount = 1,
        .pAttachments = &attachment,
        .subpassCount = 1,
        .pSubpasses = &subpass,
    }));

    const vk::PhysicalDeviceMemoryProperties memory_properties =
        s.physical_device.getMemoryProperties();
    for (int e = 0; e < 2; ++e) {
        const vk::ImageCreateInfo staging_info{
            .imageType = vk::ImageType::e2D,
            .format = s.format,
            .extent = {s.panel_width, s.height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eColorAttachment |
                     vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled,
        };
        s.staging[e] = Check<"create the VR staging image">(s.device.createImage(staging_info));
        const vk::MemoryRequirements staging_requirements =
            s.device.getImageMemoryRequirements(s.staging[e]);
        std::uint32_t staging_type = ~0u;
        for (std::uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i) {
            if ((staging_requirements.memoryTypeBits & (1u << i)) != 0 &&
                (memory_properties.memoryTypes[i].propertyFlags &
                 vk::MemoryPropertyFlagBits::eDeviceLocal) != vk::MemoryPropertyFlags{}) {
                staging_type = i;
                break;
            }
        }
        if (staging_type == ~0u) {
            LOG_ERROR(Render_Vulkan, "VR: no device-local memory for the staging image");
            return false;
        }
        s.staging_memory[e] = Check<"allocate the VR staging memory">(s.device.allocateMemory(
            vk::MemoryAllocateInfo{
                .allocationSize = staging_requirements.size,
                .memoryTypeIndex = staging_type,
            }));
        Check<"bind the VR staging memory">(
            s.device.bindImageMemory(s.staging[e], s.staging_memory[e], 0));
        const vk::ImageViewCreateInfo staging_view_info{
            .image = s.staging[e],
            .viewType = vk::ImageViewType::e2D,
            .format = s.format,
            .subresourceRange{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        s.staging_view[e] = Check<"create the VR staging view">(
            s.device.createImageView(staging_view_info));
        s.staging_framebuffer[e] =
            Check<"create the VR staging framebuffer">(s.device.createFramebuffer(
                vk::FramebufferCreateInfo{
                    .renderPass = s.render_pass,
                    .attachmentCount = 1,
                    .pAttachments = &s.staging_view[e],
                    .width = s.panel_width,
                    .height = s.height,
                    .layers = 1,
                }));
    }

    auto [vert_result, vert] = s.device.createShaderModule(
        vk::ShaderModuleCreateInfo{.codeSize = sizeof(kQuadVertSpv), .pCode = kQuadVertSpv});
    auto [frag_result, frag] = s.device.createShaderModule(
        vk::ShaderModuleCreateInfo{.codeSize = sizeof(kQuadFragSpv), .pCode = kQuadFragSpv});
    if (vert_result != vk::Result::eSuccess || frag_result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "VR: could not create the quad shader modules");
        return false;
    }
    const vk::PipelineShaderStageCreateInfo stages[2] = {
        {.stage = vk::ShaderStageFlagBits::eVertex, .module = vert, .pName = "main"},
        {.stage = vk::ShaderStageFlagBits::eFragment, .module = frag, .pName = "main"},
    };
    const vk::PipelineVertexInputStateCreateInfo vertex_input{};
    const vk::PipelineInputAssemblyStateCreateInfo input_assembly{
        .topology = vk::PrimitiveTopology::eTriangleList,
    };
    const vk::PipelineViewportStateCreateInfo viewport_state{
        .viewportCount = 1,
        .scissorCount = 1,
    };
    const vk::PipelineRasterizationStateCreateInfo raster{
        .depthClampEnable = vk::False,
        .rasterizerDiscardEnable = vk::False,
        .polygonMode = vk::PolygonMode::eFill,
        .cullMode = vk::CullModeFlagBits::eNone,
        .frontFace = vk::FrontFace::eCounterClockwise,
        .lineWidth = 1.0f,
    };
    const vk::PipelineMultisampleStateCreateInfo multisample{
        .rasterizationSamples = vk::SampleCountFlagBits::e1,
    };
    const vk::PipelineColorBlendAttachmentState blend_attachment{
        .blendEnable = vk::False,
        .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                          vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
    };
    const vk::PipelineColorBlendStateCreateInfo blend{
        .attachmentCount = 1,
        .pAttachments = &blend_attachment,
    };
    const vk::DynamicState dynamic_states[] = {vk::DynamicState::eViewport,
                                               vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{
        .dynamicStateCount = 2,
        .pDynamicStates = dynamic_states,
    };
    const vk::GraphicsPipelineCreateInfo pipeline_info{
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vertex_input,
        .pInputAssemblyState = &input_assembly,
        .pViewportState = &viewport_state,
        .pRasterizationState = &raster,
        .pMultisampleState = &multisample,
        .pColorBlendState = &blend,
        .pDynamicState = &dynamic,
        .layout = s.pipeline_layout,
        .renderPass = s.render_pass,
        .subpass = 0,
    };
    auto [result, pipelines] = s.device.createGraphicsPipelines(nullptr, {pipeline_info});
    s.device.destroyShaderModule(vert);
    s.device.destroyShaderModule(frag);
    if (result != vk::Result::eSuccess || pipelines.empty()) {
        LOG_ERROR(Render_Vulkan, "VR: could not create the quad pipeline: {}",
                  vk::to_string(result));
        return false;
    }
    s.pipeline = pipelines.front();
    if (!CreateWarpObjects(s)) {
        return false;
    }
    // Post-AA pictures and pipeline (the same render pass and layout as the copy).
    for (int e = 0; e < 2; ++e) {
        const vk::ImageCreateInfo aa_info{
            .imageType = vk::ImageType::e2D,
            .format = s.format,
            .extent = {s.panel_width, s.height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferSrc,
        };
        s.aa[e] = Check<"create the VR post-AA image">(s.device.createImage(aa_info));
        const vk::MemoryRequirements aa_requirements = s.device.getImageMemoryRequirements(s.aa[e]);
        std::uint32_t aa_type = ~0u;
        for (std::uint32_t i = 0; i < memory_properties.memoryTypeCount; ++i) {
            if ((aa_requirements.memoryTypeBits & (1u << i)) != 0 &&
                (memory_properties.memoryTypes[i].propertyFlags &
                 vk::MemoryPropertyFlagBits::eDeviceLocal) != vk::MemoryPropertyFlags{}) {
                aa_type = i;
                break;
            }
        }
        if (aa_type == ~0u) {
            LOG_ERROR(Render_Vulkan, "VR: no device-local memory for the post-AA image");
            return false;
        }
        s.aa_memory[e] = Check<"allocate the VR post-AA memory">(s.device.allocateMemory(
            vk::MemoryAllocateInfo{.allocationSize = aa_requirements.size, .memoryTypeIndex = aa_type}));
        Check<"bind the VR post-AA memory">(s.device.bindImageMemory(s.aa[e], s.aa_memory[e], 0));
        s.aa_view[e] = Check<"create the VR post-AA view">(s.device.createImageView(
            vk::ImageViewCreateInfo{
                .image = s.aa[e],
                .viewType = vk::ImageViewType::e2D,
                .format = s.format,
                .subresourceRange{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            }));
        s.aa_framebuffer[e] = Check<"create the VR post-AA framebuffer">(s.device.createFramebuffer(
            vk::FramebufferCreateInfo{
                .renderPass = s.render_pass,
                .attachmentCount = 1,
                .pAttachments = &s.aa_view[e],
                .width = s.panel_width,
                .height = s.height,
                .layers = 1,
            }));
    }
    {
        auto [aa_vert_result, aa_vert] = s.device.createShaderModule(
            vk::ShaderModuleCreateInfo{.codeSize = sizeof(kQuadVertSpv), .pCode = kQuadVertSpv});
        auto [aa_frag_result, aa_frag] = s.device.createShaderModule(
            vk::ShaderModuleCreateInfo{.codeSize = sizeof(kPostAaFragSpv), .pCode = kPostAaFragSpv});
        if (aa_vert_result != vk::Result::eSuccess || aa_frag_result != vk::Result::eSuccess) {
            LOG_ERROR(Render_Vulkan, "VR: could not create the post-AA shader modules");
            return false;
        }
        const vk::PipelineShaderStageCreateInfo aa_stages[2] = {
            {.stage = vk::ShaderStageFlagBits::eVertex, .module = aa_vert, .pName = "main"},
            {.stage = vk::ShaderStageFlagBits::eFragment, .module = aa_frag, .pName = "main"},
        };
        const vk::GraphicsPipelineCreateInfo aa_info{
            .stageCount = 2,
            .pStages = aa_stages,
            .pVertexInputState = &vertex_input,
            .pInputAssemblyState = &input_assembly,
            .pViewportState = &viewport_state,
            .pRasterizationState = &raster,
            .pMultisampleState = &multisample,
            .pColorBlendState = &blend,
            .pDynamicState = &dynamic,
            .layout = s.pipeline_layout,
            .renderPass = s.render_pass,
            .subpass = 0,
        };
        auto [aa_result, aa_pipelines] = s.device.createGraphicsPipelines(nullptr, {aa_info});
        s.device.destroyShaderModule(aa_vert);
        s.device.destroyShaderModule(aa_frag);
        if (aa_result != vk::Result::eSuccess || aa_pipelines.empty()) {
            LOG_ERROR(Render_Vulkan, "VR: could not create the post-AA pipeline: {}",
                      vk::to_string(aa_result));
            return false;
        }
        s.aa_pipeline = aa_pipelines.front();
    }
    {
        const vk::DescriptorPoolSize aa_pool_size{
            .type = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 2,
        };
        s.aa_pool = Check<"create the VR post-AA descriptor pool">(s.device.createDescriptorPool(
            vk::DescriptorPoolCreateInfo{
                .maxSets = 2,
                .poolSizeCount = 1,
                .pPoolSizes = &aa_pool_size,
            }));
        const std::array<vk::DescriptorSetLayout, 2> aa_layouts{s.descriptor_layout,
                                                               s.descriptor_layout};
        const auto aa_sets = Check<"allocate the VR post-AA descriptor sets">(
            s.device.allocateDescriptorSets(vk::DescriptorSetAllocateInfo{
                .descriptorPool = s.aa_pool,
                .descriptorSetCount = 2,
                .pSetLayouts = aa_layouts.data(),
            }));
        s.aa_sets[0] = aa_sets[0];
        s.aa_sets[1] = aa_sets[1];
    }
    return true;
}

void PumpEvents(State& s) {
    for (;;) {
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        const XrResult result = s.api.PollEvent(s.instance, &event);
        if (result == XR_EVENT_UNAVAILABLE) {
            return;
        }
        if (XR_FAILED(result)) {
            LOG_ERROR(Render_Vulkan, "VR: xrPollEvent failed with {}", static_cast<int>(result));
            return;
        }
        if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            const auto& changed =
                *reinterpret_cast<const XrEventDataSessionStateChanged*>(&event);
            if (changed.state != s.session_state) {
                LOG_WARNING(Render_Vulkan, "VR: session state {} -> {}",
                            static_cast<int>(s.session_state), static_cast<int>(changed.state));
            }
            s.session_state = changed.state;
            switch (changed.state) {
            case XR_SESSION_STATE_READY: {
                XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                begin.primaryViewConfigurationType = s.view_config;
                if (CheckXr("xrBeginSession", s.api.BeginSession(s.session, &begin))) {
                    s.session_running = true;
                    LOG_WARNING(Render_Vulkan, "VR: session started");
                }
                break;
            }
            case XR_SESSION_STATE_STOPPING:
                if (s.session_running) {
                    s.api.EndSession(s.session);
                    s.session_running = false;
                    LOG_INFO(Render_Vulkan, "VR: session stopped");
                }
                break;
            case XR_SESSION_STATE_EXITING:
            case XR_SESSION_STATE_LOSS_PENDING:
                s.exit_requested = true;
                break;
            case XR_SESSION_STATE_FOCUSED:
                s.recenter_requested.store(true);
                break;
            default:
                break;
            }
        }
    }
}

// xrEndFrame requires a valid XrFrameEndInfo even when nothing is rendered; passing nullptr made
// VDXR read address zero.
void EndEmptyFrame(State& s, XrTime display_time) {
    XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
    info.displayTime = display_time;
    info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    info.layerCount = 0;
    info.layers = nullptr;
    // The runtime may submit while it ends the frame; same queue mutex as the presenter.
    std::lock_guard queue_lock{Scheduler::submit_mutex};
    (void)CheckXr("xrEndFrame (idle)", s.api.EndFrame(s.session, &info));
}

} // namespace

bool Requested() {
    static const bool requested = [] {
        if (Common::IsGt7()) return false;
        // An environment value wins over vr.ini, including an explicit 0 (Play-Flat.bat).
        if (const char* env = std::getenv("RYGT_VR"); env != nullptr && env[0] != '\0') {
            return std::strcmp(env, "0") != 0;
        }
        if (const char* env = std::getenv("SHADGT_VR"); env != nullptr && env[0] != '\0') {
            return std::strcmp(env, "0") != 0;
        }
        // The launcher's VR page: vr.ini next to the game (written as enabled = 1 or 0).
        return Ryty::Vr::SettingInt("enabled", 0) == 1;
    }();
    return requested;
}

bool Active() {
    return S().active;
}

Pose CurrentPose() {
    State& s = S();
    std::lock_guard lock(s.pose_mutex);
    Pose pose{};
    std::memcpy(pose.orientation, s.pose_q, sizeof(pose.orientation));
    std::memcpy(pose.position, s.pose_p, sizeof(pose.position));
    pose.valid = s.pose_valid;
    return pose;
}

void RequestRecenter() {
    S().have_recenter = false; // re-capture the position reference as well (F7/F8)
    S().recenter_requested.store(true);
}

void Attach(Instance& instance) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.instance_source = &instance;
}

bool Start(Instance& instance) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (s.started) {
        return s.active;
    }
    s.started = true;
    if (!Requested()) {
        return false;
    }

    // The OpenXR-MotionCompensation layer crashes inside its frame loop with this renderer (null
    // read in xrWaitFrame). The layer ships a documented off switch; turn it off for this process
    // only, before the loader is opened.
    _putenv_s("DISABLE_XR_APILAYER_NOVENDOR_motion_compensation", "1");

    if (!SDL_OpenXR_LoadLibrary()) {
        LOG_ERROR(Render_Vulkan, "VR: no OpenXR loader: {}", SDL_GetError());
        return false;
    }
    s.api.GetInstanceProcAddr = SDL_OpenXR_GetXrGetInstanceProcAddr();
    if (s.api.GetInstanceProcAddr == nullptr) {
        LOG_ERROR(Render_Vulkan, "VR: the OpenXR loader exposes no xrGetInstanceProcAddr");
        return false;
    }

    PFN_xrEnumerateInstanceExtensionProperties enumerate_extensions = nullptr;
    LoadXrFunction(XR_NULL_HANDLE, s.api.GetInstanceProcAddr,
                   "xrEnumerateInstanceExtensionProperties", enumerate_extensions);
    bool has_vulkan_enable = false;
    u32 extension_count = 0;
    if (enumerate_extensions != nullptr &&
        enumerate_extensions(nullptr, 0, &extension_count, nullptr) == XR_SUCCESS && extension_count > 0) {
        std::vector<XrExtensionProperties> extensions(extension_count);
        for (auto& extension : extensions) {
            extension.type = XR_TYPE_EXTENSION_PROPERTIES;
        }
        if (enumerate_extensions(nullptr, extension_count, &extension_count, extensions.data()) ==
            XR_SUCCESS) {
            for (const auto& extension : extensions) {
                if (std::strcmp(extension.extensionName, XR_KHR_VULKAN_ENABLE_EXTENSION_NAME) == 0) {
                    has_vulkan_enable = true;
                }
            }
        }
    }
    if (!has_vulkan_enable) {
        LOG_ERROR(Render_Vulkan,
                  "VR: the runtime does not offer {}; the game runs without VR",
                  XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
        return false;
    }

    PFN_xrCreateInstance create_instance = nullptr;
    if (!LoadXrFunction(XR_NULL_HANDLE, s.api.GetInstanceProcAddr, "xrCreateInstance",
                        create_instance)) {
        LOG_ERROR(Render_Vulkan, "VR: the runtime has no xrCreateInstance");
        return false;
    }
    const char* extensions[] = {XR_KHR_VULKAN_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo create_info{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(create_info.applicationInfo.applicationName, "RyGT",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    create_info.applicationInfo.applicationVersion = 1;
    std::strncpy(create_info.applicationInfo.engineName, "shadGT", XR_MAX_ENGINE_NAME_SIZE - 1);
    create_info.applicationInfo.engineVersion = 1;
    create_info.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    create_info.enabledExtensionCount = 1;
    create_info.enabledExtensionNames = extensions;
    if (!CheckXr("xrCreateInstance", create_instance(&create_info, &s.instance))) {
        return false;
    }
    if (!s.api.Load(s.instance)) {
        LOG_ERROR(Render_Vulkan, "VR: the runtime is missing OpenXR entry points");
        return false;
    }

    XrSystemGetInfo system_info{XR_TYPE_SYSTEM_GET_INFO};
    system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!CheckXr("xrGetSystem", s.api.GetSystem(s.instance, &system_info, &s.system))) {
        return false;
    }

    XrSystemProperties properties{XR_TYPE_SYSTEM_PROPERTIES};
    if (CheckXr("xrGetSystemProperties",
                s.api.GetSystemProperties(s.instance, s.system, &properties))) {
        s.device_name = properties.systemName;
        LOG_WARNING(Render_Vulkan, "VR: runtime \"{}\", vendor {:#x}", properties.systemName,
                 properties.vendorId);
    }

    XrGraphicsRequirementsVulkanKHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
    if (!CheckXr("xrGetVulkanGraphicsRequirementsKHR",
                 s.api.GetVulkanGraphicsRequirements(s.instance, s.system, &requirements))) {
        return false;
    }

    s.vk_instance = instance.GetInstance();
    s.physical_device = instance.GetPhysicalDevice();
    s.device = instance.GetDevice();
    s.queue = instance.GetPresentQueue();
    s.queue_family = instance.GetPresentQueueFamilyIndex();

    VkPhysicalDevice xr_physical_device = VK_NULL_HANDLE;
    if (!CheckXr("xrGetVulkanGraphicsDeviceKHR",
                 s.api.GetVulkanGraphicsDevice(s.instance, s.system, s.vk_instance,
                                               &xr_physical_device))) {
        return false;
    }
    if (vk::PhysicalDevice{xr_physical_device} != s.physical_device) {
        LOG_ERROR(Render_Vulkan,
                  "VR: the runtime wants another GPU than the renderer; the game runs without VR");
        return false;
    }

    if (s.api.GetVulkanDeviceExtensions != nullptr) {
        u32 size = 0;
        if (s.api.GetVulkanDeviceExtensions(s.instance, s.system, 0, &size, nullptr) ==
                XR_SUCCESS &&
            size > 0) {
            std::string buffer(size, '\0');
            if (s.api.GetVulkanDeviceExtensions(s.instance, s.system, size, &size,
                                                buffer.data()) == XR_SUCCESS) {
                LOG_WARNING(Render_Vulkan, "VR: the runtime asks for device extensions: {}",
                         buffer);
            }
        }
    }

    XrGraphicsBindingVulkanKHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    binding.instance = s.vk_instance;
    binding.physicalDevice = s.physical_device;
    binding.device = s.device;
    binding.queueFamilyIndex = s.queue_family;
    binding.queueIndex = 0;
    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
    session_info.next = &binding;
    session_info.systemId = s.system;
    if (!CheckXr("xrCreateSession", s.api.CreateSession(s.instance, &session_info, &s.session))) {
        return false;
    }

    XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    space_info.poseInReferenceSpace = {{0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}};
    if (!CheckXr("xrCreateReferenceSpace (local)",
                 s.api.CreateReferenceSpace(s.session, &space_info, &s.local_space))) {
        return false;
    }
    // Some runtimes only consider a session a VR session once a stage space exists; create one if
    // the runtime offers it, and keep using the seated space for the panel.
    XrSpace stage_space{XR_NULL_HANDLE};
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    if (XR_FAILED(s.api.CreateReferenceSpace(s.session, &space_info, &stage_space))) {
        LOG_WARNING(Render_Vulkan, "VR: the runtime has no stage space (seated only)");
        stage_space = XR_NULL_HANDLE;
    }
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (!CheckXr("xrCreateReferenceSpace (view)",
                 s.api.CreateReferenceSpace(s.session, &space_info, &s.view_space))) {
        return false;
    }

    u32 view_count = 0;
    if (!CheckXr("xrEnumerateViewConfigurationViews",
                 s.api.EnumerateViewConfigurationViews(s.instance, s.system, s.view_config, 0,
                                                       &view_count, nullptr)) ||
        view_count == 0) {
        return false;
    }
    std::vector<XrViewConfigurationView> views(view_count);
    for (auto& view : views) {
        view.type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
    }
    if (!CheckXr("xrEnumerateViewConfigurationViews",
                 s.api.EnumerateViewConfigurationViews(s.instance, s.system, s.view_config,
                                                       view_count, &view_count, views.data()))) {
        return false;
    }
    s.width = views[0].recommendedImageRectWidth;
    s.height = views[0].recommendedImageRectHeight;
    s.recommended_width = views[0].recommendedImageRectWidth;
    s.recommended_height = views[0].recommendedImageRectHeight;
    s.eye_aspect = s.height != 0 ? static_cast<float>(s.width) / static_cast<float>(s.height)
                                 : 1.0f;
    // The launcher's VR page shows the headset, the GPU and the resolution recommended for it.
    const vk::PhysicalDeviceProperties gpu_properties = s.physical_device.getProperties();
    std::uint64_t vram_bytes = 0;
    for (const vk::MemoryHeap& heap : s.physical_device.getMemoryProperties().memoryHeaps) {
        if ((heap.flags & vk::MemoryHeapFlagBits::eDeviceLocal) != vk::MemoryHeapFlags{}) {
            vram_bytes = std::max<std::uint64_t>(vram_bytes, heap.size);
        }
    }
    const std::uint64_t vram_mb = vram_bytes / (1024ull * 1024ull);
    s.recommended_res = vram_mb >= 20000 ? 3 : vram_mb >= 14000 ? 2 : vram_mb >= 8000 ? 1 : 0;
    Ryty::Vr::WriteDetectedHeadset(s.device_name.c_str(), s.width, s.height, gpu_properties.deviceName,
                                   static_cast<unsigned>(vram_mb), s.recommended_res);
    LOG_WARNING(Render_Vulkan, "VR: {} views, recommended {}x{} per eye, panel {}x{}", view_count,
                views[0].recommendedImageRectWidth, views[0].recommendedImageRectHeight, s.width,
                s.height);

    // Swapchain and pipeline wait for the headset: some runtimes (VDXR among them) crash if a
    // swapchain is created before the session is presenting. With the headset off the game then
    // simply runs flat, and VR starts the moment the headset shows the session.
    s.active = true;
    s.recenter_requested.store(true);
    LOG_WARNING(Render_Vulkan,
                "VR: session created (state {}, runtime '{}'); waiting for the headset to present",
                static_cast<int>(s.session_state), s.device_name);
    return true;
}

void Stop() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.active = false;
    s.session_running = false;
    if (s.device) {
        s.device.waitIdle();
        s.images.clear();
        for (int e = 0; e < 2; ++e) {
            if (s.staging_framebuffer[e]) s.device.destroyFramebuffer(s.staging_framebuffer[e]);
            if (s.staging_view[e]) s.device.destroyImageView(s.staging_view[e]);
            if (s.staging[e]) s.device.destroyImage(s.staging[e]);
            if (s.staging_memory[e]) s.device.freeMemory(s.staging_memory[e]);
        }
        if (s.depth_sampler) s.device.destroySampler(s.depth_sampler);
        if (s.warp_pipeline) s.device.destroyPipeline(s.warp_pipeline);
        if (s.warp_pipeline_layout) s.device.destroyPipelineLayout(s.warp_pipeline_layout);
        for (int e = 0; e < 2; ++e) {
            if (s.warp_framebuffer[e]) s.device.destroyFramebuffer(s.warp_framebuffer[e]);
            if (s.warp_view[e]) s.device.destroyImageView(s.warp_view[e]);
            if (s.warp[e]) s.device.destroyImage(s.warp[e]);
            if (s.warp_memory[e]) s.device.freeMemory(s.warp_memory[e]);
        }
        if (s.warp_pool) s.device.destroyDescriptorPool(s.warp_pool);
        if (s.warp_layout) s.device.destroyDescriptorSetLayout(s.warp_layout);
        if (s.pipeline) s.device.destroyPipeline(s.pipeline);
        if (s.pipeline_layout) s.device.destroyPipelineLayout(s.pipeline_layout);
        if (s.render_pass) s.device.destroyRenderPass(s.render_pass);
        if (s.descriptor_pool) s.device.destroyDescriptorPool(s.descriptor_pool);
        if (s.descriptor_layout) s.device.destroyDescriptorSetLayout(s.descriptor_layout);
        if (s.sampler) s.device.destroySampler(s.sampler);
        if (s.fence) s.device.destroyFence(s.fence);
        if (s.command_pool) s.device.destroyCommandPool(s.command_pool);
    }
    s.pipeline = nullptr;
    s.pipeline_layout = nullptr;
    s.render_pass = nullptr;
    s.descriptor_pool = nullptr;
    s.descriptor_layout = nullptr;
    s.sampler = nullptr;
    s.fence = nullptr;
    s.command_pool = nullptr;
    s.command_buffer = nullptr;
    s.source_view = nullptr;
    for (int e = 0; e < 2; ++e) {
        s.staging_framebuffer[e] = nullptr;
        s.staging_view[e] = nullptr;
        s.staging[e] = nullptr;
        s.staging_memory[e] = nullptr;
        s.eye_valid[e] = false;
    }

    if (s.api.DestroySwapchain && s.swapchain != XR_NULL_HANDLE) {
        s.api.DestroySwapchain(s.swapchain);
    }
    s.swapchain = XR_NULL_HANDLE;
    if (s.api.DestroySpace) {
        if (s.view_space != XR_NULL_HANDLE) s.api.DestroySpace(s.view_space);
        if (s.local_space != XR_NULL_HANDLE) s.api.DestroySpace(s.local_space);
    }
    s.view_space = XR_NULL_HANDLE;
    s.local_space = XR_NULL_HANDLE;
    if (s.api.DestroySession && s.session != XR_NULL_HANDLE) {
        s.api.DestroySession(s.session);
    }
    s.session = XR_NULL_HANDLE;
    if (s.api.DestroyInstance && s.instance != XR_NULL_HANDLE) {
        s.api.DestroyInstance(s.instance);
    }
    s.instance = XR_NULL_HANDLE;
    if (s.started) {
        SDL_OpenXR_UnloadLibrary();
    }
}

void SubmitFrame(const FrameSource& source, vk::CommandBuffer cmd) {
    static bool first_frame = true;
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (!s.active || s.exit_requested) {
        return;
    }
    if (first_frame) {
        first_frame = false;
        LOG_WARNING(Render_Vulkan, "VR: the presenter reached its first frame (session state {})",
                    static_cast<int>(s.session_state));
    }

    PumpEvents(s);
    Ryty::Vr::PollLiveSettings();
    Ryty::Vr::PollRecenterButton();
    if (Ryty::Vr::TakeShotRequest() > 0) {
        s.shot_pending = true;
    }

#ifdef _WIN32
    {
        // F8 recentres: where the head is becomes the seat. The numpad moves the seat relative to
        // the game's own eye point (8/2 up/down, 4/6 left/right, 9/3 forward/back; with Ctrl the
        // step is 10 cm instead of 5 cm). Same idea as the DriveClub build's keys.
        static std::array<bool, 256> key_down{};
        const auto pressed = [](int key) {
            const bool now = (GetAsyncKeyState(key) & 0x8000) != 0;
            const bool was = key_down[static_cast<std::size_t>(key & 0xFF)];
            key_down[static_cast<std::size_t>(key & 0xFF)] = now;
            return now && !was;
        };
        if (pressed(VK_F8)) {
            // Same as the joystick button: re-capture the horizontal direction AND the position
            // reference, so the view also returns to the seat's own front/back point.
            Ryty::Vr::Recenter();
        }
        if (pressed(VK_F7)) {
            // F7 only restores the tuned defaults (the view settings). It must not recentre: the
            // joystick button and F8 are the recentre keys.
            Ryty::Vr::ResetView();
        }
        const float step = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 ? 0.10f : 0.05f;
        if (pressed(VK_NUMPAD8)) Ryty::Vr::AdjustSeat(0.0f, step, 0.0f);
        if (pressed(VK_NUMPAD2)) Ryty::Vr::AdjustSeat(0.0f, -step, 0.0f);
        if (pressed(VK_NUMPAD4)) Ryty::Vr::AdjustSeat(-step, 0.0f, 0.0f);
        if (pressed(VK_NUMPAD6)) Ryty::Vr::AdjustSeat(step, 0.0f, 0.0f);
        if (pressed(VK_NUMPAD9)) Ryty::Vr::AdjustSeat(0.0f, 0.0f, step);
        if (pressed(VK_NUMPAD3)) Ryty::Vr::AdjustSeat(0.0f, 0.0f, -step);
        if (pressed(VK_ADD)) {
            if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) Ryty::Vr::AdjustIpd(1.0f);
            else Ryty::Vr::AdjustStereo(0.05f);
        }
        if (pressed(VK_SUBTRACT)) {
            if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) Ryty::Vr::AdjustIpd(-1.0f);
            else Ryty::Vr::AdjustStereo(-0.05f);
        }
        if (pressed(VK_OEM_PLUS)) {
            if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) Ryty::Vr::AdjustIpd(1.0f);
            else Ryty::Vr::AdjustStereo(0.05f);
        }
        if (pressed(VK_OEM_MINUS)) {
            if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) Ryty::Vr::AdjustIpd(-1.0f);
            else Ryty::Vr::AdjustStereo(-0.05f);
        }
        if (pressed(VK_F5)) Ryty::Vr::AdjustStereo(-0.05f);
        // Page Up / Page Down: the game's own field of view (the cockpit's size).
        const bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        // Ctrl + B: save everything tuned in the game as the default for the next start.
        if (ctrl && pressed('B')) {
            Ryty::Vr::SaveTuned();
        }
        const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        // The game swallows the F and Page keys, so everything lives on the arrows:
        //   Ctrl + left/right  the picture's width      Ctrl + up/down  the picture's height
        //   Ctrl+Shift + l/r   parallax - / +           Ctrl+Shift + up/down  fill mode / mono
        const bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        if (pressed(VK_LEFT)) {
            if (ctrl && shift) Ryty::Vr::AdjustFrameOffsetX(-0.005f);
            else if (ctrl && alt) Ryty::Vr::AdjustDepthNear(-0.01f);
            else if (ctrl) Ryty::Vr::AdjustAspectX(-0.02f);
        }
        if (pressed(VK_RIGHT)) {
            if (ctrl && shift) Ryty::Vr::AdjustFrameOffsetX(0.005f);
            else if (ctrl && alt) Ryty::Vr::AdjustDepthNear(0.01f);
            else if (ctrl) Ryty::Vr::AdjustAspectX(0.02f);
        }
        if (pressed(VK_PRIOR)) {
            if (ctrl) Ryty::Vr::AdjustAspectX(-0.02f);
            else Ryty::Vr::AdjustGameFov(-0.02f);
        }
        if (pressed(VK_NEXT)) {
            if (ctrl) Ryty::Vr::AdjustAspectX(0.02f);
            else Ryty::Vr::AdjustGameFov(0.02f);
        }
        if (pressed(VK_UP)) {
            if (ctrl && shift) Ryty::Vr::AdjustFrameOffsetY(-0.005f);
            else if (ctrl && alt) Ryty::Vr::ToggleFillMode();
            else if (ctrl) Ryty::Vr::AdjustAspectY(-0.02f);
            else Ryty::Vr::AdjustFov(0.02f);
        }
        if (pressed(VK_DOWN)) {
            if (ctrl && shift) Ryty::Vr::AdjustFrameOffsetY(0.005f);
            else if (ctrl) Ryty::Vr::AdjustAspectY(0.02f);
            else Ryty::Vr::AdjustFov(-0.02f);
        }
        // Depth stereo tuning, live: F9 flips the depth convention, F10/F11 change the game's near
        // plane (the strength of the sideways move), F12 turns the second eye on and off.
        if (pressed(VK_F9)) Ryty::Vr::ToggleDepthReversed();
        if (pressed(VK_F10)) Ryty::Vr::AdjustDepthNear(-0.01f);
        if (pressed(VK_F11)) Ryty::Vr::AdjustDepthNear(0.01f);
        if (pressed(VK_F12)) Ryty::Vr::ToggleStereoDepth();
        // F6: the cockpit picture in 16:9 or 4:3 (the launcher's VR page has the same switch).
        if (pressed(VK_F6)) Ryty::Vr::ToggleFormat4x3();
    }
#endif

#ifdef _WIN32
    {
        static bool was_in_race = false;
        const bool in_race = Ryty::Vr::InRace();
        if (in_race && !was_in_race) {
            FocusGameWindow();
        }
        was_in_race = in_race;
    }
#endif

    static const bool no_loop = [] {
        const char* value = std::getenv("RYGT_VR_NO_LOOP");
        return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
    }();
    if (no_loop) {
        return;
    }
    if (!s.session_running) {
        return;
    }

    {
        static auto last_heartbeat = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (!s.renderer_ready &&
            std::chrono::duration_cast<std::chrono::seconds>(now - last_heartbeat).count() >= 5) {
            last_heartbeat = now;
            LOG_WARNING(Render_Vulkan,
                        "VR: waiting for the headset (state {}; 2 = READY, 3 = SYNCHRONIZED, 4 = "
                        "VISIBLE; running {})",
                        static_cast<int>(s.session_state), s.session_running);
        }
    }

    if (!s.renderer_ready && s.session_state >= XR_SESSION_STATE_VISIBLE) {
        // The runtime's recommendation is the reference, not a fixed table: VDXR multiplies it by
        // Virtual Desktop's "VDXR Render Resolution", so following it is what makes that slider
        // work. The launcher picks a fraction of it (LOW 50%, MEDIUM 65%, HIGH 80%, GODLIKE 100%),
        // and the width follows the eye's own shape.
        static constexpr float quality_scale[4] = {0.50f, 0.65f, 0.80f, 1.00f};
        const bool auto_res = Ryty::Vr::SettingInt("res_auto", 1) != 0;
        const int level =
            auto_res ? s.recommended_res : std::clamp(Ryty::Vr::SettingInt("res", 1), 0, 3);
        const u32 reference =
            s.recommended_height != 0 ? s.recommended_height : 1800u;
        s.height = static_cast<unsigned>(
            std::lround(static_cast<float>(reference) * quality_scale[level]));
        s.panel_width = static_cast<unsigned>(std::lround(s.height * s.eye_aspect));
        s.width = s.panel_width; // each layer is one eye; the swapchain has two layers
        LOG_WARNING(Render_Vulkan,
                    "VR: the headset is visible (state {}); swapchain {}x{} per eye, {}% of the "
                    "runtime's {}x{} (level {} of 4)",
                    static_cast<int>(s.session_state), s.width, s.height,
                    static_cast<int>(std::lround(quality_scale[level] * 100.0f)),
                    s.recommended_width, s.recommended_height, level + 1);
        bool created = false;
        {
            std::lock_guard queue_lock{Scheduler::submit_mutex};
            created = CreateSwapchain(s);
        }
        if (!created || !CreateVulkanObjects(s)) {
            LOG_ERROR(Render_Vulkan, "VR: could not set up the headset swapchain; VR is off");
            s.active = false;
            return;
        }
        s.renderer_ready = true;
        LOG_WARNING(Render_Vulkan, "VR: ready (alternate-frame stereo, {}x{} per eye, resolution {} of 4)",
                    s.panel_width, s.height, level + 1);
    }

    XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState frame_state{XR_TYPE_FRAME_STATE};
    if (!CheckXr("xrWaitFrame", s.api.WaitFrame(s.session, &wait_info, &frame_state))) {
        s.active = false;
        return;
    }

    {
        std::lock_guard queue_lock{Scheduler::submit_mutex};
        XrFrameBeginInfo begin_info{XR_TYPE_FRAME_BEGIN_INFO};
        if (!CheckXr("xrBeginFrame", s.api.BeginFrame(s.session, &begin_info))) {
            return;
        }
    }
    s.frame_begun = true;
    s.display_time = frame_state.predictedDisplayTime;
    s.image_acquired = false;
    s.layer_ready = false;

    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if (s.api.LocateSpace(s.view_space, s.local_space, frame_state.predictedDisplayTime,
                          &location) == XR_SUCCESS) {
        const bool tracked =
            (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0 &&
            (location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0 &&
            (location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT) != 0;
        PublishPose(s, location.pose, tracked);
    }

    if (s.api.LocateViews != nullptr) {
        XrViewLocateInfo view_locate{XR_TYPE_VIEW_LOCATE_INFO};
        view_locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        view_locate.displayTime = frame_state.predictedDisplayTime;
        view_locate.space = s.local_space;
        XrViewState view_state{XR_TYPE_VIEW_STATE};
        XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        std::uint32_t view_count = 0;
        if (s.api.LocateViews(s.session, &view_locate, &view_state, 2, &view_count, views) ==
                XR_SUCCESS &&
            view_count == 2) {
            s.runtime_fov[0] = views[0].fov;
            s.runtime_fov[1] = views[1].fov;
            // One symmetric field of view covering both eyes' optics: the game draws symmetric
            // pictures, so the layer must state symmetric angles (the wider of each side).
            const auto tan_max = [](const XrFovf& fov) {
                return std::array<float, 2>{
                    std::max(std::abs(std::tan(fov.angleLeft)), std::abs(std::tan(fov.angleRight))),
                    std::max(std::abs(std::tan(fov.angleUp)), std::abs(std::tan(fov.angleDown)))};
            };
            const auto first = tan_max(views[0].fov);
            const auto second = tan_max(views[1].fov);
            const float tan_x = std::max(first[0], second[0]);
            const float tan_y = std::max(first[1], second[1]);
            s.symmetric_fov = XrFovf{-std::atan(tan_x), std::atan(tan_x), std::atan(tan_y),
                                     -std::atan(tan_y)};
            s.runtime_fov_valid = true;
            s.runtime_vfov = 2.0f * std::atan(tan_y) * 180.0f / 3.14159265358979f;
            Ryty::Vr::SetRuntimeFov(s.runtime_vfov);
        }
    }

    static const bool no_copy = [] {
        const char* value = std::getenv("RYGT_VR_NO_COPY");
        return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
    }();
    if (!frame_state.shouldRender || no_copy || cmd == nullptr || !s.renderer_ready) {
        return;
    }

    // The eye this frame was drawn for (the camera hook used the same value).
    const int eye = Ryty::Vr::Eye();

    u32 image_index = 0;
    {
        std::lock_guard queue_lock{Scheduler::submit_mutex};
        if (!CheckXr("xrAcquireSwapchainImage",
                     s.api.AcquireSwapchainImage(s.swapchain, nullptr, &image_index))) {
            return;
        }
        XrSwapchainImageWaitInfo image_wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        image_wait.timeout = XR_INFINITE_DURATION;
        if (!CheckXr("xrWaitSwapchainImage", s.api.WaitSwapchainImage(s.swapchain, &image_wait))) {
            s.api.ReleaseSwapchainImage(s.swapchain, nullptr);
            return;
        }
    }
    s.acquired_index = image_index;
    s.image_acquired = true;

    if (source.view != nullptr) {
        s.source_view = source.view;
        const vk::DescriptorImageInfo descriptor_image{
            .sampler = s.sampler,
            .imageView = source.view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        s.device.updateDescriptorSets(
            vk::WriteDescriptorSet{
                .dstSet = s.descriptor_sets[image_index],
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &descriptor_image,
            },
            {});
    }

    const u32 panel_width = s.panel_width;
    const u32 panel_height = s.height;
    const float source_aspect =
        source.height != 0 ? static_cast<float>(source.width) / source.height : 16.0f / 9.0f;
    // The cockpit picture format (the launcher's switch / F6). 16:9 shows the whole frame; 4:3
    // is a centre crop of it, so it fills more of the eye's height. Both show the complete
    // picture, which is what puts real image on the sides instead of black.
    s.race_picture = Ryty::Vr::InRace();
    const bool format_4x3 = s.race_picture && Ryty::Vr::Format4x3() == 1;
    const float picture_aspect = format_4x3 ? 4.0f / 3.0f : source_aspect;
    // The shader's x scale: the 4:3 crop keeps (4/3)/source_aspect of the frame's width.
    const float uv_scale_x = Ryty::Vr::AspectX() *
                             (format_4x3 ? (4.0f / 3.0f) / source_aspect : 1.0f);
    const float uv_scale_y = Ryty::Vr::AspectY();
    if (s.shot_pending) {
        LOG_WARNING(Render_Vulkan, "VR: eye draw samples color {}x{}; target {}x{}; scene depth {}",
                    source.width, source.height, panel_width, panel_height, bool(source.depth_view));
    }
    const float panel_aspect = static_cast<float>(panel_width) / static_cast<float>(panel_height);
    float view_width = static_cast<float>(panel_width);
    float view_height = static_cast<float>(panel_height);
    // The eye is nearly square and the game is 16:9. Fitting the whole picture inside the eye
    // (letterbox) left half of it empty and shrank everything, which is the "cinema screen" the
    // player then tried to zoom out of. Filling the eye instead draws the picture at the angle it
    // was rendered with and crops the sides that the eye cannot show anyway.
    static const bool fill_eye = Ryty::Vr::SettingInt("vr_fill", 1) != 0;
    const bool fill_width = Ryty::Vr::FillMode() == 1;
    // Only the cockpit fills the eye. Menus, results and photo mode are 2D screens whose sides
    // matter, so they keep the whole picture (letterboxed) as before.
    if (fill_eye && s.race_picture) {
        if (fill_width) {
            // The complete picture, width filled: the sides hold real image; the part of the eye
            // the picture's shape cannot cover is black above and below.
            view_height = view_width / picture_aspect;
        } else if (picture_aspect > panel_aspect) {
            view_width = view_height * picture_aspect;
        } else {
            view_height = view_width / picture_aspect;
        }
    } else {
        if (source_aspect > panel_aspect) {
            view_height = view_width / source_aspect;
        } else {
            view_width = view_height * source_aspect;
        }
    }
    // Rasterize the visible part before the eye image is filtered. Previously a large
    // layer FOV made the compositor magnify a small central fraction of the swapchain.
    // Reserve the selected margin beyond the optical tangents for late reprojection.
    static const bool layered_mono = Ryty::Vr::SettingInt("layered_mono", 1) != 0;
    static const bool projection_enabled = Ryty::Vr::SettingInt("stereo_mono", 0) != 0 ||
                                           Ryty::Vr::SettingInt("stereo_afr", 1) != 0;
    const float requested_fov = Ryty::Vr::FovScale();
    const bool concentrate = s.race_picture && projection_enabled && layered_mono && s.runtime_fov_valid;
    const float margin_scale = 1.0f + Ryty::Vr::ReprojectionMarginPct() / 100.0f;
    const float raster_scale = concentrate ? std::max(1.0f, requested_fov / margin_scale) : 1.0f;
    s.submitted_fov_scale = requested_fov / raster_scale;
    view_width *= raster_scale;
    view_height *= raster_scale;
    const float frame_x = Ryty::Vr::FrameOffsetX() * static_cast<float>(panel_width) * raster_scale;
    const float frame_y = Ryty::Vr::FrameOffsetY() * static_cast<float>(panel_height) * raster_scale;
    static float last_reported_scale = 0.0f;
    if (s.race_picture && last_reported_scale != raster_scale) {
        LOG_WARNING(Render_Vulkan, "VR: cockpit raster scale {}, layer tangent scale {}, source {}x{}, eye {}x{}",
                    raster_scale, s.submitted_fov_scale, source.width, source.height, panel_width, panel_height);
        last_reported_scale = raster_scale;
    }
    const vk::Viewport viewport{
        .x = (static_cast<float>(panel_width) - view_width) * 0.5f + frame_x,
        .y = (static_cast<float>(panel_height) - view_height) * 0.5f + frame_y,
        .width = view_width,
        .height = view_height,
        .minDepth = 0.0f,
        .maxDepth = 1.0f,
    };
    const vk::Rect2D scissor{
        .offset = {0, 0},
        .extent = {panel_width, panel_height},
    };

    const vk::ClearValue clear{
        .color = vk::ClearColorValue{.float32 = std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}}};
    cmd.beginRenderPass(
        vk::RenderPassBeginInfo{
            .renderPass = s.render_pass,
            .framebuffer = s.staging_framebuffer[eye],
            .renderArea = {{0, 0}, {panel_width, panel_height}},
            .clearValueCount = 1,
            .pClearValues = &clear,
        },
        vk::SubpassContents::eInline);
    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, s.pipeline);
    const std::array<float, 8> colour{
        std::clamp(Ryty::Vr::Sharpness(), 0.0f, 1.5f),
        std::clamp(Ryty::Vr::Brightness(), 0.2f, 2.5f),
        std::clamp(Ryty::Vr::Contrast(), 0.2f, 2.5f),
        std::clamp(Ryty::Vr::Saturation(), 0.0f, 2.5f),
        Ryty::Vr::SrgbEye() ? 1.0f : 0.0f, uv_scale_x, uv_scale_y, source.hdr ? 1.0f : 0.0f,
    };
    cmd.pushConstants(s.pipeline_layout, vk::ShaderStageFlagBits::eFragment, 0, sizeof(colour),
                      colour.data());
    cmd.setViewport(0, viewport);
    cmd.setScissor(0, scissor);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, s.pipeline_layout, 0, s.descriptor_sets[image_index],
                           {});
    cmd.draw(3, 1, 0, 0);
    cmd.endRenderPass();

    // One layer per eye. Interim (until the second eye is rendered): both layers get the picture
    // drawn this frame, so the headset shows a full-rate mono image instead of the half-rate AFR.
    // Depth stereo: both layers are real eyes, built from this frame's picture and depth with the
    // camera at the centre. The camera hook no longer alternates between the eyes, so the two
    // layers are the same instant, half an interpupillary distance to each side.

    const float depth_mode = Ryty::Vr::StereoDepth();
    const bool depth_debug = depth_mode > 2.5f; // show the depth instead of the second eye
    const bool depth_stereo = s.warp_ready && source.depth_view != nullptr &&
                              (depth_mode > 0.5f);
    s.depth_eyes = depth_stereo;
    static bool told_depth_stereo = false;
    if (depth_stereo != told_depth_stereo) {
        told_depth_stereo = depth_stereo;
        LOG_WARNING(Render_Vulkan, "VR: depth stereo {}", depth_stereo
                        ? "on (two real eyes this frame)"
                        : "off (no scene depth from the renderer)");
    }
    if (depth_stereo) {
        const vk::DescriptorImageInfo frame_info{
            .sampler = s.sampler,
            .imageView = source.view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        const vk::DescriptorImageInfo depth_info{
            .sampler = s.depth_sampler,
            .imageView = source.depth_view,
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        const vk::WriteDescriptorSet writes[2]{
            {.dstSet = s.warp_sets[image_index],
             .dstBinding = 0,
             .descriptorCount = 1,
             .descriptorType = vk::DescriptorType::eCombinedImageSampler,
             .pImageInfo = &frame_info},
            {.dstSet = s.warp_sets[image_index],
             .dstBinding = 1,
             .descriptorCount = 1,
             .descriptorType = vk::DescriptorType::eCombinedImageSampler,
             .pImageInfo = &depth_info},
        };
        s.device.updateDescriptorSets(writes, {});

        // A point at `distance` moves along its row by -b * x_scale / distance in NDC; reversed
        // depth gives 1 / distance = (depth + z22) / near, so the shift in uv is that halved.
        const float tan_half_v =
            std::tan(s.runtime_vfov * 0.5f * 3.14159265358979f / 180.0f);
        const float x_scale = 1.0f / std::max(0.05f, picture_aspect * tan_half_v);
        const float near_plane = std::max(0.02f, Ryty::Vr::DepthNear());
        const float ipd = Ryty::Vr::IpdMm() / 1000.0f;
        const float swap_eyes = Ryty::Vr::SettingFloat("depth_eye_swap", 1.0f);
        const float reversed = Ryty::Vr::DepthReversed();

        for (int e = 0; e < 2; ++e) {
            const float side = (e == 0 ? -0.5f : 0.5f) * ipd * swap_eyes;
            if (e == 0) {
                static auto last_warp_log = std::chrono::steady_clock::now();
                const auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_warp_log)
                        .count() >= 2000) {
                    last_warp_log = now;
                    LOG_WARNING(Render_Vulkan,
                                "VR warp: k {} near {} x_scale {} ipd {} vfov {} aspect {} "
                                "reversed {} mode {}",
                                -0.5f * x_scale * side / near_plane, near_plane, x_scale, ipd,
                                s.runtime_vfov, picture_aspect, reversed, depth_mode);
                }
            }
            struct WarpPush {
                float viewport[4];
                float params[4];
                float extra[4];
                float flags[4];
            } push{
                {viewport.x, viewport.y, viewport.width, viewport.height},
                {-0.5f * x_scale * side / near_plane, 0.0f, reversed, colour[0]},
                {depth_debug ? 1.0f : 0.0f, colour[1], colour[2], colour[3]},
                {colour[4], uv_scale_x, uv_scale_y, colour[7]},
            };
            const vk::ClearValue clear{
                .color = vk::ClearColorValue{.float32 = std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}}};
            cmd.beginRenderPass(
                vk::RenderPassBeginInfo{
                    .renderPass = s.render_pass,
                    .framebuffer = s.warp_framebuffer[e],
                    .renderArea = {{0, 0}, {panel_width, panel_height}},
                    .clearValueCount = 1,
                    .pClearValues = &clear,
                },
                vk::SubpassContents::eInline);
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, s.warp_pipeline);
            cmd.setViewport(0, viewport);
            cmd.setScissor(0, scissor);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, s.warp_pipeline_layout, 0,
                                   s.warp_sets[image_index], {});
            cmd.pushConstants(s.warp_pipeline_layout, vk::ShaderStageFlagBits::eFragment, 0,
                              sizeof(push), &push);
            cmd.draw(3, 1, 0, 0);
            cmd.endRenderPass();
        }
    }

    // Remember where the head was when this eye's picture was drawn.
    const Vulkan::Vr::Pose pose = CurrentPose();
    if (pose.valid) {
        s.eye_pose[eye] = XrPosef{{pose.orientation[0], pose.orientation[1], pose.orientation[2],
                                   pose.orientation[3]},
                                  {pose.position[0], pose.position[1], pose.position[2]}};
        s.eye_valid[eye] = true;
        if (layered_mono) {
            // Both layers carry this same picture, so both eyes must be stated at this same pose.
            s.eye_pose[1 - eye] = s.eye_pose[eye];
            s.eye_valid[0] = s.eye_valid[1] = true;
        }
    }

    const vk::ImageSubresourceRange range{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
    const vk::ImageSubresourceRange range_both{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = 2, // both eye layers
    };
    const vk::ImageMemoryBarrier to_transfer{
        .srcAccessMask = {},
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = s.images[image_index].image,
        .subresourceRange = range_both,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTopOfPipe,
                        vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, to_transfer);
    const int aa_mode = Ryty::Vr::AaMode();
    if (aa_mode > 0 && s.aa_pipeline) {
        // Post-AA: sample the finished eye picture and write the smoothed copy. The game's TAA
        // only smooths what it draws; the VR magnification makes the edges hard again.
        for (int e = 0; e < 2; ++e) {
            const vk::Image source = depth_stereo ? s.warp[e] : s.staging[layered_mono ? eye : e];
            const vk::ImageView source_view =
                depth_stereo ? s.warp_view[e] : s.staging_view[layered_mono ? eye : e];
            const vk::ImageMemoryBarrier to_read{
                .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
                .dstAccessMask = vk::AccessFlagBits::eShaderRead,
                .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
                .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                .image = source,
                .subresourceRange = range,
            };
            cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                                vk::PipelineStageFlagBits::eFragmentShader, {}, {}, {}, to_read);
            const vk::DescriptorImageInfo source_info{
                .sampler = s.sampler,
                .imageView = source_view,
                .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            };
            s.device.updateDescriptorSets(
                vk::WriteDescriptorSet{
                    .dstSet = s.aa_sets[e],
                    .dstBinding = 0,
                    .descriptorCount = 1,
                    .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                    .pImageInfo = &source_info,
                },
                {});
            const vk::ClearValue aa_clear{
                .color = vk::ClearColorValue{.float32 = std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}}};
            cmd.beginRenderPass(
                vk::RenderPassBeginInfo{
                    .renderPass = s.render_pass,
                    .framebuffer = s.aa_framebuffer[e],
                    .renderArea = {{0, 0}, {panel_width, panel_height}},
                    .clearValueCount = 1,
                    .pClearValues = &aa_clear,
                },
                vk::SubpassContents::eInline);
            cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, s.aa_pipeline);
            cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(panel_width),
                                            static_cast<float>(panel_height), 0.0f, 1.0f});
            cmd.setScissor(0, vk::Rect2D{{0, 0}, {panel_width, panel_height}});
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, s.pipeline_layout, 0,
                                   s.aa_sets[e], {});
            const std::array<float, 8> aa_push{0.0f, 0.0f, 0.0f, 0.0f,
                                               static_cast<float>(aa_mode),
                                               Ryty::Vr::AaStrength() / 100.0f, 0.0f, 0.0f};
            cmd.pushConstants(s.pipeline_layout, vk::ShaderStageFlagBits::eFragment, 0,
                              sizeof(aa_push), aa_push.data());
            cmd.draw(3, 1, 0, 0);
            cmd.endRenderPass();
        }
    }
    for (int e = 0; e < 2; ++e) {
        // Depth stereo: each eye's own picture. Otherwise the same picture in both layers (mono),
        // or each eye's last one (alternate-frame stereo).
        const vk::Image picture = aa_mode > 0
                                      ? s.aa[e]
                                      : (depth_stereo ? s.warp[e] : s.staging[layered_mono ? eye : e]);
        s.submitted_eyes[e] = picture;
        const vk::ImageMemoryBarrier picture_ready{
            .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
            .dstAccessMask = vk::AccessFlagBits::eTransferRead,
            .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
            .newLayout = vk::ImageLayout::eTransferSrcOptimal,
            .image = picture,
            .subresourceRange = range,
        };
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                            vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, picture_ready);
        vk::ImageCopy copy{};
        copy.srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1};
        copy.dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, static_cast<uint32_t>(e), 1};
        copy.extent = {panel_width, panel_height, 1};
        cmd.copyImage(picture, vk::ImageLayout::eTransferSrcOptimal,
                      s.images[image_index].image, vk::ImageLayout::eTransferDstOptimal, {copy});
    }
    const vk::ImageMemoryBarrier to_color{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eColorAttachmentRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = s.images[image_index].image,
        .subresourceRange = range_both,
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                        vk::PipelineStageFlagBits::eColorAttachmentOutput, {}, {}, {}, to_color);

    s.layer_ready = true;
    // The eye alternation lives in the camera hook (it knows when the game drew a frame); doing it
    // here, at the headset's rate, put the two eyes out of step when the rates differ.
}

// Writes what the headset is getting (one eye) to vr_eye.png next to the game, so the picture can
// be looked at instead of described. Only on request: it waits for the GPU.
void WriteShot(State& s) {
    if (!s.shot_pending) {
        return;
    }
    s.shot_pending = false;
    if (!s.submitted_eyes[0] || !s.submitted_eyes[1] || !s.panel_width || !s.height) {
        return;
    }
    // One eye per request, alternating: each shot reads back about 3.6 MB instead of 57 MB and
    // takes a couple of milliseconds, so it can run every second while the player watches.
    const int eye = s.shot_eye;
    s.shot_eye ^= 1;
    const std::uint32_t width = std::max(1u, s.panel_width / 2u);
    const std::uint32_t height = std::max(1u, s.height / 2u);
    const vk::DeviceSize size = vk::DeviceSize(width) * height * 4;
    const vk::PhysicalDeviceMemoryProperties memory = s.physical_device.getMemoryProperties();
    const vk::MemoryPropertyFlags wanted = vk::MemoryPropertyFlagBits::eHostVisible |
                                           vk::MemoryPropertyFlagBits::eHostCoherent;
    if (!s.shot_small[eye]) {
        s.shot_small[eye] = Check<"create the VR shot image">(s.device.createImage(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = s.format,
            .extent = {width, height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst,
        }));
        const vk::MemoryRequirements image_requirements =
            s.device.getImageMemoryRequirements(s.shot_small[eye]);
        std::uint32_t image_type = ~0u;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if ((image_requirements.memoryTypeBits & (1u << i)) != 0 &&
                (memory.memoryTypes[i].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal) !=
                    vk::MemoryPropertyFlags{}) {
                image_type = i;
                break;
            }
        }
        if (image_type == ~0u) {
            return;
        }
        s.shot_small_memory[eye] = Check<"allocate the VR shot image memory">(
            s.device.allocateMemory(vk::MemoryAllocateInfo{
                .allocationSize = image_requirements.size, .memoryTypeIndex = image_type}));
        Check<"bind the VR shot image memory">(
            s.device.bindImageMemory(s.shot_small[eye], s.shot_small_memory[eye], 0));
        s.shot_small_view[eye] = Check<"create the VR shot view">(s.device.createImageView(
            vk::ImageViewCreateInfo{
                .image = s.shot_small[eye],
                .viewType = vk::ImageViewType::e2D,
                .format = s.format,
                .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
            }));

        s.shot_buffer[eye] = Check<"create the VR shot buffer">(s.device.createBuffer(vk::BufferCreateInfo{
            .size = size,
            .usage = vk::BufferUsageFlagBits::eTransferDst,
        }));
        const vk::MemoryRequirements requirements =
            s.device.getBufferMemoryRequirements(s.shot_buffer[eye]);
        std::uint32_t type = ~0u;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if ((requirements.memoryTypeBits & (1u << i)) != 0 &&
                (memory.memoryTypes[i].propertyFlags & wanted) == wanted) {
                type = i;
                break;
            }
        }
        if (type == ~0u) {
            LOG_ERROR(Render_Vulkan, "VR: no host-visible memory for the shot");
            return;
        }
        s.shot_memory[eye] = Check<"allocate the VR shot memory">(s.device.allocateMemory(
            vk::MemoryAllocateInfo{.allocationSize = requirements.size, .memoryTypeIndex = type}));
        Check<"bind the VR shot memory">(
            s.device.bindBufferMemory(s.shot_buffer[eye], s.shot_memory[eye], 0));
    }

    s.device.resetFences(1, &s.fence);
    Check<"reset the VR command buffer">(s.command_buffer.reset({}));
    Check<"begin the VR command buffer">(s.command_buffer.begin(vk::CommandBufferBeginInfo{
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit}));
    const vk::ImageMemoryBarrier ready{
        .srcAccessMask = vk::AccessFlagBits::eTransferRead,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .image = s.submitted_eyes[eye],
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    const vk::ImageMemoryBarrier to_dst{
        .srcAccessMask = vk::AccessFlagBits::eTransferRead,
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .image = s.shot_small[eye],
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    s.command_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                     vk::PipelineStageFlagBits::eTransfer, {}, {}, {},
                                     {ready, to_dst});
    const vk::ImageBlit blit{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .srcOffsets = std::array<vk::Offset3D, 2>{vk::Offset3D{0, 0, 0},
                       vk::Offset3D{static_cast<int32_t>(s.panel_width),
                                    static_cast<int32_t>(s.height), 1}},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstOffsets = std::array<vk::Offset3D, 2>{vk::Offset3D{0, 0, 0},
                       vk::Offset3D{static_cast<int32_t>(width),
                                    static_cast<int32_t>(height), 1}},
    };
    s.command_buffer.blitImage(s.submitted_eyes[eye], vk::ImageLayout::eTransferSrcOptimal,
                               s.shot_small[eye], vk::ImageLayout::eTransferDstOptimal, {blit},
                               vk::Filter::eLinear);
    const vk::ImageMemoryBarrier to_src{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .image = s.shot_small[eye],
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    s.command_buffer.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                     vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, to_src);
    const vk::BufferImageCopy region{
        .imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .imageExtent = {width, height, 1},
    };
    s.command_buffer.copyImageToBuffer(s.shot_small[eye], vk::ImageLayout::eTransferSrcOptimal,
                                       s.shot_buffer[eye], {region});
    Check<"end the VR command buffer">(s.command_buffer.end());
    const vk::SubmitInfo submit{
        .commandBufferCount = 1,
        .pCommandBuffers = &s.command_buffer,
    };
    {
        std::lock_guard queue_lock{Scheduler::submit_mutex};
        s.queue.submit({submit}, s.fence);
    }
    if (s.device.waitForFences(s.fence, true, 2'000'000'000) != vk::Result::eSuccess) {
        return;
    }
    const auto* source = static_cast<const std::uint8_t*>(
        Check<"map the VR shot memory">(s.device.mapMemory(s.shot_memory[eye], 0, size)));
    if (source == nullptr) {
        return;
    }
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size));
    const bool bgra = s.format == vk::Format::eB8G8R8A8Unorm || s.format == vk::Format::eB8G8R8A8Srgb;
    for (std::size_t i = 0; i < std::size_t(size); i += 4) {
        pixels[i + 0] = bgra ? source[i + 2] : source[i + 0];
        pixels[i + 1] = source[i + 1];
        pixels[i + 2] = bgra ? source[i + 0] : source[i + 2];
        pixels[i + 3] = 255;
    }
    s.device.unmapMemory(s.shot_memory[eye]);
    char module[MAX_PATH]{};
    std::string path = eye == 0 ? "vr_eye0.png" : "vr_eye1.png";
    if (GetModuleFileNameA(nullptr, module, MAX_PATH) != 0) {
        std::string base = module;
        const auto slash = base.find_last_of("\\/");
        path = (slash == std::string::npos ? std::string{} : base.substr(0, slash + 1)) +
               (eye == 0 ? "vr_eye0.png" : "vr_eye1.png");
    }
    stbi_write_png(path.c_str(), int(width), int(height), 4, pixels.data(), int(width) * 4);
}

void EndFrame() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (!s.frame_begun) {
        return;
    }
    {
        std::lock_guard queue_lock{Scheduler::submit_mutex};
        if (s.image_acquired) {
            s.api.ReleaseSwapchainImage(s.swapchain, nullptr);
            s.image_acquired = false;
        }
        XrFrameEndInfo end_info{XR_TYPE_FRAME_END_INFO};
        end_info.displayTime = s.display_time;
        end_info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;

        const XrCompositionLayerBaseHeader* layers[1]{};
        XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerProjectionView views[2]{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                  {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};

        if (s.layer_ready) {
            const bool mono = Ryty::Vr::SettingInt("stereo_mono", 0) != 0;
            const bool afr = Ryty::Vr::SettingInt("stereo_afr", 1) != 0;
            if (s.race_picture && (mono || afr) && (s.eye_valid[0] || s.eye_valid[1])) {
            s.was_in_race = true;
                const float fov_deg = Ryty::Vr::LastFov();
                const float tan_y = std::tan(fov_deg * 0.5f * 3.14159265358979f / 180.0f);
                const float tan_x =
                    tan_y * (static_cast<float>(s.panel_width) / static_cast<float>(s.height));
                const float ipd = EnvFloat("RYGT_VR_IPD", Ryty::Vr::IpdMm() / 1000.0f);
                for (int e = 0; e < 2; ++e) {
                    // Both eyes are stated at the SAME pose (the latest drawn one): per-eye poses
                    // from different frames made the runtime reproject each eye from a different
                    // time, which is the picture that "fights" and settles crooked.
                    const int from = 0;
                    // The pose the picture was drawn with (the camera hook stored it per eye);
                    // falls back to the pose at present time when it is not available yet.
                    static const bool frame_pose = Ryty::Vr::SettingInt("frame_pose", 1) != 0;
                    XrPosef head{};
                    float drawn_q[4], drawn_p[3];
                    if (frame_pose && Ryty::Vr::GetFramePose(from, drawn_q, drawn_p)) {
                        head.orientation = {drawn_q[0], drawn_q[1], drawn_q[2], drawn_q[3]};
                        head.position = {drawn_p[0], drawn_p[1], drawn_p[2]};
                    } else {
                        head = s.eye_pose[from];
                    }
#ifdef _WIN32
                    static const bool trace_position = Ryty::Vr::SettingInt("trace_head_position", 0) != 0;
                    if (trace_position && e == 0) {
                        static ULONGLONG last_sample = 0;
                        const auto now = GetTickCount64();
                        if (now - last_sample >= 200) {
                            last_sample = now;
                            std::fprintf(stderr, "[vr-position] t=%llu layer head_m=%.4f,%.4f,%.4f "
                                         "head_q=%.4f,%.4f,%.4f,%.4f\n", now,
                                         head.position.x, head.position.y, head.position.z,
                                         head.orientation.x, head.orientation.y,
                                         head.orientation.z, head.orientation.w);
                        }
                    }
#endif
                    // The camera hook works in the recentred frame; the layer must state its pose in
                    // the runtime's own space. Composing the recenter back is what puts the picture
                    // where the game's forward really is (without it, recentring while looking
                    // sideways made the frame jump instead of the cockpit).
                    {
                        std::lock_guard pose_lock{s.pose_mutex};
                        const float rq[4] = {s.recenter_q.x, s.recenter_q.y, s.recenter_q.z,
                                             s.recenter_q.w};
                        const float rp[3] = {s.recenter_p.x, s.recenter_p.y, s.recenter_p.z};
                        const float hq[4] = {head.orientation.x, head.orientation.y,
                                             head.orientation.z, head.orientation.w};
                        const float hp[3] = {head.position.x, head.position.y, head.position.z};
                        float composed[4];
                        QuatMul(rq, hq, composed);
                        float turned[3];
                        QuatRotate(rq, hp, turned);
                        head.orientation = {composed[0], composed[1], composed[2], composed[3]};
                        head.position = {rp[0] + turned[0], rp[1] + turned[1], rp[2] + turned[2]};
                    }
                    // Each eye sits half an IPD to its side, at the pose its picture was drawn
                    // with (the camera was moved the other way by ApplyHeadPose).
                    static const bool layered_mono_layer =
                        Ryty::Vr::SettingInt("layered_mono", 1) != 0;
                    // An identical picture in both eyes must be stated at the same place, or the
                    // runtime shifts it per eye and the two images never line up.
                    const bool eyes_at_head = Ryty::Vr::StereoDepth() > 1.5f;
                    const float ipd_half = (mono || (layered_mono_layer && !s.depth_eyes) ||
                                            eyes_at_head)
                                               ? 0.0f
                                               : (e == 0 ? -ipd * 0.5f : ipd * 0.5f) *
                                                     Ryty::Vr::StereoScale();
                    float q[4] = {head.orientation.x, head.orientation.y, head.orientation.z,
                                  head.orientation.w};
                    const float side_local[3] = {ipd_half, 0.0f, 0.0f};
                    float side[3];
                    QuatRotate(q, side_local, side);
                    views[e].pose.orientation = head.orientation;
                    views[e].pose.position = {head.position.x + side[0], head.position.y + side[1],
                                              head.position.z + side[2]};
                    // Exactly the angles the picture was drawn with: the headset's vertical
                    // field of view and the panel's own shape.
                    // The layer's angles must be the OPTICS' own angles (the runtime's per-eye
                    // field of view), not the panel's pixel shape: a panel-shaped field of view is
                    // narrower than the lens, and the runtime then leaves black around it.
                    const float optic_tan_y = s.runtime_fov_valid
                                                  ? std::tan(s.symmetric_fov.angleUp)
                                                  : std::tan(s.runtime_vfov * 0.5f * 3.14159265358979f / 180.0f);
                    const float optic_tan_x = s.runtime_fov_valid
                                                  ? std::tan(s.symmetric_fov.angleRight)
                                                  : optic_tan_y * (static_cast<float>(s.panel_width) /
                                                                   static_cast<float>(s.height));
                    const float zoomed_tan_y = optic_tan_y * s.submitted_fov_scale;
                    const float layer_tan_x = optic_tan_x * s.submitted_fov_scale;
                    views[e].fov = XrFovf{-std::atan(layer_tan_x), std::atan(layer_tan_x),
                                          std::atan(zoomed_tan_y), -std::atan(zoomed_tan_y)};
                    views[e].subImage.swapchain = s.swapchain;
                    views[e].subImage.imageRect.offset = {0, 0};
                    views[e].subImage.imageRect.extent = {static_cast<int32_t>(s.panel_width),
                                                          static_cast<int32_t>(s.height)};
                    views[e].subImage.imageArrayIndex = static_cast<uint32_t>(e);
                }
                projection.space = s.local_space;
                projection.viewCount = 2;
                projection.views = views;
                layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
            } else {
                // Leaving the race: bring the still screen to where the player is looking now, so
                // it appears at the right size instead of where the last recenter happened to be.
                if (s.was_in_race) {
                    s.was_in_race = false;
                    s.recenter_requested.store(true);
                }
                // Outside the car: a still screen, left half of the image, 16:9.
                const float width = EnvFloat("RYGT_VR_WIDTH", Ryty::Vr::WidthCm() / 100.0f);
                const float distance = EnvFloat("RYGT_VR_DISTANCE", Ryty::Vr::DistanceCm() / 100.0f);
                quad.space = s.local_space;
                quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                quad.subImage.swapchain = s.swapchain;
                quad.subImage.imageRect.offset = {0, 0};
                quad.subImage.imageRect.extent = {static_cast<int32_t>(s.panel_width),
                                                  static_cast<int32_t>(s.height)};
                // Same as when the game opens: the screen sits at `distance` in front of the point
                // the recenter was taken from. The automatic recenter on leaving the race makes
                // that point the player's own position, so it comes back at the size it started.
                XrQuaternionf facing{};
                XrVector3f base{};
                {
                    std::lock_guard pose_lock{s.pose_mutex};
                    facing = s.recenter_q;
                    base = s.recenter_p;
                }
                const float facing_q[4] = {facing.x, facing.y, facing.z, facing.w};
                const float local[3] = {0.0f, 0.0f, -distance};
                float world[3];
                QuatRotate(facing_q, local, world);
                quad.pose.orientation = facing;
                quad.pose.position = {base.x + world[0], base.y + world[1], base.z + world[2]};
                quad.size = {width, width * static_cast<float>(s.height) /
                                         static_cast<float>(s.panel_width)};
                layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
            }
            end_info.layerCount = 1;
            end_info.layers = layers;
        }
        if (!CheckXr("xrEndFrame", s.api.EndFrame(s.session, &end_info))) {
            s.active = false;
        }
    }
    s.frame_begun = false;
    s.layer_ready = false;
    ++s.submit_count;
    WriteShot(s);
    {
        static auto fps_last = std::chrono::steady_clock::now();
        static unsigned fps_frames = 0;
        ++fps_frames;
        const auto now = std::chrono::steady_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - fps_last).count();
        if (ms >= 5000) {
            const double fps = double(fps_frames) * 1000.0 / double(ms);
            LOG_WARNING(Render_Vulkan, "VR: submitted {:.1f} frames/s ({} in {} ms, game window {})",
                        fps, fps_frames, ms,
                        GameWindowInFront() ? "in front" : "NOT in front");
            fps_last = now;
            fps_frames = 0;
        }
    }
}

} // namespace Vulkan::Vr
