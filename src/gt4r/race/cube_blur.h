#pragma once

// Reflection quality High's car reflection cube, blurred (ours): the cube at the 3D picture's resolution shows each
// triangle's normal so sharply that the bodies' 8-bit normals and few triangles show as waves; the original's 128-pixel map
// shows them soft. Each face is copied out of the cube, put through blur passes (the whole face through a quad half a
// texel off, bilinear: each pixel the mean of four, a quarter of a texel squared of spread an axis a pass, the offsets
// turning about so the picture stays in place) and copied back.

#include "render/gpu_context.h"
#include "render/view3d.h"

#include <memory>

namespace gt4r::race {

// The passes that give a cube `size` pixels across the softness of the original's 128 (the original's lookup of its smaller
// map spreads each of its pixels over size / 128 of ours: a spread of (size / 128)^2 / 6 texels squared), times `amount`
// (1: as soft as the original's). At most kMaxCubeBlurPasses.
constexpr int kMaxCubeBlurPasses = 16;
int cube_blur_passes(int size, float amount);

class CubeBlur {
public:
    explicit CubeBlur(gt3r::render::GpuContext& ctx) : ctx_(ctx) {}
    ~CubeBlur();
    // Blurs the six faces of `cube` (size x size, View3D::env_cube) with `passes` passes, drawing in `v`'s offscreen slot 3.
    // False when the GPU refused something (the cube is then as drawn, or part blurred).
    bool apply(gt3r::render::View3D& v, SDL_GPUTexture* cube, int size, int passes);

private:
    bool copy(SDL_GPUTexture* from, unsigned from_layer, SDL_GPUTexture* to, unsigned to_layer, bool cycle);
    gt3r::render::GpuContext& ctx_;
    SDL_GPUTexture* face_ = nullptr; // a face being blurred
    int size_ = 0;
    std::unique_ptr<gt3r::render::GpuModel> quad_[2]; // half a texel one way, then the other
};

} // namespace gt4r::race
