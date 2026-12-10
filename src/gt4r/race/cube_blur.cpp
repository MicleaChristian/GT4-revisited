#include "gt4r/race/cube_blur.h"

#include "base/log.h"

#include <algorithm>
#include <cmath>

namespace gt4r::race {

namespace render = gt3r::render;
namespace scene = gt3r::scene;

int cube_blur_passes(int size, float amount) {
    if (size <= 128 || !(amount > 0)) return 0;
    const float s = float(size) / 128.0f;
    const float spread = s * s / 6.0f * amount; // texels squared an axis; a pass gives a quarter
    return std::clamp(int(std::lround(spread / 0.25f)), 0, kMaxCubeBlurPasses);
}

namespace {

std::unique_ptr<render::GpuModel> blur_quad(render::GpuContext& ctx, float du, float dv) {
    scene::Model m;
    scene::Mesh mesh;
    mesh.name = "cube blur";
    const float pos[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}, uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int i = 0; i < 4; ++i) {
        scene::Vertex v;
        v.pos[0] = pos[i][0], v.pos[1] = pos[i][1];
        v.normal[2] = 1;
        v.uv[0] = uv[i][0] + du, v.uv[1] = uv[i][1] + dv;
        mesh.vertices.push_back(v);
    }
    mesh.indices = {0, 1, 2, 0, 2, 3};
    scene::Primitive p;
    p.index_count = 6;
    p.texture = -1;
    p.flags = scene::kUnlit | scene::kNoDepthWrite | scene::kDoubleSided;
    mesh.primitives.push_back(p);
    m.meshes.push_back(std::move(mesh));
    m.compute_bounds();
    return std::make_unique<render::GpuModel>(ctx, m);
}

} // namespace

CubeBlur::~CubeBlur() {
    if (face_) SDL_ReleaseGPUTexture(ctx_.device(), face_);
}

bool CubeBlur::copy(SDL_GPUTexture* from, unsigned from_layer, SDL_GPUTexture* to, unsigned to_layer, bool cycle) {
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(ctx_.device());
    if (!cmd) return false;
    SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureLocation src{}, dst{};
    src.texture = from, src.layer = from_layer;
    dst.texture = to, dst.layer = to_layer;
    SDL_CopyGPUTextureToTexture(cp, &src, &dst, unsigned(size_), unsigned(size_), 1, cycle);
    SDL_EndGPUCopyPass(cp);
    return SDL_SubmitGPUCommandBuffer(cmd);
}

bool CubeBlur::apply(render::View3D& v, SDL_GPUTexture* cube, int size, int passes) {
    if (!cube || size <= 0 || passes <= 0) return true;
    if (size != size_ || !face_) {
        if (face_) SDL_ReleaseGPUTexture(ctx_.device(), face_);
        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = render::GpuContext::kColorFormat;
        ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
        ti.width = ti.height = unsigned(size);
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        face_ = SDL_CreateGPUTexture(ctx_.device(), &ti);
        size_ = size;
        const float h = 0.5f / float(size);
        quad_[0] = blur_quad(ctx_, h, h);
        quad_[1] = blur_quad(ctx_, -h, -h);
        if (!face_) {
            LOG_WARN("Cube blur: no %dx%d texture", size, size);
            return false;
        }
    }
    render::DrawOptions bo;
    for (float& c : bo.clear) c = 0;
    bo.fog = false;
    bo.frustum_cull = false;
    bo.sort_blended = false;
    for (unsigned f = 0; f < 6; ++f) {
        if (!copy(cube, f, face_, 0, true)) return false;
        SDL_GPUTexture* t = nullptr;
        for (int i = 0; i < passes; ++i) {
            render::DrawItem it{quad_[i & 1].get(), {}, 0};
            it.texture = face_;
            t = v.render_offscreen(3, size, size, {}, {}, {0, 0, 0}, {it}, bo);
            if (!t) return false;
            if (i + 1 < passes && !copy(t, 0, face_, 0, true)) return false;
        }
        if (!copy(t, 0, cube, f, false)) return false;
    }
    return true;
}

} // namespace gt4r::race
