#include "gt4r/race/reflection_streaks.h"

#include "base/log.h"
#include "formats/gs_memory.h"
#include "formats/tex1.h"
#include "formats/texture_pack.h"
#include "render/gpu_context.h"
#include "render/gpu_model.h"
#include "scene/model.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gt4r::race {

namespace render = gt3r::render;
namespace scene = gt3r::scene;
using render::Vec3;

namespace {

float rdf(ByteSpan d, size_t o) {
    u32 v = rd32(d, o);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

// The GS color as it is (0x80 = 1.0 under MODULATE, up to 255/128: scene::kVertexColor2x), alpha 1 (the blend, ALPHA
// 0x68, has none).
u32 vertex_color(u32 gs) { return (gs & 0xFFFFFFu) | 0xFF000000u; }

// A matrix's 3 x 3 part on a direction.
Vec3 turn(const render::Mat4& m, const Vec3& d) {
    return {m.at(0, 0) * d.x + m.at(0, 1) * d.y + m.at(0, 2) * d.z, m.at(1, 0) * d.x + m.at(1, 1) * d.y + m.at(1, 2) * d.z,
            m.at(2, 0) * d.x + m.at(2, 1) * d.y + m.at(2, 2) * d.z};
}

} // namespace

std::optional<StreakParams> streak_params(ByteSpan env0) {
    if (env0.size() < 0xE80 || std::memcmp(env0.data(), "Env0", 4) != 0 || !(rd32(env0, 0x10) & 0x20000u)) return std::nullopt;
    StreakParams p;
    const float gain = rdf(env0, 0xE6C); // (0x398918 -> 0x3B8DA0)
    for (size_t c = 0; c < 3; ++c) p.rgb[c] = rdf(env0, 0xE60 + 4 * c) * gain * 128.0f;
    p.wide = rdf(env0, 0xE70), p.narrow = rdf(env0, 0xE74);
    p.start = rdf(env0, 0xE78), p.end = rdf(env0, 0xE7C);
    return p;
}

std::optional<StreakQuad> streak_quad(const StreakParams& p, const StreakLamp& lamp, const Vec3& l, const Vec3& u, const Vec3& d) {
    const float z = l.z + 0.5f;
    if (0 < z) return std::nullopt;
    const float c = render::dot(d, l) / std::sqrt(render::dot(l, l));
    if (!(c >= 0)) return std::nullopt;
    const float s = z / l.z, cx = l.x * s, cy = l.y * s;
    const float w = ((p.wide - p.narrow) * c + p.narrow) * lamp.size;
    const float a = std::min(lamp.pos.y, p.start), b = p.end;
    StreakQuad q;
    q.corners[0] = {cx + a * u.x - w * u.y, cy + a * u.y + w * u.x, z};
    q.corners[1] = {cx + a * u.x + w * u.y, cy + a * u.y - w * u.x, z};
    q.corners[2] = {cx + b * u.x - w * u.y, cy + b * u.y + w * u.x, z};
    q.corners[3] = {cx + b * u.x + w * u.y, cy + b * u.y - w * u.x, z};
    const float k = lamp.strength * c;
    for (size_t i = 0; i < 3; ++i) {
        const float v = std::min(lamp.rgb[i] * k * p.rgb[i], 255.0f);
        q.gs_color |= (u32(s32(v)) & 0xFFu) << (8 * i);
    }
    return q;
}

std::optional<scene::Texture> streak_texture(ByteSpan picture) {
    if (picture.empty() || !gt3r::Tex1::is_tex1(picture)) return std::nullopt;
    try {
        gt3r::Tex1 t = gt3r::Tex1::parse(picture);
        gt3r::GsMemory gs;
        t.upload(picture, gs);
        gt3r::Tex1::Image im = t.decode(gs, 0);
        gt3r::texture_pack::replace_decoded(picture, 0, im);
        scene::Texture st;
        st.name = "streak";
        st.width = im.width, st.height = im.height;
        st.rgba = std::move(im.rgba);
        for (u32& c : st.rgba) c |= 0xFF000000u; // (the blend has no alpha)
        st.clamp_u = st.clamp_v = true;
        st.no_mips = true;
        return st;
    } catch (const std::exception& e) {
        LOG_WARN("Reflection streaks: slot 40: %s", e.what());
        return std::nullopt;
    }
}

ReflectionStreaks::ReflectionStreaks() = default;
ReflectionStreaks::~ReflectionStreaks() = default;

bool ReflectionStreaks::load(render::GpuContext& ctx, ByteSpan env0, ByteSpan picture) {
    tex_.reset(), quads_.reset();
    const std::optional<StreakParams> p = streak_params(env0);
    if (!p) return false;
    std::optional<scene::Texture> st = streak_texture(picture);
    if (!st) {
        LOG_WARN("Reflection streaks: the course sets Env0 +0x10 bit 17 but slot 40 holds no Tex1 picture; none drawn");
        return false;
    }
    params_ = *p;
    scene::Model m;
    m.name = "reflection streaks";
    m.textures.push_back(std::move(*st));
    tex_ = std::make_unique<render::GpuModel>(ctx, m);
    quads_ = std::make_unique<render::GpuModel>(ctx, *tex_);
    return true;
}

void ReflectionStreaks::add_items(std::vector<render::DrawItem>& items, const render::Mat4& view, const std::vector<Car>& cars) {
    if (!quads_) return;
    // Eye space (view rows: right, up, back) back to the course.
    const Vec3 right{view.at(0, 0), view.at(0, 1), view.at(0, 2)}, up{view.at(1, 0), view.at(1, 1), view.at(1, 2)},
        back{view.at(2, 0), view.at(2, 1), view.at(2, 2)};
    const Vec3 origin = (right * view.at(0, 3) + up * view.at(1, 3) + back * view.at(2, 3)) * -1.0f;
    auto to_course = [&](const Vec3& e) { return origin + right * e.x + up * e.y + back * e.z; };
    constexpr float kUv[4][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}}; // 0x6A2660
    scene::Mesh mesh;
    mesh.name = "streaks";
    for (const Car& car : cars) {
        if (!car.lamps) continue;
        const render::Mat4 m = view * car.model;
        const Vec3 u = turn(m, {0, 1, 0});
        for (const StreakLamp& lamp : *car.lamps) {
            const std::optional<StreakQuad> q = streak_quad(params_, lamp, m.transform_point(lamp.pos), u, turn(m, lamp.into));
            if (!q) continue;
            const u32 color = vertex_color(q->gs_color), first = u32(mesh.vertices.size());
            for (size_t j = 0; j < 4; ++j) {
                scene::Vertex v{};
                const Vec3 at = to_course(q->corners[j]);
                v.pos[0] = at.x, v.pos[1] = at.y, v.pos[2] = at.z;
                v.normal[0] = back.x, v.normal[1] = back.y, v.normal[2] = back.z;
                v.uv[0] = kUv[j][0], v.uv[1] = kUv[j][1];
                v.color = color;
                mesh.vertices.push_back(v);
            }
            for (u32 k : {0u, 1u, 2u, 2u, 1u, 3u}) mesh.indices.push_back(first + k); // the strip v0 v1 v2 v3
        }
    }
    if (mesh.vertices.empty()) return;
    scene::Primitive pr;
    pr.index_count = u32(mesh.indices.size());
    pr.texture = 0;
    pr.flags = scene::kAdditive | scene::kUnlit | scene::kNoDepthWrite | scene::kDoubleSided | scene::kVertexColor2x;
    mesh.primitives.push_back(pr);
    meshes_.assign(1, std::move(mesh));
    if (!quads_->update_geometry(meshes_)) return;
    render::DrawItem it{quads_.get(), {}, 0};
    it.helper = true; // never culled (positions change every frame), unfogged
    items.push_back(it);
}

} // namespace gt4r::race
