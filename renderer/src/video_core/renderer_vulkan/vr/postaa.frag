#version 450
// Post-AA for the finished eye picture. The depth warp (or the mono/2D copy) has already written the
// eye image; this pass smooths its edges before it is copied into the runtime's image. The game's
// own TAA smooths what it draws, but the VR magnification makes the edges hard again. FXAA is the
// cheap one-pass filter; the SMAA option here is a stronger edge-directed blur (no LUT textures).
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 oColor;
layout(set = 0, binding = 0) uniform sampler2D uImage;
layout(push_constant) uniform Push {
    vec4 colour;
    vec4 extra; // x: 0 none, 1 FXAA, 2 SMAA-like
} push;

float Luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec2 Texel() { return 1.0 / vec2(textureSize(uImage, 0)); }

vec3 Fxaa(vec2 uv) {
    const vec2 t = Texel();
    const vec3 m = texture(uImage, uv).rgb;
    const vec3 nw = texture(uImage, uv + vec2(-1.0, -1.0) * t).rgb;
    const vec3 ne = texture(uImage, uv + vec2(1.0, -1.0) * t).rgb;
    const vec3 sw = texture(uImage, uv + vec2(-1.0, 1.0) * t).rgb;
    const vec3 se = texture(uImage, uv + vec2(1.0, 1.0) * t).rgb;
    const float lm = Luma(m);
    const float lnw = Luma(nw), lne = Luma(ne), lsw = Luma(sw), lse = Luma(se);
    const float lo = min(lm, min(min(lnw, lne), min(lsw, lse)));
    const float hi = max(lm, max(max(lnw, lne), max(lsw, lse)));
    if (hi - lo < max(0.0312, hi * 0.125)) return m;
    vec2 dir = vec2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));
    const float reduce = max((lnw + lne + lsw + lse) * 0.25 * 0.03125, 1.0 / 128.0);
    const float rcp_min = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcp_min, vec2(-8.0), vec2(8.0)) * t;
    const vec3 a = 0.5 * (texture(uImage, uv + dir * (1.0 / 3.0 - 0.5)).rgb +
                          texture(uImage, uv + dir * (2.0 / 3.0 - 0.5)).rgb);
    const vec3 b = a * 0.5 + 0.25 * (texture(uImage, uv + dir * -0.5).rgb +
                                     texture(uImage, uv + dir * 0.5).rgb);
    const float lb = Luma(b);
    return (lb < lo || lb > hi) ? a : b;
}

vec3 SmaaLike(vec2 uv) {
    const vec2 t = Texel();
    const vec3 m = texture(uImage, uv).rgb;
    const vec3 n = texture(uImage, uv + vec2(0.0, -1.0) * t).rgb;
    const vec3 s = texture(uImage, uv + vec2(0.0, 1.0) * t).rgb;
    const vec3 e = texture(uImage, uv + vec2(1.0, 0.0) * t).rgb;
    const vec3 w = texture(uImage, uv + vec2(-1.0, 0.0) * t).rgb;
    const float lm = Luma(m), ln = Luma(n), ls = Luma(s), le = Luma(e), lw = Luma(w);
    const float lo = min(lm, min(min(ln, ls), min(le, lw)));
    const float hi = max(lm, max(max(ln, ls), max(le, lw)));
    if (hi - lo < 0.08) return m;
    const vec3 vertical = (n + s) * 0.5;
    const vec3 horizontal = (e + w) * 0.5;
    const vec3 soft = abs(ln - ls) < abs(le - lw) ? vertical : horizontal;
    return mix(m, soft, 0.5);
}

void main() {
    const int mode = int(push.extra.x + 0.5);
    const float strength = clamp(push.extra.y, 0.0, 2.0);
    const vec3 base = texture(uImage, vUv).rgb;
    vec3 filtered = base;
    if (mode == 1) filtered = Fxaa(vUv);
    else if (mode == 2) filtered = SmaaLike(vUv);
    oColor = vec4(mix(base, filtered, strength), 1.0);
}
