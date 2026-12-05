// The presenter supplies display-encoded SDR or HDR10 (BT.2020 / PQ).
vec3 EncodeSrgb(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055,
               step(vec3(0.0031308), c));
}

vec3 EyeColour(vec3 c, bool hdr, bool encode_input, float brightness, float contrast,
               float saturation) {
    const vec3 weights = vec3(0.2126, 0.7152, 0.0722);
    if (hdr) {
        vec3 p = pow(clamp(c, 0.0, 1.0), vec3(1.0 / 78.84375));
        vec3 nits = 10000.0 * pow(max(p - 0.8359375, 0.0) /
                                  (18.8515625 - 18.6875 * p), vec3(1.0 / 0.1593017578125));
        const mat3 to709 = mat3(1.6605, -0.1246, -0.0182, -0.5876, 1.1329, -0.1006,
                                -0.0728, -0.0083, 1.1187);
        vec3 rgb = max(to709 * nits, 0.0);
        c = EncodeSrgb(rgb / (100.0 + dot(rgb, weights)));
    } else if (encode_input) {
        c = EncodeSrgb(c);
    }
    c = clamp(c, 0.0, 1.0);
    // Contrast keeps the endpoints and midpoint. Exposure keeps highlight gradations.
    vec3 lo = 0.5 * pow(min(2.0 * c, 1.0), vec3(contrast));
    vec3 hi = 1.0 - 0.5 * pow(min(2.0 * (1.0 - c), 1.0), vec3(contrast));
    c = mix(lo, hi, step(vec3(0.5), c));
    c = brightness * c / (1.0 + (brightness - 1.0) * c);
    float y = dot(c, weights);
    vec3 chroma = c - y;
    float positive = max(max(chroma.r, chroma.g), chroma.b);
    float negative = -min(min(chroma.r, chroma.g), chroma.b);
    float gain = saturation;
    if (positive > 0.0) gain = min(gain, (1.0 - y) / positive);
    if (negative > 0.0) gain = min(gain, y / negative);
    c = clamp(y + gain * chroma, 0.0, 1.0);
    // Both linear UNORM and hardware-encoded sRGB XR targets accept linear light here.
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}
