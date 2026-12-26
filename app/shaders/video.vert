#version 440
layout(location = 0) out vec2 at;
layout(std140, binding = 0) uniform Frame {
    mat4 correction;
    vec4 colour[3];
    float light;
} frame;

void main() {
    vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
    at = vec2(corner.x, 1.0 - corner.y);
    gl_Position = frame.correction * vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
