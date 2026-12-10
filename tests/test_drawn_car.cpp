// The drawn car on the session's race: the body where the game draws it and each wheel from the body's frame by its
// suspension's travel (sim::Session::publish; docs/specs/physics.md "What runs where").

#include "test_framework.h"

#include "gt4r/formats/course/runway.h"
#include "gt4r/formats/db/specdb.h"
#include "gt4r/race/car_pose.h"
#include "gt4r/race/car_spec.h"
#include "gt4r/race/car_visual.h"
#include "gt4r/race/rail_simulation.h"
#include "gt4r/sim/program.h"
#include "gt4r/sim/session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace gt4r;

TEST(drawn_car_rides_its_suspension) {
    Disc* disc = nullptr;
    for (Disc* d : test::reference_discs())
        if (d->info().game == Game::GT4 && sim::Program::load(*d).known()) disc = d;
    if (!disc) SKIP("needs the Gran Turismo 4 disc (GT4R_DISC)");
    gt3r::Volume* vol = &disc->volume();
    db::SpecDb sdb([vol](const std::string& path) -> std::optional<Bytes> {
        const gt3r::Volume::Entry* e = vol->find(path);
        return e ? std::optional<Bytes>(vol->read(*e)) : std::nullopt;
    }, [vol](const std::string& dir) { return vol->list_dir(dir); });
    // The Impreza WRC on Grand Canyon's dirt (bumps of 14 .. 20 mm: its tires leave and meet the road every step or two) and
    // on Tsukuba's tarmac, 15 s each after 10 s.
    for (const char* course : {"grandcanyon", "tsukuba"}) {
        const std::string car = "impreza_wrc_03";
        const auto s = sim::Session::open(*disc, course, std::span<const std::string>(&car, 1));
        const race::CarSpec spec = race::read_car_spec(sdb, car);
        const race::RailLine line(s->ground().road());
        double n = 0, step2 = 0, worst_raise = 0, worst_across = 0, above = 0, loaded = 0;
        float last[4]{};
        for (int i = 0; i < 60 * 25; ++i) {
            race::CarInput in = race::follow_line(line, s->cars()[0], 0, 0.8f);
            s->step_once(std::span<const race::CarInput>(&in, 1));
            if (i < 600) continue;
            const race::CarState& c = s->cars()[0];
            CHECK(c.body_placed);
            const gt3r::render::Vec3 up{c.up.x, c.up.y, c.up.z};
            const gt3r::render::Mat4 m = race::body_matrix(c, spec);
            worst_raise = std::max(worst_raise, double(std::fabs(gt3r::render::dot({m.m[12] - c.position.x, m.m[13] - c.position.y, m.m[14] - c.position.z}, up))));
            const auto& r = s->record(0);
            for (int w = 0; w < 4; ++w) {
                const race::Vec3& o = c.wheels[w].center;
                const float h = gt3r::render::dot({o.x - c.position.x, o.y - c.position.y, o.z - c.position.z}, up);
                if (n > 0) step2 += double(h - last[w]) * (h - last[w]);
                last[w] = h;
                const auto& wh = r.w[size_t(w)];
                const float hx = r.pos.x.host() + wh.hub.x.host(), hz = -(r.pos.y.host() + wh.hub.y.host());
                worst_across = std::max(worst_across, std::hypot(double(o.x - hx), double(o.z - hz)));
                if (c.wheels[w].on_ground) above += double(o.y - wh.ground.host() - wh.bump.host() - r.p.tire_radius[size_t(w >> 1)].host()), ++loaded;
            }
            ++n;
        }
        const double rms = std::sqrt(step2 / (4 * n)), sits = above / loaded;
        std::printf("  %s: the body's raise at most %.4f m; the wheels' height on the body from step to step %.4f m rms; a loaded wheel above its road "
                    "by %.4f m; from its hub across the road at most %.3f m\n",
                    course, worst_raise, rms, sits, worst_across);
        // The body is drawn where the simulation has it (no seat on the wheels); the wheels follow their suspension's travel
        // whether their tires are loaded or not (two rules, one for each, made them jump 2 .. 5 cm a step on dirt: 17 mm rms);
        // a loaded wheel stands on its road, its own bump in it; a wheel stays at its hub.
        CHECK(worst_raise == 0);
        CHECK(rms < (course[0] == 'g' ? 0.012 : 0.003));
        CHECK(std::fabs(sits) < 0.005);
        CHECK(worst_across < 0.1);
    }
}

