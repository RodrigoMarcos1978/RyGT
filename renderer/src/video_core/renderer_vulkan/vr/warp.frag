#version 450
#extension GL_GOOGLE_include_directive : require
#include "vr_colour.glsl"
// The other eye from this frame's picture and depth (when the renderer gives one). The picture is
// stretched to the eye with Catmull-Rom (bicubic); the colour controls take out a grey veil.
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 oColor;
layout(set = 0, binding = 0) uniform sampler2D uGameFrame;
layout(set = 0, binding = 1) uniform sampler2D uDepth;

layout(push_constant) uniform Push {
    vec4 viewport; // x, y, width, height of the picture inside the target
    vec4 params;   // k, z22, reversed (1/0), sharpness
    vec4 extra;    // x: 1 = show the depth, y: brightness, z: contrast, w: saturation
    vec4 flags;    // x: 1 = encode to sRGB; y, z: picture scale on x and y
} push;

float Units(float d) {
    return push.params.z > 0.5 ? d + push.params.y : 1.0 - (d + push.params.y);
}

float Kernel(float x) {
    x = abs(x);
    if (x < 1.0) return (1.5 * x - 2.5) * x * x + 1.0;
    if (x < 2.0) return ((-0.5 * x + 2.5) * x - 4.0) * x + 2.0;
    return 0.0;
}

vec3 Upscale(sampler2D source, vec2 uv, float sharpness) {
    const vec2 size = vec2(textureSize(source, 0));
    const vec2 pos = uv * size - 0.5;
    const vec2 base = floor(pos);
    const vec2 f = pos - base;
    vec3 sum = vec3(0.0);
    vec3 localMean = vec3(0.0);
    vec3 localMin = vec3(1.0), localMax = vec3(0.0);
    float weights = 0.0;
    for (int y = -1; y <= 2; ++y) {
        for (int x = -1; x <= 2; ++x) {
            const float w = Kernel(float(x) - f.x) * Kernel(float(y) - f.y);
            const vec2 t = (base + vec2(x, y) + 0.5) / size;
            vec3 colour = texture(source, clamp(t, vec2(0.0), vec2(1.0))).rgb;
            vec2 tent = max(vec2(0.0), vec2(2.0) - abs(vec2(x, y) - f));
            localMean += colour * (tent.x * tent.y / 16.0);
            localMin = min(localMin, colour);
            localMax = max(localMax, colour);
            sum += colour * w;
            weights += w;
        }
    }
    vec3 reconstructed = sum / max(weights, 1e-5);
    vec3 detail = clamp(reconstructed - localMean, vec3(-0.06), vec3(0.06));
    return clamp(reconstructed + sharpness * detail, localMin, localMax);
}

void main() {
    vec2 uv = (gl_FragCoord.xy - push.viewport.xy) / push.viewport.zw;
    uv = (uv - 0.5) * vec2(push.flags.y, push.flags.z) + 0.5;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) {
        oColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    if (push.extra.x > 0.5) {
        oColor = vec4(vec3(texture(uDepth, uv).r), 1.0);
        return;
    }
    // Each pixel moves by its own surface's distance: no window, so nothing bleeds from the
    // background over a silhouette (a fill window cannot know which side is the hole).
    const float shift = clamp(push.params.x * Units(texture(uDepth, uv).r), -0.02, 0.02);
    vec3 c = Upscale(uGameFrame, clamp(uv - vec2(shift, 0.0), vec2(0.0), vec2(1.0)), push.params.w);
    oColor = vec4(EyeColour(c, push.flags.w > 0.5, push.flags.x > 0.5,
                            push.extra.y, push.extra.z, push.extra.w), 1.0);
}
