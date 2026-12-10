#version 460
// SDL's GPU renderer, a texture (SDL's texture_rgba.frag.hlsl).
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(std140, binding = 0) uniform Constants {
    float color_scale;
};
layout(binding = 0) uniform sampler2D u_texture;
void main() {
    vec4 c = texture(u_texture, v_uv);
    o_color = vec4(c.rgb * color_scale, c.a) * v_color;
}
