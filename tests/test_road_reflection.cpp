// GT4's road reflection (src/gt4r/race/road_reflection.h; docs/formats/course.md "Road reflection"): the composite's texture
// coordinates and color as RacePS2Base::vf111 (0x3411D0) makes them, checked against the original's GS dump of dry Tsukuba
// (the composite strips' texture coordinates 0 .. 64.5 over the 640 x 448 frame, color 64 64 64).

#include "test_framework.h"

#include "gt4r/formats/course/course_file.h"
#include "gt4r/race/road_reflection.h"

#include <cmath>
#include <cstring>
#include <map>

using namespace gt4r;

namespace {

void put_f32(Bytes& b, size_t o, float v) {
    u32 u;
    std::memcpy(&u, &v, 4);
    for (int k = 0; k < 4; ++k) b[o + size_t(k)] = u8(u >> (8 * k));
}

} // namespace

// The composite's far edge: w + 0.5 - n texels (the blur count less a half, from the picture's size).
TEST(road_reflection_extent) {
    CHECK(race::road_reflection_extent(64, 0) == 64.5f); // the dump's dry Tsukuba: 0 .. 64.5
    CHECK(race::road_reflection_extent(64, 1) == 63.5f);
    CHECK(race::road_reflection_extent(256, 2) == 254.5f); // wet Tsukuba's 256 x 128 picture, 2 passes
    CHECK(race::road_reflection_extent(128, 2) == 126.5f);
}

// The picture at a view's resolution (the engine's gt3r::race::wet_road_size): its size to the view's pixels as the original's
// to 640 x 448, the blur steps blur x scale^2 along each axis (the same spread on screen), never below the original's; and the
// composite's span drawn back by the extra steps' drift.
TEST(road_reflection_size) {
    const float frame[2] = {640.0f, 448.0f};
    // The original's frame and no size: the original's picture and passes.
    auto r = gt3r::race::wet_road_size({256, 128}, 2, {640, 448}, {frame[0], frame[1]});
    CHECK(r.size[0] == 256 && r.size[1] == 128 && r.passes[0] == 2 && r.passes[1] == 2);
    r = gt3r::race::wet_road_size({256, 128}, 2, {}, {frame[0], frame[1]});
    CHECK(r.size[0] == 256 && r.size[1] == 128 && r.passes[0] == 2 && r.passes[1] == 2);
    // A view smaller than the frame: the original's.
    r = gt3r::race::wet_road_size({256, 128}, 2, {320, 224}, {frame[0], frame[1]});
    CHECK(r.size[0] == 256 && r.size[1] == 128 && r.passes[0] == 2 && r.passes[1] == 2);
    // Twice the frame: twice the picture, four times the steps.
    r = gt3r::race::wet_road_size({256, 128}, 2, {1280, 896}, {frame[0], frame[1]});
    CHECK(r.size[0] == 512 && r.size[1] == 256 && r.passes[0] == 8 && r.passes[1] == 8);
    // No blur: the size alone (dry Tsukuba's 64 x 64 at 1920 x 1080).
    r = gt3r::race::wet_road_size({64, 64}, 0, {1920, 1080}, {frame[0], frame[1]});
    CHECK(r.size[0] == 192 && r.size[1] == 154 && r.passes[0] == 0 && r.passes[1] == 0);
    // Past kMaxPasses the scale is held: 8 passes allow sqrt(24 / 8).
    r = gt3r::race::wet_road_size({128, 128}, 8, {2560, 1792}, {frame[0], frame[1]});
    CHECK(r.size[0] == 222 && r.passes[0] <= gt3r::race::WetRoadSize::kMaxPasses);
    // The span: the original's 0 .. w + 0.5 - n at its own size; at twice the size the same place on the scenery.
    auto s = race::road_reflection_span(256, 2, 256, 2);
    CHECK(s[0] == 0.0f && s[1] == 254.5f / 256.0f);
    s = race::road_reflection_span(256, 2, 512, 8); // drift (2 x 2 - 8) / 2 = -2 texels of 512
    CHECK(std::fabs(s[0] - -2.0f / 512.0f) < 1e-6f && std::fabs(s[1] - (2.0f * 254.5f - 2.0f) / 512.0f) < 1e-6f);
}

// The composite's color: each of +0xC10..+0xC18 times the gain +0xC1C, as a GS byte int(min(c x 128 + 0.5, 255)).
TEST(road_reflection_color) {
    Bytes env(0x1C00, 0);
    std::memcpy(env.data(), "Env0", 4);
    for (int i = 0; i < 3; ++i) put_f32(env, 0xC10 + size_t(i) * 4, 1.0f);
    put_f32(env, 0xC1C, 0.5f);
    CHECK((race::road_reflection_color(env) == std::array<u8, 3>{64, 64, 64}));
    put_f32(env, 0xC10, 0.9f), put_f32(env, 0xC14, 0.9f), put_f32(env, 0xC18, 0.85f), put_f32(env, 0xC1C, 1.0f);
    CHECK((race::road_reflection_color(env) == std::array<u8, 3>{115, 115, 109}));
    put_f32(env, 0xC10, 3.0f), put_f32(env, 0xC14, -1.0f);
    CHECK((race::road_reflection_color(env) == std::array<u8, 3>{255, 0, 109}));
}

// The Gran Turismo 4 discs' courses: dry Tsukuba's composite is 64 64 64 with no blur (the dump's); the colors and blur counts counted.
TEST(road_reflection_courses_disc) {
    if (test::discs().empty()) SKIP("set GT4R_DISC");
    size_t courses = 0;
    for (const auto& disc : test::discs()) {
        if (disc->info().game != Game::GT4) continue; // (Prologue's pass is the engine's: its Env0 holds other values there)
        std::map<std::array<u8, 3>, int> colors;
        std::map<int, int> blurs;
        for (const std::string& name : disc->volume().list_dir("crs/")) {
            if (name.find('.') != std::string::npos || name.back() == '/') continue;
            const gt3r::Volume::Entry* e = disc->volume().find("crs/" + name);
            if (!e) continue;
            const Bytes data = disc->volume().read(*e);
            if (!course::CourseFile::looks_like_course(data)) continue;
            const course::CourseFile file = course::CourseFile::parse(data);
            const ByteSpan env = file.section(data, course::kSlotEnv);
            if (env.size() < 0xC30) continue;
            const std::array<u8, 3> c = race::road_reflection_color(env);
            ++colors[c], ++blurs[int(rd32(env, 0xC2C))];
            if (name == "tsukuba") {
                CHECK((c == std::array<u8, 3>{64, 64, 64}));
                CHECK(rd32(env, 0xC2C) == 0);
                CHECK(race::road_reflection_extent(int(rd32(env, 0xC24)), 0) == 64.5f);
            }
            ++courses;
        }
        std::printf("road reflection colors:");
        for (const auto& [c, n] : colors) std::printf(" %d %d %d x%d;", c[0], c[1], c[2], n);
        std::printf(" blur passes:");
        for (const auto& [b, n] : blurs) std::printf(" %d x%d", b, n);
        std::printf("\n");
    }
    if (!courses) SKIP("no course files");
}