// Three-wheelers (layout kind 2: physics wheels 0 = front center, 1 = rear left, 2 = rear right) map into the
// body's four wheel slots via RaceCarParamSponsor::vf2 (0x3D6C18: {0, 0, 1, 2}), so visual slots 0, 2 and 3
// sit at front center, rear left and rear right respectively.
TEST(drawn_car_three_wheeler_wheel_slots) {
    Disc* disc = nullptr;
    for (Disc* d : test::reference_discs())
        if (d->info().game == Game::GT4 && sim::Program::load(*d).known()) disc = d;
    if (!disc) SKIP("needs the Gran Turismo 4 disc (GT4R_DISC)");
    for (const char* label : {"patent_motor_wagen_886", "midget_mp5_63"}) {
        const std::string car = label;
        const auto s = sim::Session::open(*disc, "tsukuba", std::span<const std::string>(&car, 1));
        CHECK(s->wheel_layout(0).kind == 2 && s->wheel_layout(0).count == 3);
        race::CarInput in{};
        in.throttle = 1.0f;
        for (int i = 0; i < 60; ++i) s->step_once(std::span<const race::CarInput>(&in, 1));
        const race::CarState& c = s->cars()[0];
        const gt3r::render::Vec3 right{c.right.x, c.right.y, c.right.z};
        const gt3r::render::Vec3 fwd{c.forward.x, c.forward.y, c.forward.z};
        auto lateral = [&](int slot) {
            return gt3r::render::dot({c.wheels[slot].center.x - c.position.x, c.wheels[slot].center.y - c.position.y, c.wheels[slot].center.z - c.position.z}, right);
        };
        auto longitudinal = [&](int slot) {
            return gt3r::render::dot({c.wheels[slot].center.x - c.position.x, c.wheels[slot].center.y - c.position.y, c.wheels[slot].center.z - c.position.z}, fwd);
        };
        // Slot 0: front center; slot 2: rear left (negative lateral); slot 3: rear right (positive lateral).
        CHECK(std::fabs(lateral(0)) < 0.05f && longitudinal(0) > 0.3f);
        CHECK(lateral(2) < -0.3f && longitudinal(2) < -0.3f);
        CHECK(lateral(3) > 0.3f && longitudinal(3) < -0.3f);
        CHECK(std::fabs(lateral(2) + lateral(3)) < 0.05f);
        CHECK(std::fabs(c.wheels[0].spin - c.wheels[1].spin) < 1e-5f);
    }
}

// The ground the shadows lie on is the road under the wheels, a car in the air too: the simulation's ground heights where
// the state gives them, else the highest surface at or below each wheel's center, else the tire's lowest point
// (race::wheel_ground; docs/formats/model.md "A car in a race").
TEST(drawn_car_shadow_stays_on_the_road) {
    // A level road at height 3 (x -10 .. 10, z 0 .. 20) under a bridge at height 9.
    course::Runway road;
    auto quad = [&](float x0, float x1, float z0, float z1, float y) {
        const u16 b = u16(road.vertices.size());
        for (const auto& [x, z] : {std::pair{x0, z0}, std::pair{x1, z0}, std::pair{x1, z1}, std::pair{x0, z1}}) {
            course::Runway::Vertex v;
            v.pos = {x, y, z};
            road.vertices.push_back(v);
        }
        road.triangles.push_back({{b, u16(b + 2), u16(b + 1)}, 0, 0, 0});
        road.triangles.push_back({{b, u16(b + 3), u16(b + 2)}, 0, 0, 0});
    };
    quad(-10, 10, 0, 20, 3);
    quad(-10, 10, 0, 20, 9);
    const float radius[2] = {0.3f, 0.32f};
    // Level, its tires' lowest points 2 m over the road: wheels at x = +-0.8, z = 9 and 11.
    race::CarState s;
    for (int w = 0; w < 4; ++w) {
        s.wheels[w].center = {(w & 1) ? 0.8f : -0.8f, 5 + radius[w / 2], w < 2 ? 11.0f : 9.0f};
        s.wheels[w].on_ground = false;
    }
    gt3r::render::Vec3 g[4];
    race::wheel_ground(s, radius, &road, g);
    for (int w = 0; w < 4; ++w) {
        CHECK(std::fabs(g[w].y - 3) < 1e-4f);
        CHECK(std::fabs(g[w].x - s.wheels[w].center.x) < 1e-5f && std::fabs(g[w].z - s.wheels[w].center.z) < 1e-5f);
    }
    // Without a road (the menus' stage), and off the road's edge: the tires' lowest points.
    race::wheel_ground(s, radius, nullptr, g);
    for (int w = 0; w < 4; ++w) CHECK(std::fabs(g[w].y - 5) < 1e-4f);
    s.wheels[1].center.x = 30;
    race::wheel_ground(s, radius, &road, g);
    CHECK(std::fabs(g[0].y - 3) < 1e-4f && std::fabs(g[1].y - 5) < 1e-4f);
    // The simulation's own ground heights where it gives them (a wheel over the gap keeps its last one), road or none.
    for (int w = 0; w < 4; ++w) s.wheels[w].ground = 2.5f, s.wheels[w].ground_given = true;
    race::wheel_ground(s, radius, &road, g);
    for (int w = 0; w < 4; ++w) CHECK(std::fabs(g[w].y - 2.5f) < 1e-5f);
    race::wheel_ground(s, radius, nullptr, g);
    CHECK(std::fabs(g[1].y - 2.5f) < 1e-5f);
}

