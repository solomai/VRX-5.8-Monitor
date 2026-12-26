#version 440
layout(location = 0) in vec2 at;
layout(location = 0) out vec4 color;
layout(std140, binding = 0) uniform Frame {
    mat4 correction;
    vec4 colour[3];   // rows of the 3x4 matrix from vrx_colour_matrix
    float light;
} frame;
layout(binding = 1) uniform sampler2D picture;

void main() {
    vec4 c = vec4(texture(picture, at).rgb, 1.0);
    vec3 corrected = vec3(dot(frame.colour[0], c), dot(frame.colour[1], c), dot(frame.colour[2], c));
    color = vec4(clamp(corrected, 0.0, 1.0) * frame.light, 1.0);
}
