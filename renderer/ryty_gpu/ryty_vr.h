// SPDX-FileCopyrightText: Copyright 2026 RyGT VR contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

namespace Ryty::Vr {

/// The scene depth of the frame the rasterizer is building: the largest single-sample depth target
/// bound so far, which is the scene's (shadow maps are square and smaller). The presenter turns it
/// into an image view for the VR module, which builds the second eye from it.
struct SceneDepth {
    unsigned id = 0;
    unsigned long long uid = 0;
    unsigned width = 0;
    unsigned height = 0;
    unsigned samples = 0;
    int format = 0;
    bool valid = false;
};

void NoteSceneDepth(unsigned id, unsigned long long uid, unsigned width, unsigned height,
                    unsigned samples, int format);
SceneDepth GetSceneDepth();

/// The scene's depth as a sampled view, noted by the renderer that drew the frame (the native
/// renderer, which GT Sport uses). It is only valid while the renderer keeps the image, so the
/// note expires: a stale view is never handed to the headset.
void NoteSceneDepthImage(unsigned long long image, unsigned width, unsigned height,
                         unsigned samples, int format);
struct SceneDepthView {
    unsigned long long image = 0;
    unsigned width = 0;
    unsigned height = 0;
    unsigned samples = 0;
    int format = 0;
    unsigned age_ms = 0;
    bool valid = false;
};
SceneDepthView GetSceneDepthImage();

/// True while a headset session is running.
bool Active();

/// The headset pose, relative to the recenter pose: orientation is x, y, z, w; position is metres.
struct HeadPose {
    std::array<float, 4> orientation{};
    std::array<float, 3> position{};
    bool valid = false;
};

HeadPose Head();

/// The current head position and direction become the seat.
void Recenter();

/// Moves the seat relative to the game's own eye point, in metres (left, up, forward).
void AdjustSeat(float left, float up, float forward);

/// The eye the next rendered frame is for (0 left, 1 right). Alternate-frame stereo draws one eye
/// per frame, so the camera and the picture must agree on which eye a frame belongs to.
void SetEye(int eye);
int Eye();

/// True while the driving cockpit camera is the one in use; the renderer shows a stereo
/// projection layer then and a still screen everywhere else.
void SetInRace(bool in_race);
bool InRace();

/// Vertical field of view of the last cockpit view the game built, degrees.
float LastFov();

/// vr.ini (written by the launcher's VR page, next to the game) and the environment, which wins.
int SettingInt(const char* key, int fallback);
float SettingFloat(const char* key, float fallback);

/// True when the VR page is set to Unlocked (fps_unlocked; default 0) and a headset session is
/// running. Kept for the hidden vblank experiment: raising the vblank speeds GT Sport's clock up.
bool FrameRateUnlocked();

/// The vblank rate used while FrameRateUnlocked() is true (fps_hz, hidden; 90 by default).
int FrameRateHz();

/// The flip/presentation cap while a headset session runs: 0 (no cap), 36 or 45 (fps_cap, the VR
/// page; 60 means no cap). The guest vblank stays at 60, so the race keeps real time; the cap only
/// paces the flips, for a 72 or 90 Hz headset showing each frame twice.
int FrameRateCap();

/// Interpupillary distance in millimetres (vr.ini, changed live with numpad -/+).
float IpdMm();
float PositionPct();
float ReprojectionMarginPct();
float DistanceCm();
float WidthCm();
float PitchOffsetDeg();
void AdjustIpd(float millimetres);

/// Puts the seat and the IPD back to the configured values and recentres (F7).
void ResetSeat();
/// F7: every view setting back to its tuned default (field of view, fill, proportions, colour,
/// parallax) on top of the seat and the interpupillary distance.
void ResetView();

/// Item 1 (pose of the frame): the pose each eye's cockpit picture was drawn with, stored by the
/// camera hook (base camera before the head, final camera after it) so the renderer states that
/// pose to the headset instead of the one at present time.
void SetFramePose(int eye, const float* base_q, const float* final_q, const float* position);
bool GetFramePose(int eye, float* orientation, float* position);

/// Diagnostic: the camera pose we last wrote for the cockpit.
void SetInjectedCamera(const float* orientation, const float* position);
bool LastInjectedCamera(float* orientation, float* position);

/// Live calibration: convergence (scales the eyes' separation) and zoom (scales the field of
/// view). 1.0 is the measured value; arrows in the game change them while driving.
float StereoScale();
void AdjustStereo(float delta);
float FovScale();
/// Sharper (1.5) or softer (0) after the game's picture is stretched to the eye.
float Sharpness();
void AdjustSharpness(float delta);

/// Colour of the eye picture: what takes out the grey veil a linear/HDR picture leaves on an SDR
/// eye. 1 is untouched.
float Brightness();
float Contrast();
float Saturation();
/// Encode the eye picture to sRGB (the eye's swapchain is not sRGB).
bool SrgbEye();

/// Reads the tuning window's file (vr_live.ini next to the game, or RYGT_VR_LIVE) when it changes,
/// so the second eye can be tuned while the game runs.
void PollLiveSettings();

/// A button of a connected joystick / wheel / button box recentres, when one is mapped in the
/// launcher's VR page (vr.ini: recenter_pad and recenter_button).
void PollRecenterButton();

/// Everything the player tunes inside the game (seat, field of view, fill, proportions, colour,
/// parallax) is written to vr_tuned.ini next to the game, and read back on the next start, so a
/// session's adjustment does not have to be repeated.
void SaveTuned();

/// The tuning window asks for a picture of what the headset is getting.
void RequestShot();
unsigned TakeShotRequest();

/// The second eye from the game's depth: how strong the sideways move is (the game's near plane,
/// metres) and which way the depth buffer counts. Adjustable while playing so it can be matched to
/// what the game actually drew.
float DepthNear();
void AdjustDepthNear(float delta);

/// How much wider (or narrower) the GAME's camera is drawn than the headset's own field of view.
/// The cockpit's size in VR is set by this, separately from the layer's field of view.
/// 0: the picture fills the eye's height (the sides are cropped). 1: it fills the width (the top
/// and bottom are cropped, so the sides are never empty).
/// How much of the picture the eye shows on each axis: below 1 magnifies that axis (the picture
/// reaches further out), above 1 shrinks it. The game's 16:9 and the eye's portrait shape do not
/// match, so this is how the bars are taken out.
float AspectX();
float AspectY();
void AdjustAspectX(float delta);
void AdjustAspectY(float delta);

/// Shifts the whole picture inside the eye, in fractions of the panel (0.01 = 1%).
float FrameOffsetX();
float FrameOffsetY();
void AdjustFrameOffsetX(float delta);
void AdjustFrameOffsetY(float delta);

int FillMode();
void ToggleFillMode();

/// The cockpit picture format: 0 = 16:9, 1 = 4:3 (a centre crop of the frame). F6 and the
/// launcher's VR page switch it; the complete picture is shown in the chosen format.
int AaMode();
float AaStrength();
int Format4x3();
void ToggleFormat4x3();

float GameFovScale();
void AdjustGameFov(float delta);
float DepthReversed();
void ToggleDepthReversed();
float StereoDepth();
void ToggleStereoDepth();
void AdjustFov(float delta);

/// The vertical field of view (degrees) the headset's optics cover. The cockpit camera is drawn
/// with it so the picture and the projection layer state the same angles (AFR stereo needs it).
void SetRuntimeFov(float vertical_degrees);

/// Writes vr-detected.ini next to vr.ini with the headset the runtime reported and its recommended
/// per-eye resolution, so the launcher's VR page can show it.
void WriteDetectedHeadset(const char* name, unsigned width, unsigned height,
                          const char* gpu, unsigned vram_mb, int recommended_res);

/// Puts the headset's rotation (and, within limits, its translation) into the game's camera pose:
/// view[0..2] is the position, view[4..7] the orientation quaternion, view[22] the field of view.
/// `enabled` is false outside a race's cockpit camera, where the game uses the same view array for
/// other purposes. Does nothing when VR is off, the pose is not tracked, or the values are not sane.
void ApplyHeadPose(float* view, bool enabled);

} // namespace Ryty::Vr