// A spinning showroom rim keeps its blur's copies only where some sight line from the eye reaches one of its faces past the
// car's own body (race::rim_hidden): the chase view's own rims, behind the body, are drawn once.
TEST(drawn_car_rim_hidden_behind_its_body) {
    // The rim: its faces at x -0.1 and 0.1 of the wheel's frame, 0.3 across, the wheel at (0.8, 0.3, 0) in the body's frame.
    gt3r::race::RimDisc disc;
    disc.radius = 0.3f, disc.min_x = -0.1f, disc.max_x = 0.1f;
    const gt3r::render::Mat4 rim = gt3r::render::translate({0.8f, 0.3f, 0});
    // A panel of the body across z = -2: x -3 .. 3, y from -1 up to `top`.
    auto panel = [](float top) {
        gt3r::scene::Model m;
        gt3r::scene::Mesh& mesh = m.meshes.emplace_back();
        for (const auto& [x, y] : {std::pair{-3.0f, -1.0f}, std::pair{3.0f, -1.0f}, std::pair{3.0f, top}, std::pair{-3.0f, top}}) {
            gt3r::scene::Vertex v{};
            v.pos[0] = x, v.pos[1] = y, v.pos[2] = -2;
            mesh.vertices.push_back(v);
        }
        mesh.indices = {0, 1, 2, 0, 2, 3};
        gt3r::scene::Primitive pr;
        pr.first_index = 0, pr.index_count = 6;
        mesh.primitives.push_back(pr);
        gt3r::race::Occluder o;
        o.add(m);
        o.build();
        return o;
    };
    const gt3r::race::Occluder whole = panel(3), low = panel(0.4f), none;
    const gt3r::render::Vec3 behind{0, 0.5f, -6}, beside{5, 0.3f, 0};
    CHECK(race::rim_hidden(whole, disc, rim, behind));     // the body between the eye and the whole rim
    CHECK(!race::rim_hidden(whole, disc, rim, beside));    // seen from the side
    CHECK(!race::rim_hidden(low, disc, rim, behind));      // the rim's top over the panel
    CHECK(!race::rim_hidden(none, disc, rim, behind));     // no body: drawn as before
    gt3r::race::RimDisc empty;
    CHECK(!race::rim_hidden(whole, empty, rim, behind));   // no rim measured
}

// What of a body may hide a rim (race::body_cover): not the panels whose picture is cut out over the wheel (the Audi R8's rear,
// the Bentley Speed 8's four), nor glass; a cut-out picture's solid part does.
TEST(drawn_car_rim_seen_through_a_cut_out_panel) {
    gt3r::race::RimDisc disc;
    disc.radius = 0.3f, disc.min_x = -0.1f, disc.max_x = 0.1f;
    const gt3r::render::Mat4 rim = gt3r::render::translate({0.8f, 0.3f, 0});
    // A panel beside the wheel at x = 1.2, y -1 .. 2, z -2 .. 2, over the left (`u0` 0) or the right (0.5) half of a picture whose
    // left half is see-through.
    auto hidden = [&](u32 flags, float u0) {
        gt3r::scene::Model m;
        gt3r::scene::Texture& t = m.textures.emplace_back();
        t.width = t.height = 16;
        std::vector<u32> px(256, 0xFF808080u);
        for (size_t i = 0; i < px.size(); ++i)
            if (i % 16 < 8) px[i] = 0x00808080u;
        t.rgba = px;
        gt3r::scene::Mesh& mesh = m.meshes.emplace_back();
        for (const auto& [a, b] : {std::pair{0.0f, 0.0f}, std::pair{1.0f, 0.0f}, std::pair{1.0f, 1.0f}, std::pair{0.0f, 1.0f}}) {
            gt3r::scene::Vertex v{};
            v.pos[0] = 1.2f, v.pos[1] = -1 + 3 * b, v.pos[2] = -2 + 4 * a;
            v.uv[0] = u0 + 0.05f + 0.4f * a, v.uv[1] = 0.1f + 0.8f * b;
            mesh.vertices.push_back(v);
        }
        mesh.indices = {0, 1, 2, 0, 2, 3};
        gt3r::scene::Primitive pr;
        pr.index_count = 6, pr.texture = 0, pr.flags = flags;
        mesh.primitives.push_back(pr);
        gt3r::race::Occluder o;
        o.add(race::body_cover(m));
        o.build();
        return race::rim_hidden(o, disc, rim, {5, 0.3f, 0});
    };
    CHECK(!hidden(gt3r::scene::kAlphaTest, 0));   // the cut-out
    CHECK(hidden(gt3r::scene::kAlphaTest, 0.5f)); // the picture's solid half
    CHECK(hidden(0, 0));                          // drawn without the test: solid
    CHECK(!hidden(gt3r::scene::kAlphaBlend, 0.5f)); // glass
}

