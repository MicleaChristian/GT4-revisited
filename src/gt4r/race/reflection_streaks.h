#pragma once
// The cars' lamp streaks in GT4's road reflection (docs/formats/course.md "Road reflection"; RacePS2Base::vf114 0x341A30):
// on a course with Env0 +0x10 bit 17, each lit lamp of each car adds a strip of the course's streak picture (slot 40) into
// the reflection's picture, after the mirrored cars and before the blur. Per car (RaceCarModel::vf37 0x391470), the car
// mirrored in the plane under its wheels (vf35 0x3905B0 -> 0x49AA80, the plane vf38 gives); per lamp (0x3B8EA0), with L
// the lamp's place and U the car's y axis in eye space (rows right, up, back) through that mirror and D its third axis
// (into the car):
// - none when L.z + 0.5 > 0 (the lamp less than half a metre ahead of the eye) or c = D . L / |L| < 0 (the lamp turned
//   away);
// - the strip lies in the plane z = L.z + 0.5, about the lamp's point there (L.x, L.y) (L.z + 0.5) / L.z: across it
//   half-width w = ((+0xE70 - +0xE74) c + +0xE74) x the lamp's size a (+0x40); along (U.x, U.y) from a = min(the lamp's
//   height y, +0xE78) to b = +0xE7C, texture v 0 at a and 1 at b, u 0 .. 1 across (0x6A2660);
// - its color, per channel, the lamp's (+0x54) x its strength x c x (+0xE60..+0xE68) x +0xE6C x 128, held to 255 and
//   truncated: a GS byte (128 = 1.0) the texture is modulated by, added to the picture (ALPHA 0x68, FIX 128), depth
//   tested and not written (ZBUF.ZMSK).
// The lamps and their strengths: CarVisual::streak_lamps.

#include "gt4r/base/types.h"
#include "render/math3d.h"
#include "render/view3d.h"
#include "scene/model.h"

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace gt3r::render {
class GpuContext;
class GpuModel;
} // namespace gt3r::render

namespace gt4r::race {

// Env0 +0xE60..+0xE7C.
struct StreakParams {
    std::array<float, 3> rgb{}; // the color x the gain (+0xE6C) x 128
    float wide = 0, narrow = 0; // +0xE70 facing the eye, +0xE74 side on
    float start = 0, end = 0;   // +0xE78 (the most the near end lies from the lamp), +0xE7C (the far end)
};
// The course's streaks; none without bit 17 of Env0 +0x10.
std::optional<StreakParams> streak_params(ByteSpan env0);

// A lamp a streak is drawn for, in the car's own frame (CarVisual::streak_lamps).
struct StreakLamp {
    gt3r::render::Vec3 pos, into; // its place and its third axis (+0x30, +0x20)
    float size = 1;               // +0x40
    std::array<float, 3> rgb{};   // +0x54
    float strength = 1;
};

// One lamp's strip in eye space (corners v0 v1 at the near end, v2 v3 at the far end, the order of the texture's
// (0, 0) (1, 0) (0, 1) (1, 1)) and its color as GS bytes (R, G, B in the low bytes). None as the program skips it.
struct StreakQuad {
    std::array<gt3r::render::Vec3, 4> corners;
    u32 gs_color = 0;
};
// `eye_pos`, `eye_up`, `eye_into`: the lamp's place, the car's y axis and the lamp's third axis in eye space (mirrored);
// `height`: the lamp's own y.
std::optional<StreakQuad> streak_quad(const StreakParams& p, const StreakLamp& lamp, const gt3r::render::Vec3& eye_pos,
                                      const gt3r::render::Vec3& eye_up, const gt3r::render::Vec3& eye_into);

// Slot 40's picture (a Tex1) as the streaks' texture, opaque and clamped. None when it is missing or does not decode.
std::optional<gt3r::scene::Texture> streak_texture(ByteSpan picture);

class ReflectionStreaks {
public:
    ReflectionStreaks();
    ~ReflectionStreaks();
    // `env0`: the course's Env0; `picture`: slot 40 (a Tex1). False (nothing drawn) without the course's bit 17 or the picture.
    bool load(gt3r::render::GpuContext& ctx, ByteSpan env0, ByteSpan picture);
    bool active() const { return tex_ != nullptr; }
    struct Car {
        gt3r::render::Mat4 model; // the car's frame -> course, mirrored in the plane under its wheels
        const std::vector<StreakLamp>* lamps = nullptr;
    };
    // The cars' streaks seen with `view` (course to eye), appended to `items` (nothing appended when none is drawn).
    void add_items(std::vector<gt3r::render::DrawItem>& items, const gt3r::render::Mat4& view, const std::vector<Car>& cars);

private:
    StreakParams params_;
    std::unique_ptr<gt3r::render::GpuModel> tex_, quads_;
    std::vector<gt3r::scene::Mesh> meshes_;
};

} // namespace gt4r::race
