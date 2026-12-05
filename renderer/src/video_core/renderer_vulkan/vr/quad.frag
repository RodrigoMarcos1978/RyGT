#version 450
#extension GL_GOOGLE_include_directive : require
#include "vr_colour.glsl"
// Copies the composed game frame into the eye picture. The game's 1080p is stretched to the eye, so
// the upscale is Catmull-Rom (bicubic): it keeps the edges without the stair-steps a bilinear
// stretch plus sharpening leaves behind. The colour controls take out the grey veil a linear/HDR
// picture leaves when it reaches an SDR eye.
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 oColor;
layout(set = 0, binding = 0) uniform sampler2D uGameFrame;

layout(push_constant) uniform Push {
    vec4 colour; // x: sharpness, y: brightness, z: contrast, w: saturation
    vec4 extra;  // x: 1 = encode to sRGB; y, z: picture scale on x and y
} push;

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
    vec2 uv = (vUv - 0.5) * vec2(push.extra.y, push.extra.z) + 0.5;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) {
        oColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 c = Upscale(uGameFrame, uv, push.colour.x);
    oColor = vec4(EyeColour(c, push.extra.w > 0.5, push.extra.x > 0.5,
                            push.colour.y, push.colour.z, push.colour.w), 1.0);
}
