#pragma once

// Pictures drawn for a 16:9 TV, under Stretch images to 16:9 ([video] stretch_images_to_16_9, App::stretches_16_9). A mod made
// for a TV that stretches the console's 4:3 picture to 16:9 has some pictures squeezed across by 3/4 (its picture 4/3 wider in
// shape than the disc's) and others at their own shape. Each squeezed picture is drawn 4/3 wider about its middle, or about a
// text line's anchor (the left, middle or right its alignment gives) so a line's glyphs keep their places to each other; the
// page, the 3D views and every other picture stay as they are. Pictures a third of the page wide or more (backgrounds, panels)
// keep their place on the page. The race's menu movies (pause, pit, results, Race Monitor) keep their shapes' outlines: a
// picture filling a shape fills it at the movie's size, as the plain shapes beside it are.

#include "formats/tex1.h"

#include <SDL3/SDL_render.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gt4r::shape {

// 4/3 when `img` (a mod's picture) is 4/3 wider in shape than the disc's it stands for (its layout size), else 1.
inline float squeeze_of(const gt3r::Tex1::Image& img) {
    const double lw = img.layout_width(), lh = img.layout_height();
    if (!img.width || !img.height || lw <= 0 || lh <= 0) return 1.0f;
    const double r = (double(img.width) / lw) / (double(img.height) / lh);
    return r > 1.2 && r < 1.45 ? 4.0f / 3.0f : 1.0f;
}

inline constexpr const char* kSqueezeProperty = "gt4r.squeeze";
inline void mark(SDL_Texture* t, float squeeze) {
    if (t) SDL_SetFloatProperty(SDL_GetTextureProperties(t), kSqueezeProperty, squeeze);
}
inline void mark(SDL_Texture* t, const gt3r::Tex1::Image& img) { mark(t, squeeze_of(img)); }
inline float squeeze(SDL_Texture* t) { return t ? SDL_GetFloatProperty(SDL_GetTextureProperties(t), kSqueezeProperty, 1.0f) : 1.0f; }

// Whether squeezed pictures are widened (App::layout_ui sets it each frame), and the page's width in render units (the game's
// 4:3 page and the race display's 640 x 480: 480 UI units, 360 tall).
inline bool g_widen = false;
inline constexpr float kPageWidth = 480.0f;
inline float g_anchor = std::numeric_limits<float>::quiet_NaN(); // a text line's anchor (render units), while one is drawn

// While it lives, pictures are widened about `x` (render units) instead of their own middle: a text line's glyphs keep their
// places to each other.
class Anchor {
public:
    explicit Anchor(float x) : was_(g_anchor) { g_anchor = x; }
    ~Anchor() { g_anchor = was_; }
    Anchor(const Anchor&) = delete;
    Anchor& operator=(const Anchor&) = delete;

private:
    float was_;
};

// What a picture of squeeze `s`, `width` render units wide, is scaled across by while widening: its squeeze, or 1.
inline float factor_of(float s, float width) {
    if (s == 1.0f || (std::isnan(g_anchor) && std::fabs(width) * 3 >= kPageWidth)) return 1.0f;
    return s;
}
// `layout_width`: the picture's un-animated width in 480-wide page units (< 0: use the drawn width).
// Menu pages drawn into a screen-pixel target (transitions, car fades) or scaled by an actor pass their
// page-space width so icons never flip between widened and narrow as the target scale or zoom changes.
inline float factor_for(float s, float drawn_width, float layout_width = -1.0f) {
    return factor_of(s, layout_width >= 0 ? layout_width : drawn_width);
}
// What a picture of texture `t` is scaled across by: factor_of its squeeze while widening, else 1.
inline float factor(SDL_Texture* t, float width, float layout_width = -1.0f) {
    return g_widen ? factor_for(squeeze(t), width, layout_width) : 1.0f;
}
inline float about(float middle) { return std::isnan(g_anchor) ? middle : g_anchor; }

// `r` scaled across by `f` about its middle (or the anchor).
inline void widen(float f, SDL_FRect& r) {
    if (f == 1.0f) return;
    const float c = about(r.x + r.w * 0.5f);
    r.x = c + (r.x - c) * f, r.w *= f;
}
inline void fix(SDL_Texture* t, SDL_FRect& r, float layout_width = -1.0f) {
    widen(factor(t, r.w, layout_width), r);
}
inline void fix(SDL_Texture* t, SDL_Vertex* v, int n, float layout_width = -1.0f) {
    if (!g_widen || n <= 0) return;
    float x0 = v[0].position.x, x1 = x0;
    for (int i = 1; i < n; ++i) x0 = std::min(x0, v[i].position.x), x1 = std::max(x1, v[i].position.x);
    const float f = factor(t, x1 - x0, layout_width);
    if (f == 1.0f) return;
    const float c = about((x0 + x1) * 0.5f);
    for (int i = 0; i < n; ++i) v[i].position.x = c + (v[i].position.x - c) * f;
}

// SDL_RenderTexture and SDL_RenderGeometry with the picture at its shape.
inline bool render_texture(SDL_Renderer* r, SDL_Texture* t, const SDL_FRect* src, const SDL_FRect* dst, float layout_width = -1.0f) {
    if (!dst || !g_widen) return SDL_RenderTexture(r, t, src, dst);
    SDL_FRect d = *dst;
    fix(t, d, layout_width);
    return SDL_RenderTexture(r, t, src, &d);
}
inline bool render_geometry(SDL_Renderer* r, SDL_Texture* t, const SDL_Vertex* v, int n, const int* index, int count, float layout_width = -1.0f) {
    if (!t || !g_widen || n > 64) return SDL_RenderGeometry(r, t, v, n, index, count);
    SDL_Vertex w[64];
    std::copy(v, v + n, w);
    fix(t, w, n, layout_width);
    return SDL_RenderGeometry(r, t, w, n, index, count);
}

} // namespace gt4r::shape
