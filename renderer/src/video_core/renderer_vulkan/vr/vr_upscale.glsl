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
            vec3 color = texture(source, clamp(t, vec2(0.0), vec2(1.0))).rgb;
            vec2 tent = max(vec2(0.0), vec2(2.0) - abs(vec2(x, y) - f));
            localMean += color * (tent.x * tent.y / 16.0);
            localMin = min(localMin, color);
            localMax = max(localMax, color);
            sum += color * w;
            weights += w;
        }
    }
    vec3 reconstructed = sum / max(weights, 1e-5);
    vec3 detail = clamp(reconstructed - localMean, vec3(-0.06), vec3(0.06));
    return clamp(reconstructed + sharpness * detail, localMin, localMax);
}

