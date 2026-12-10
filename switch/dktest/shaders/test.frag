#version 460
// dktest: the vertex colour times a tint, times the texture when asked.
layout(location = 0) in vec4 v_color;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
layout(std140, binding = 0) uniform FragmentUniforms {
    vec4 tint;
    vec4 mode; // x > 0.5: textured
};
layout(binding = 0) uniform sampler2D u_tex;
void main() {
    vec4 c = v_color * tint;
    if (mode.x > 0.5) c *= texture(u_tex, v_uv);
    o_color = c;
}
