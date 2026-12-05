#version 450
// Fullscreen triangle. The composed game frame already has its origin where the headset expects
// it, so the uv follows the vertex position without a flip.
layout(location = 0) out vec2 vUv;

void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
