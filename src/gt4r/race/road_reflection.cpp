#include "gt4r/race/road_reflection.h"

#include "base/log.h"
#include "render/gpu_context.h"
#include "render/gpu_model.h"
#include "scene/model.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gt4r::race {

namespace render = gt3r::render;
namespace scene = gt3r::scene;

namespace {

float rdf(ByteSpan d, size_t o) {
    u32 v = rd32(d, o);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

constexpr u32 kQuadFlags = scene::kUnlit | scene::kNoDepthWrite | scene::kDoubleSided;

std::unique_ptr<render::GpuModel> make_quad(render::GpuContext& ctx, const std::array<render::Vec3, 4>& pos,
                                            const std::array<std::array<float, 2>, 4>& uv, u32 color, u32 flags) {
    scene::Model m;
    scene::Mesh mesh;
    mesh.name = "quad";
    for (int i = 0; i < 4; ++i) {
        scene::Vertex v;
        v.pos[0] = pos[size_t(i)].x, v.pos[1] = pos[size_t(i)].y, v.pos[2] = pos[size_t(i)].z;
        v.normal[2] = 1;
        v.uv[0] = uv[size_t(i)][0], v.uv[1] = uv[size_t(i)][1];
        v.color = color;
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    scene::Primitive p;
    p.index_count = 6;
    p.texture = -1;
    p.flags = flags;
    mesh.primitives.push_back(p);
    m.meshes.push_back(std::move(mesh));
    m.compute_bounds();
    return std::make_unique<render::GpuModel>(ctx, m);
}

} // namespace

float road_reflection_extent(int size, int blur) {
    // 0x341600: the blur count as a float, less 0.5, taken from the picture's far edge.
    return float(size) - (float(blur) - 0.5f);
}

std::array<u8, 3> road_reflection_color(ByteSpan env0) {
    std::array<u8, 3> c{128, 128, 128};
    if (env0.size() < 0xC20) return c;
    const float gain = rdf(env0, 0xC1C);
    for (int i = 0; i < 3; ++i) {
        const float v = std::max(rdf(env0, 0xC10 + size_t(i) * 4) * gain, 0.0f); // 0x3415F0: each channel times the gain
        c[size_t(i)] = u8(std::min(v * 128.0f + 0.5f, 255.0f));                    // 0x4AA1D8: chopped to a byte
    }
    return c;
}

ReflectionSize road_reflection_size(std::array<int, 2> size, int blur, std::array<int, 2> pixels, std::array<float, 2> frame) {
    ReflectionSize r;
    r.size = size;
    r.passes = {blur, blur};
    if (pixels[0] <= 0 || pixels[1] <= 0 || frame[0] <= 0 || frame[1] <= 0) return r;
    for (size_t a = 0; a < 2; ++a) {
        if (size[a] <= 0) continue;
        float s = float(pixels[a]) / frame[a];
        if (blur > 0) s = std::min(s, std::sqrt(float(ReflectionSize::kMaxPasses) / float(blur)));
        r.size[a] = std::max(1, int(std::lround(float(size[a]) * s)));
        r.scale[a] = float(r.size[a]) / float(size[a]);
        r.passes[a] = std::clamp(int(std::lround(float(blur) * r.scale[a] * r.scale[a])), 0, ReflectionSize::kMaxPasses);
    }
    return r;
}

std::array<float, 2> road_reflection_span(int size, int blur, int at, int passes) {
    if (size <= 0 || at <= 0) return {0, 1};
    const float s = float(at) / float(size);
    const float drift = (float(blur) * s - float(passes)) * 0.5f; // texels of the picture
    return {drift / float(at), (s * road_reflection_extent(size, blur) + drift) / float(at)};
}

RoadReflection::RoadReflection() = default;
RoadReflection::~RoadReflection() = default;

bool RoadReflection::load(render::GpuContext& ctx, const gt3r::Vfs& vfs, ByteSpan course, ByteSpan env0, bool gt4) {
    ctx_ = &ctx;
    gt4_ = gt4;
    blur_ = 0;
    at_ = {};
    for (auto& q : blur_quad_) q.reset();
    for (Composite& c : composites_) c = Composite{};
    if (!gt4) return wet_.load(ctx, vfs, course, env0);
    if (env0.size() < 0xE80) return false;
    blur_ = int(std::clamp<u32>(rd32(env0, 0xC2C), 0, 16));
    color_ = road_reflection_color(env0);
    // The shared engine's pass draws the picture without blur passes: ours follow.
    Bytes env(env0.begin(), env0.end());
    std::memset(env.data() + 0xC2C, 0, 4);
    if (!wet_.load(ctx, vfs, course, env)) return false;
    width_ = wet_.params().width, height_ = wet_.params().height;
    resize(road_reflection_size({width_, height_}, blur_, {}, {}));
    LOG_INFO("Road reflection: GT4's %d blur pass(es) and composite (0 .. %.1f x %.1f texels, color %d %d %d)", blur_,
             double(road_reflection_extent(width_, blur_)), double(road_reflection_extent(height_, blur_)), color_[0], color_[1], color_[2]);
    return true;
}

void RoadReflection::resize(const ReflectionSize& at) {
    at_ = at;
    // A blur pass: the whole other buffer through an NDC quad, texture coordinates half a texel right and down (0x3414C8 ..
    // 0x341534: (0.5, 0.5) .. (w + 0.5, h + 0.5) texels), each pixel the GS's filter of its own texel and the next ones; and
    // the same along one axis, for the extra steps of a larger picture's.
    const float du = 0.5f / float(at.size[0]), dv = 0.5f / float(at.size[1]);
    const std::array<float, 2> steps[3] = {{du, dv}, {du, 0}, {0, dv}};
    for (size_t i = 0; i < 3; ++i) {
        const float u = steps[i][0], w = steps[i][1];
        blur_quad_[i] = make_quad(*ctx_, {render::Vec3{-1, 1, 0}, {1, 1, 0}, {1, -1, 0}, {-1, -1, 0}},
                                  {{{u, w}, {1 + u, w}, {1 + u, 1 + w}, {u, 1 + w}}}, 0xFFFFFFFFu, kQuadFlags);
    }
    if (at.size[0] != width_ || at.size[1] != height_)
        LOG_INFO("Road reflection: %dx%d picture (%dx%d at the original's), %d x %d half-texel blur steps", at.size[0], at.size[1],
                 width_, height_, at.passes[0], at.passes[1]);
}

SDL_GPUTexture* RoadReflection::render(render::View3D& v, const render::Mat4& view, const render::Mat4& proj, const render::Vec3& eye,
                                       const std::vector<render::DrawItem>& items, const render::DrawOptions& main,
                                       std::array<int, 2> pixels, std::array<float, 2> frame) {
    if (!gt4_) return wet_.render(v, view, proj, eye, items, main);
    if (!wet_.active() || !ctx_) return nullptr;
    // The picture's size for the view's: a new one only past a tenth of the old (the dynamic 3D scale moves in small steps,
    // and each new size makes new buffers), or back at the original's.
    const ReflectionSize want = road_reflection_size({width_, height_}, blur_, pixels, frame);
    auto close = [](int a, int b) { return b > 0 && std::abs(a - b) * 10 <= b; };
    const bool original = want.size[0] == width_ && want.size[1] == height_;
    if (want.size != at_.size && (original || !close(want.size[0], at_.size[0]) || !close(want.size[1], at_.size[1]))) resize(want);
    const int w = at_.size[0], h = at_.size[1];
    // (The engine's pass, WetRoad::render, at this size: its own is the original's.)
    SDL_GPUTexture* t = v.render_offscreen(0, w, h, view, proj, eye, items, wet_.buffer_options(main));
    if (!t) return nullptr;
    render::DrawOptions bo;
    for (float& c : bo.clear) c = 0;
    bo.fog = false;
    bo.frustum_cull = false;
    bo.sort_blended = false;
    int k = 0; // (the picture is slot 0; the passes take 1 and 2 by turns)
    auto pass = [&](const render::GpuModel* q) {
        render::DrawItem it{q, {}, 0};
        it.texture = t;
        it.gs_bilinear = true;
        it.wheel_steps = {float(w), float(h), 0, 0};
        t = v.render_offscreen(1 + (k++ & 1), w, h, {}, {}, {0, 0, 0}, {it}, bo);
        return t != nullptr;
    };
    // Both axes' steps together as the original's passes, then the axis with more its own.
    const int both = std::min(at_.passes[0], at_.passes[1]);
    for (int i = 0; i < both; ++i)
        if (!pass(blur_quad_[0].get())) return nullptr;
    for (int i = both; i < at_.passes[0]; ++i)
        if (!pass(blur_quad_[1].get())) return nullptr;
    for (int i = both; i < at_.passes[1]; ++i)
        if (!pass(blur_quad_[2].get())) return nullptr;
    return t;
}

const render::GpuModel* RoadReflection::composite(const render::Frustum& fr) {
    auto same = [&](const render::Frustum& a) {
        return std::fabs(a.left - fr.left) < 1e-5f && std::fabs(a.right - fr.right) < 1e-5f && std::fabs(a.down - fr.down) < 1e-5f &&
               std::fabs(a.up - fr.up) < 1e-5f;
    };
    Composite* c = nullptr;
    for (Composite& k : composites_)
        if (k.quad && same(k.fr) && k.at.size == at_.size && k.at.passes == at_.passes) c = &k;
    if (!c) {
        c = composites_[0].used <= composites_[1].used ? &composites_[0] : &composites_[1];
        c->fr = fr;
        c->at = at_;
        // The engine's quad: camera space just past the near plane, 1 % beyond the frustum on each side. Its texture
        // coordinates put (0, 0) and (w + 0.5 - n, h + 0.5 - n) texels at the frustum's edges (road_reflection_span: at the
        // picture's scale).
        const float d = 0.105f * 1.01f;
        const float l = fr.left * d, r = fr.right * d, b = fr.down * d, t = fr.up * d;
        const std::array<render::Vec3, 4> pos = {render::Vec3{l, t, -0.105f}, {r, t, -0.105f}, {r, b, -0.105f}, {l, b, -0.105f}};
        const std::array<float, 2> su = road_reflection_span(width_, blur_, at_.size[0], at_.passes[0]);
        const std::array<float, 2> sv = road_reflection_span(height_, blur_, at_.size[1], at_.passes[1]);
        auto along = [](const std::array<float, 2>& s, float t) { return s[0] + (s[1] - s[0]) * t; };
        const float w = fr.right - fr.left, h = fr.up - fr.down;
        const float u0 = along(su, (fr.left * 1.01f - fr.left) / w), u1 = along(su, (fr.right * 1.01f - fr.left) / w);
        const float v0 = along(sv, (fr.up - fr.up * 1.01f) / h), v1 = along(sv, (fr.up - fr.down * 1.01f) / h);
        // (A GS byte g is g / 128; the quad's bytes are over 255, rounded up so that the shader's truncation of
        // texel x color gives the GS's (texel x g) >> 7.)
        auto byte = [](u8 g) { return u32(std::min(255, (int(g) * 255 + 127) / 128)); };
        const u32 color = byte(color_[0]) | byte(color_[1]) << 8 | byte(color_[2]) << 16 | 0xFF000000u;
        c->quad = make_quad(*ctx_, pos, {{{u0, v0}, {u1, v0}, {u1, v1}, {u0, v1}}}, color, scene::kAlphaBlend | kQuadFlags);
    }
    c->used = ++uses_;
    return c->quad.get();
}

void RoadReflection::add_frame_items(std::vector<render::DrawItem>& items, const render::Mat4& view, const render::Frustum& fr,
                                     SDL_GPUTexture* buffer, float near) {
    const size_t first = items.size();
    wet_.add_frame_items(items, view, fr, buffer);
    if (items.size() == first || !ctx_) return;
    // The clear's and the composite's quads past the view's near plane: scaled about the camera, so each still covers the
    // frustum as it did (the mask is the road's own, in course space).
    if (const float k = near / 0.1f; k > 1) {
        const render::Mat4 cam = render::inverse(view); // (the quads' place; the mask's is the course's)
        for (size_t i = first; i < items.size(); ++i)
            if (items[i].transform.m == cam.m) items[i].transform = cam * render::scale({k, k, k});
    }
    if (!gt4_) return;
    // The engine's last item is its composite: the same item through GT4's quad.
    render::DrawItem& comp = items.back();
    if (comp.texture != buffer) return;
    if (const render::GpuModel* q = composite(fr)) comp.model = q;
    comp.wheel_steps = {float(at_.size[0]), float(at_.size[1]), 0, 0}; // (the GS filter's texel size: the picture's)
}

} // namespace gt4r::race
