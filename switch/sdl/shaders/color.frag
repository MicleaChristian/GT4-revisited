#version 460
// SDL's GPU renderer, a colour (SDL's color.frag.hlsl).
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 o_color;
layout(std140, binding = 0) uniform Constants {
    float color_scale;
};
void main() {
    o_color = vec4(vec3(color_scale), 1.0) * v_color;
}
