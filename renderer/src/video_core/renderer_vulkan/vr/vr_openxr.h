// SPDX-FileCopyrightText: Copyright 2026 RyGT VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// OpenXR plumbing for the RyGT renderer (libSceVideoOut.prx).
//
// Stage 0 of the VR work: an OpenXR session on the renderer's own Vulkan device, the composed
// game frame shown on a quad layer in front of the player, and the headset pose published for the
// camera hooks. There is no stereo rendering yet; the projection layer and the per-eye cameras
// come next, once the session, presenting and pose plumbing are proven on a headset.

#pragma once

#include <cstdint>

#include <vulkan/vulkan.hpp>

namespace Vulkan {

class Instance;

namespace Vr {

/// True when the build was asked for VR (RYGT_VR=1). Checked once, at start-up.
bool Requested();

/// True while an OpenXR session is running and frames are being submitted.
bool Active();

/// Head pose relative to the recenter pose, in metres. Never blocks the caller.
struct Pose {
    float orientation[4]; // x, y, z, w
    float position[3];    // metres, +y up, -z forward
    bool valid;
};

Pose CurrentPose();

/// The composed game frame the presenter hands to the headset.
struct FrameSource {
    vk::Image image;
    vk::ImageView view;
    vk::Format format;
    std::uint32_t width;
    std::uint32_t height;
    bool hdr;
    // The scene's depth for this frame, when the renderer has one (it is what builds the other
    // eye). Null: the headset shows the same picture in both eyes.
    vk::ImageView depth_view{};
};

/// Remembers the renderer's Vulkan device. The OpenXR session itself is created from the present
/// thread on the first submitted frame (runtimes such as VDXR are happier when every OpenXR call
/// comes from one thread).
void Attach(Instance& instance);

/// Creates the OpenXR instance and the session on the renderer's Vulkan device. Called from the
/// present thread. Returns false (and logs why) when VR is unavailable.
bool Start(Instance& instance);

/// Ends the session and releases everything. Safe to call when Start() failed.
void Stop();

/// Pumps the session, waits for the headset's next frame, and shows `source` on the quad layer.
/// Called from the present thread, once per presented frame.
void SubmitFrame(const FrameSource& source, vk::CommandBuffer command_buffer);

/// Ends the XR frame opened by SubmitFrame: releases the image and submits the layer. Called after
/// the presenter submitted the command buffer that holds the copy.
void EndFrame();

/// Recenter: the current head position and direction become the seat. Called on car entry and by
/// the recenter key.
void RequestRecenter();

} // namespace Vr
} // namespace Vulkan
