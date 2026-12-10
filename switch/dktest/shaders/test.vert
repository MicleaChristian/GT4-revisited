#version 460
// dktest: positions in clip space, a colour and a texture coordinate.
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec2 a_uv;
layout(location = 2) in vec4 a_color;
layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;
layout(std140, binding = 0) uniform VertexUniforms {
    vec4 offset_scale; // xy: added to the position, zw: multiplied into it first
};
void main() {
    gl_Position = vec4(a_pos.xy * offset_scale.zw + offset_scale.xy, a_pos.z, 1.0);
    v_color = a_color;
    v_uv = a_uv;
}