// A wheel is drawn no higher than its tire's top allows: the car file's tire tops (info +0x58 / +0x5C) less R, in the body's
// frame (race::drawn_hub; docs/formats/model.md "Wheels as the game places them"). The AC Cobra's rear squats under power
// until its tires would rise past their arches.
TEST(drawn_car_keeps_its_tires_under_the_arches) {
    Disc* disc = nullptr;
    for (Disc* d : test::reference_discs())
        if (d->info().game == Game::GT4 && sim::Program::load(*d).known()) disc = d;
    if (!disc) SKIP("needs the Gran Turismo 4 disc (GT4R_DISC)");
    gt3r::Volume* vol = &disc->volume();
    db::SpecDb sdb([vol](const std::string& path) -> std::optional<Bytes> {
        const gt3r::Volume::Entry* e = vol->find(path);
        return e ? std::optional<Bytes>(vol->read(*e)) : std::nullopt;
    }, [vol](const std::string& dir) { return vol->list_dir(dir); });
    const std::string car = "ac_427_sc_66";
    const Bytes file = vol->read(*vol->find("car/lod/ac__0014"));
    const car::TireTops tops = car::tire_tops(file, car::CarFile::parse(file));
    CHECK(tops.top[0] > 0.5f && tops.top[0] < 1.0f && tops.top[1] > 0.5f && tops.top[1] < 1.0f);
    race::CarSpec spec = race::read_car_spec(sdb, car);
    for (int a = 0; a < 2; ++a) spec.tire_top[a] = tops.top[a];
    const auto s = sim::Session::open(*disc, "tsukuba", std::span<const std::string>(&car, 1));
    const race::RailLine line(s->ground().road());
    double worst_given = -1, worst_drawn = -1;
    int over = 0;
    for (int i = 0; i < 60 * 20; ++i) {
        race::CarInput in = race::follow_line(line, s->cars()[0], 0, 1.0f);
        s->step_once(std::span<const race::CarInput>(&in, 1));
        const race::CarState& c = s->cars()[0];
        const gt3r::render::Mat4 m = race::body_matrix(c, spec);
        const gt3r::render::Vec3 up{c.up.x, c.up.y, c.up.z}, origin{m.m[12], m.m[13], m.m[14]};
        for (int w = 0; w < 4; ++w) {
            const int a = w / 2;
            const race::Vec3& o = c.wheels[w].center;
            const double given = gt3r::render::dot(gt3r::render::Vec3{o.x, o.y, o.z} - origin, up) + spec.tire_radius[a] - spec.tire_top[a];
            const double drawn = gt3r::render::dot(race::drawn_hub(c, spec, w) - origin, up) + spec.tire_radius[a] - spec.tire_top[a];
            over += given > 0, worst_given = std::max(worst_given, given), worst_drawn = std::max(worst_drawn, drawn);
            // Below its arch a hub is drawn where the simulation has it.
            if (given <= 0) CHECK(std::fabs(drawn - given) < 1e-5);
        }
    }
    std::printf("  tire tops %.4f / %.4f m; a tire's top past its arch in %d wheel-steps, by at most %.4f m; drawn at most %.4f m\n",
                tops.top[0], tops.top[1], over, worst_given, worst_drawn);
    CHECK(over > 0);
    CHECK(worst_drawn < 1e-4);
}
