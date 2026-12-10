#version 460
// SDL's GPU renderer, a texture without alpha (SDL's texture_rgb.frag.hlsl).
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(std140, binding = 0) uniform Constants {
    float color_scale;
};
layout(binding = 0) uniform sampler2D u_texture;
void main() {
    o_color = vec4(texture(u_texture, v_uv).rgb * color_scale, 1.0) * v_color;
}
