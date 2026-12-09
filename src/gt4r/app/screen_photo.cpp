// The photo shoot (Photo Travel's sequence "photo_shoot"): the car on a photo location, the
// project photo_shoot's pages over it with the program's three faces drawn (the map, the finder,
// the taken photo), and the photo taken. docs/formats/photo.md.

#include "gt4r/app/app.h"
#include "gt4r/app/menu_cursor.h"
#include "gt4r/app/menu_page_drawer.h"
#include "gt4r/app/menu_pointer.h"
#include "gt4r/app/menu_painter.h"
#include "gt4r/app/photo_exposure.h"
#include "gt4r/app/sixtieths.h"
#include "gt4r/app/photo_faces.h"
#include "gt4r/app/race_world.h"

#include "base/log.h"
#include "gt4r/audio/app_sound.h"
#include "gt4r/formats/course/course_file.h"
#include "gt4r/formats/model/mdls.h"
#include "gt4r/input/key_config.h"
#include "gt4r/menu/photo_natives.h"
#include "gt4r/menu/pointer.h"
#include "gt4r/menu/project.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/menu/runtime_internal.h"
#include "gt4r/race/picture_settings.h"
#include "input/input_manager.h"
#include "race/occluder.h"
#include "render/gpu_model.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <optional>

namespace gt4r {

namespace {

namespace render = gt3r::render;
using RVec = render::Vec3;

constexpr float kPi = 3.14159274f;
constexpr int kSlotPhoto = 51; // the location's block (CRPM)

class PhotoScreen : public Screen {
public:
    PhotoScreen(App& app, menu::Runtime& menus, const menu::RaceRequest& request) : app_(app), rt_(menus), drawer_(app), faces_(app) {
        try {
            set_up(request);
        } catch (const std::exception& e) {
            error_ = e.what();
            LOG_WARN("Photo shoot: %s", e.what());
        }
    }
    ~PhotoScreen() override {
        rt_.photo.reset();
        rt_.photo_picture.reset();
        menu::text_measure().measure = measure_before_;
        if (sound_hooked_) rt_.on_sound = sound_before_;
        if (rumbling_) app_.input().set_rumble(0, {});
    }

    void update(App& app, double dt) override {
        const MenuInput& m = app.menu();
        if (!error_.empty()) {
            if (m.pressed(PadButton::Cross) || m.pressed(PadButton::Triangle)) leave();
            return;
        }
        if (m.held(PadButton::Select) && m.pressed(PadButton::Start)) return leave();
        try {
            time_ += dt;
            const int steps = take_sixtieths(time_);
            send_keys(m);
            pointer_frame(app);
            if (steps > 0) apply_touch();
            menu::Runtime::Pad pad = menu_runtime_pad(app.menu_pad());
            pad.buttons |= touch_buttons_;
            pad.sticks[2] = std::clamp(pad.sticks[2] + touch_stick_[0], -1.0f, 1.0f);
            pad.sticks[3] = std::clamp(pad.sticks[3] + touch_stick_[1], -1.0f, 1.0f);
            for (int i = 0; i < steps; ++i) {
                menu::Runtime::Pad now = pad;
                if (i == 0 && tap_cross_) now.buttons |= menu::Runtime::Pad::kCross;
                rt_.set_pad(now);
                step();
                rt_.update();
                cursor_.step(rt_);
            }
            if (steps > 0) {
                tap_cross_ = false;
                if (rt_.photo) rt_.photo->touch_at.reset(), rt_.photo->touch_heading.reset(), rt_.photo->touch_length.reset();
            }
            rumble(app, dt);
            if (rt_.finished()) {
                menu::photo_day(rt_, rt_.photo ? rt_.photo->course : std::string());
                app.pop();
            }
        } catch (const std::exception& e) {
            rt_.note(std::string("stopped: ") + e.what());
            LOG_WARN("Photo shoot: %s", e.what());
        }
    }

    bool follows_aspect() const override { return true; }
    gt3r::TouchLayout touch_layout() const override { return gt3r::TouchLayout::Menu; }
    bool takes_touch(float x, float y) const override { return hold_at(x, y).kind != Hold::None || map_live(x, y); }

    // A finger or the mouse's left button (ours; docs/formats/photo.md "Touch"): held on a round button, on the finder, or on the map
    // while the car or the camera is moved, this screen takes it; anything else is the pages' (app/menu_pointer.h).
    void on_event(App&, const SDL_Event& e) override {
        float x = 0, y = 0;
        bool down = false, up = false, mouse = false;
        SDL_FingerID id = 0;
        switch (e.type) {
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            if (e.tfinger.touchID == SDL_MOUSE_TOUCHID) return;
            x = e.tfinger.x, y = e.tfinger.y, id = e.tfinger.fingerID;
            down = e.type == SDL_EVENT_FINGER_DOWN, up = e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.which == SDL_TOUCH_MOUSEID || e.button.button != SDL_BUTTON_LEFT) return;
            x = e.button.x, y = e.button.y, mouse = true;
            down = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN, up = !down;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (e.motion.which == SDL_TOUCH_MOUSEID) return;
            x = e.motion.x, y = e.motion.y, mouse = true;
            break;
        default: return;
        }
        if (!mouse && pinch_event(id, x, y, down, up || e.type == SDL_EVENT_FINGER_UP || e.type == SDL_EVENT_FINGER_CANCELED)) return;
        Finger& f = finger_;
        if (down) {
            if (f.down || f.up || pinch_.n) return; // (one at a time)
            const HoldAt h = hold_at(x, y);
            if (h.kind == Hold::None) return;
            f = {};
            f.down = f.fresh = true, f.mouse = mouse, f.id = id, f.hold = h.kind, f.button = h.button;
            f.x0 = f.x = x, f.y0 = f.y = y;
            claim_down_ = {x, y};
            return;
        }
        if (!f.down || f.mouse != mouse || (!mouse && id != f.id)) return;
        f.x = x, f.y = y;
        if (std::hypot(x - f.x0, y - f.y0) > kTapSlop) f.moved = true;
        if (up) f.down = false, f.up = true, claim_up_ = {x, y};
    }

    void render(App&, Ui& ui) override {
        ui.fill(0, 0, ui.width(), Ui::kHeight, {0, 0, 0});
        if (!error_.empty()) {
            ui.text_center(Ui::kHeight / 2 - 10, "The photo shoot could not start: " + error_, colors::kBad);
            ui.footer("{Cross}: back");
            return;
        }
        if (rt_.photo && rt_.photo->rendering) expose(ui);
        const float scale = float(Ui::kHeight) / 480.0f, x = (ui.width() - 640 * scale) / 2;
        ui_ = &ui;
        map_rect_ = finder_rect_ = {};
        boxes_.clear(), drawer_.boxes = &boxes_, page_x_ = x, page_scale_ = scale;
        const menu::TransitionPicture tp = menu::transition_picture(rt_.vm().attribute(rt_.context(), "transition"));
        drawer_.menu_frame = rt_.frame();
        drawer_.tip_hold = (rt_.pad().buttons & menu::Runtime::Pad::kL3) != 0;
        for (const auto& page : rt_.open_pages())
            if (menu::Project* project = rt_.project_of(*page)) drawer_.draw(*project, *page, x, 0, scale, 0, {}, tp.page_opacity);
        drawer_.boxes = nullptr;
        // The round buttons as drawn (the camera's modes, held with the stick: docs/formats/photo.md "The modes"; the shutter, held
        // and let go).
        round_.clear();
        const menu::LiveWidget* page = rt_.current_page();
        on_shoot_page_ = page && page->name == "ShootRoot";
        for (const menu::DrawnBox& b : boxes_)
            if (b.widget && b.widget->is("Button") && b.box.w > 0 && b.box.h > 0)
                for (const char* n : {"Pan", "Roll", "Orbit", "Move", "Climb", "Shoot"})
                    if (b.widget->name == n) round_.push_back({{x + b.box.x * scale, b.box.y * scale, b.box.w * scale, b.box.h * scale}, b.widget});
        cursor_.draw(rt_, drawer_, x, scale);
        if (const float cover = rt_.fade_cover(); cover > 0) ui.fill(x, 0, 640 * scale, 480 * scale, Color{0, 0, 0, u8(std::clamp(cover, 0.0f, 1.0f) * 255.0f)});
        ui_ = nullptr;
    }

private:
    void set_up(const menu::RaceRequest& q) {
        std::string course = q.course;
        const std::optional<Bytes> file = app_.vfs()->read("crs/" + course);
        if (!file) throw FormatError("There is no course file crs/" + course + ".");
        const ByteSpan section = course::CourseFile::parse(*file).section(*file, kSlotPhoto);
        if (section.empty()) throw FormatError("This place has no photo location.");
        const photo::PhotoCourse place = photo::PhotoCourse::parse(section);
        WorldSetup ws;
        ws.course = course;
        WorldEntry e;
        e.label = q.car, e.paint = u32(std::max(0, q.paint));
        if (q.garage_slot >= 0) {
            e.equipment = menu::race_equipment(rt_.game(), q.garage_slot);
            e.condition = menu::race_condition(rt_.game(), q.garage_slot);
        }
        ws.entries.push_back(e);
        ws.own_hold = true;
        ws.showroom_cars = true;
        ws.options = rt_.game().options;
        world_ = std::make_unique<RaceWorld>(app_, ws);
        world_->quiet();
        const course::Runway* road = &world_->course().road();
        auto shoot = std::make_shared<menu::PhotoShoot>(place, [road](float x, float z, float from, float& y) { return road->height_at(x, z, from, y); });
        shoot->course = course, shoot->car_label = q.car;
        shoot->apertures = menu::photo_apertures(rt_);
        rt_.photo = shoot;
        rt_.photo_picture = std::make_shared<menu::PhotoPicture>();
        stand_car();
        // The map's model set.
        if (place.map_offset) try {
                mdls::Options o;
                const gt3r::scene::Model m = mdls::build_model(section.subspan(place.map_offset), o, course + "/map");
                map_ = std::make_unique<render::GpuModel>(*app_.gpu(), m);
            } catch (const std::exception& ex) {
                LOG_WARN("Photo map: %s", ex.what());
            }
        map_view_ = std::make_unique<render::View3D>(*app_.gpu());
        faces_.picture = [this]() { return rt_.photo_picture && !(rt_.photo && rt_.photo->rendering) ? rt_.photo_picture.get() : nullptr; };
        drawer_.draw_live = [this](const menu::LiveWidget& face, menu::Project*, const std::string&, const menu::Rect& at, const SDL_FRect& dst, float opacity) {
            if (face.is("PhotoViewFace")) draw_finder(dst);
            else if (face.is("PhotoMapWindow")) draw_map(dst);
            else if (face.is("PhotoRenderFace")) faces_.draw(at, dst, opacity);
        };
        measure_before_ = menu::text_measure().measure;
        menu::text_measure().measure = [this](const menu::LiveWidget& face, float& w, float& h) { drawer_.measure(face, w, h); };
        // The camera's feel (ours): its sounds as they play.
        sound_before_ = rt_.on_sound, sound_hooked_ = true;
        rt_.on_sound = [this](const menu::SoundCall& call) {
            if (sound_before_) sound_before_(call);
            heard(call);
        };
        rt_.game().next_sequence.clear();
        rt_.start_project("photo_shoot");
    }

    void leave() {
        // (Select and Start, or a shoot that could not start: the menus go on where they came from.)
        menu::GameState& g = rt_.game();
        if (g.next_menu_project.empty()) g.next_menu_project = g.major_menu_project.empty() ? std::string("gtmode") : g.major_menu_project;
        g.next_menu_arg = g.major_menu_page;
        g.next_sequence = "menu";
        rt_.finish();
        app_.pop();
    }

    void send_keys(const MenuInput& m) {
        static const std::pair<PadButton, menu::Key> keys[] = {
            {PadButton::Cross, menu::Key::Accept}, {PadButton::Triangle, menu::Key::Cancel}, {PadButton::Start, menu::Key::Start}, {PadButton::Select, menu::Key::Select},
            {PadButton::L1, menu::Key::L1},        {PadButton::R1, menu::Key::R1},           {PadButton::L2, menu::Key::L2},       {PadButton::R2, menu::Key::R2},
            {PadButton::Square, menu::Key::Cancel},
        };
        // (The photo page's own modes take the directions: the page's script keeps them from the focus.)
        const bool map_mode = rt_.photo && rt_.photo->mode != photo::Mode::None && rt_.photo->mode != photo::Mode::MapZoom;
        send_menu_directions(rt_, m, !map_mode);
        for (const auto& [button, key] : keys)
            if (m.pressed(button)) rt_.key(key);
    }

    // The car where the shoot has it.
    void stand_car() {
        menu::PhotoShoot& s = *rt_.photo;
        world_->stand_car(0, s.camera.car.x, s.camera.car.z, s.camera.car_heading * kPi / 180.0f);
        const auto cars = world_->cars();
        cars_.assign(cars.begin(), cars.end());
        if (cars_.empty()) return;
        stood_ = {s.camera.car.x, s.camera.car.z, s.camera.car_heading};
        photo::CarBox& box = s.camera.car_box;
        const race::CarVisual& v = world_->visual(0);
        const render::Mat4 body = v.body_matrix(cars_[0]);
        box.at = body.transform_point({0, 0, 0});
        box.right = body.transform_point({1, 0, 0}) - box.at, box.up = body.transform_point({0, 1, 0}) - box.at;
        box.forward = body.transform_point({0, 0, -1}) - box.at;
        box.front = -v.bounds_min().z, box.rear = v.bounds_max().z;
        box.width = v.bounds_max().x - v.bounds_min().x, box.height = v.bounds_max().y;
    }

    void step() {
        menu::PhotoShoot& s = *rt_.photo;
        menu::step_photo_map(rt_, s);
        const std::array<float, 3> at{s.camera.car.x, s.camera.car.z, s.camera.car_heading};
        if (at != stood_) stand_car();
        if (!cars_.empty())
            for (int w = 0; w < 2; ++w) cars_[0].wheels[w].steer = s.wheel_angle * kPi / 180.0f;
        // The preview page opens: the photo is taken (the render face's making, 0x19B558); closed: it is gone.
        const bool preview = menu::photo_render_face(rt_) != nullptr;
        if (preview && !preview_) begin_exposure();
        if (!preview && preview_) s.rendering = false, rt_.photo_picture = std::make_shared<menu::PhotoPicture>();
        preview_ = preview;
        s.depth_at_middle = middle_depth();
    }

    // What the finder's middle shows, metres along the camera's axis: the car or the scenery.
    float middle_depth() const {
        const photo::PhotoCamera& c = rt_.photo->camera;
        const render::Mat4 v = c.view();
        const RVec ahead{-v.at(2, 0), -v.at(2, 1), -v.at(2, 2)};
        float near = 0, far = 500;
        const gt3r::race::Occluder& o = world_->course().occluder();
        if (!o.empty() && o.segment_blocked(c.eye, c.eye + ahead * far)) {
            for (int i = 0; i < 24; ++i) {
                const float mid = (near + far) * 0.5f;
                (o.segment_blocked(c.eye, c.eye + ahead * mid) ? far : near) = mid;
            }
        }
        // The car's box on the way.
        const photo::CarBox& b = c.car_box;
        const RVec d = c.eye - b.at;
        float t0 = 0, t1 = far;
        auto slab = [&](const RVec& axis, float lo, float hi) {
            const float p = render::dot(d, axis), q = render::dot(ahead, axis);
            if (std::fabs(q) < 1e-5f) {
                if (p < lo || p > hi) t1 = -1;
                return;
            }
            float a = (lo - p) / q, e = (hi - p) / q;
            if (a > e) std::swap(a, e);
            t0 = std::max(t0, a), t1 = std::min(t1, e);
        };
        slab(b.right, -b.width * 0.5f, b.width * 0.5f), slab(b.up, 0, b.height), slab(b.forward, -b.rear, b.front);
        return t0 <= t1 && t1 > 0 ? std::max(t0, 0.1f) : far;
    }

    // The projection's scales for the angle of view: over the picture's height when it is wide, its width when it is tall (0x371F88).
    static float picture_ratio(const menu::PhotoShoot& s) { return s.stand ? 1.0f / s.aspect.ratio : s.aspect.ratio; }
    static std::array<float, 2> scales(const menu::PhotoShoot& s) {
        const float ratio = picture_ratio(s), cot = 1.0f / std::tan(s.camera.angle * 0.5f * kPi / 180.0f);
        return {ratio >= 1 ? cot / ratio : cot, ratio >= 1 ? cot : cot * ratio};
    }
    race::ViewPose pose(const menu::PhotoShoot& s) const {
        race::ViewPose p;
        p.eye = s.camera.eye, p.view = s.camera.view();
        // (ViewPose's angle is across a 4:3 picture's width, a narrower picture keeping that width: a square or upright photo's
        // height is 1 / py over its width's ratio)
        const float py = scales(s)[1], ratio = picture_ratio(s);
        p.fov = 2 * std::atan(ratio >= 4.0f / 3.0f ? 1.0f / (py * 0.75f) : ratio / py);
        // Its near plane by its angle, taken no narrower than 45 degrees (CameraPhotoBase::vf12 0x400CB8).
        p.near = race::lens_near(std::max(s.camera.angle, 45.0f) * kPi / 180.0f);
        return p;
    }
    // The car's nearest point before the camera, metres; and whether any of its box is in the picture.
    bool car_in_view(const menu::PhotoShoot& s, float& nearest) const {
        const photo::CarBox& b = s.camera.car_box;
        const render::Mat4 v = s.camera.view();
        const auto [px, py] = scales(s);
        nearest = 1e9f;
        int out[5] = {};
        for (int i = 0; i < 8; ++i) {
            const RVec p = b.at + b.right * ((i & 1 ? 0.5f : -0.5f) * b.width) + b.up * (i & 2 ? b.height : 0.0f) + b.forward * (i & 4 ? b.front : -b.rear);
            const RVec e = v.transform_point(p);
            const float w = -e.z;
            nearest = std::min(nearest, w);
            out[0] += e.x * px < -w, out[1] += e.x * px > w, out[2] += e.y * py < -w, out[3] += e.y * py > w, out[4] += w <= 0;
        }
        for (int n : out)
            if (n == 8) return false;
        return true;
    }
    // The focus and the f-number of a picture: on the car unless the focus is set; a picture without the car is sharp.
    struct Focus {
        float distance = 10, f_number = 500;
    };
    Focus focus(const menu::PhotoShoot& s) const {
        Focus f;
        float nearest = 0;
        if (!car_in_view(s, nearest)) return f;
        f.f_number = s.camera.lens.f_number();
        f.distance = s.camera.lens.focus > 0 ? s.camera.lens.focus : std::max(photo::auto_focus(std::max(nearest, 0.1f), f.f_number, scales(s)[1]), 1.0f);
        return f;
    }

    // The finder (PhotoViewFace, 0x1BD438): the scene through the lens, its filters and vignette.
    void draw_finder(const SDL_FRect& dst) {
        finder_rect_ = dst;
        if (!ui_ || !world_ || dst.w <= 1 || dst.h <= 1 || !rt_.photo) return;
        menu::PhotoShoot& s = *rt_.photo;
        SDL_Renderer* r = ui_->renderer();
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderFillRect(r, &dst);
        if (s.mode == photo::Mode::Camera && !s.camera.camera_allowed()) return; // (the page's View is insensitive then)
        RaceWorld::Lens lens;
        const Focus f = focus(s);
        float nearest = 0;
        const bool car = car_in_view(s, nearest);
        lens.dof.on = true;
        lens.dof.f_number = car ? f.f_number : 200.0f, lens.dof.focal_mm = 35, lens.dof.focus = car ? f.distance : 10.0f;
        lens.dof.far = world_->course().far_clip();
        lens.photo_lists = false; // (Photo Travel's finder: the race view's lists, mPhotoViewFace::vf71)
        lens.photo_map = false;
        world_->set_lens(lens);
        const photo::Correction c = s.correction();
        // (0x3C7BD0: the correction's levels at most 255.)
        gt3r::render::DrawOptions::PostGrade g = race::correction_grade(c.gamma, c.black, c.white, c.saturation, 255);
        g.on = !c.plain();
        world_->set_grade(g);
        world_->render(*ui_, dst, cars_, pose(s), 0, -1);
        world_->set_lens(std::nullopt);
        world_->set_grade({});
        draw_vignette(r, dst, course_vignette());
        draw_vignette(r, dst, photo::vignette(s.filters));
        if (s.mode == photo::Mode::Car || s.camera.inside_car()) draw_car_box(r, dst, s);
    }

    // The course's vignette, as the replays' picture has it.
    photo::Vignette course_vignette() const {
        const gt3r::race::SunParams& env = world_->course().env();
        if (!env.vignette) return {};
        return {env.vignette_outer_rgba[3], env.vignette_inner, env.vignette_outer};
    }
    // The vignette over a picture: a grid of quads, each corner its own darkness.
    void draw_vignette(SDL_Renderer* r, const SDL_FRect& dst, const photo::Vignette& f) {
        if (f.strength <= 0) return;
        constexpr int kX = 16, kY = 12;
        std::vector<SDL_Vertex> v;
        std::vector<int> index;
        for (int y = 0; y <= kY; ++y)
            for (int x = 0; x <= kX; ++x) {
                const float u = float(x) / kX, w = float(y) / kY;
                SDL_Vertex p{};
                p.position = {dst.x + dst.w * u, dst.y + dst.h * w};
                p.color = {0, 0, 0, f.alpha(u * 2 - 1, w * 2 - 1)};
                v.push_back(p);
            }
        for (int y = 0; y < kY; ++y)
            for (int x = 0; x < kX; ++x) {
                const int a = y * (kX + 1) + x;
                for (int i : {a, a + 1, a + kX + 1, a + 1, a + kX + 2, a + kX + 1}) index.push_back(i);
            }
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), index.data(), int(index.size()));
    }

    // The car's box, drawn while it is moved or the camera stands in it (0x3C73C0): yellow-gray lines.
    void draw_car_box(SDL_Renderer* r, const SDL_FRect& dst, const menu::PhotoShoot& s) {
        const photo::CarBox& b = s.camera.car_box;
        const render::Mat4 v = s.camera.view();
        const auto [px, py] = scales(s);
        auto eye = [&](int i) {
            return v.transform_point(b.at + b.right * ((i & 1 ? 0.5f : -0.5f) * b.width) + b.up * (i & 2 ? b.height : 0.0f) + b.forward * (i & 4 ? b.front : -b.rear));
        };
        SDL_Rect clip_before{};
        const bool had = SDL_GetRenderClipRect(r, &clip_before) && clip_before.w > 0;
        const SDL_Rect clip{int(dst.x), int(dst.y), int(dst.w), int(dst.h)};
        SDL_SetRenderClipRect(r, &clip);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_ADD);
        SDL_SetRenderDrawColor(r, 204, 204, 128, 255);
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 3; ++k) {
                const int j = i ^ (1 << k);
                if (j < i) continue;
                RVec p = eye(i), q = eye(j);
                constexpr float kNear = -0.1f;
                if (p.z > kNear && q.z > kNear) continue;
                if (p.z > kNear) std::swap(p, q);
                if (q.z > kNear) q = p + (q - p) * ((kNear - p.z) / (q.z - p.z));
                auto on = [&](const RVec& e) { return SDL_FPoint{dst.x + dst.w * 0.5f * (1 + e.x * px / -e.z), dst.y + dst.h * 0.5f * (1 - e.y * py / -e.z)}; };
                const SDL_FPoint a = on(p), c = on(q);
                SDL_RenderLine(r, a.x, a.y, c.x, c.y);
            }
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_SetRenderClipRect(r, had ? &clip_before : nullptr);
    }

    // The map (PhotoMapWindow, 0x194AD0): the location's model from above, the places the camera and the car may take, the view.
    void draw_map(const SDL_FRect& dst) {
        map_rect_ = dst;
        if (!ui_ || dst.w <= 1 || dst.h <= 1 || !rt_.photo) return;
        menu::PhotoShoot& s = *rt_.photo;
        photo::PhotoCamera& c = s.camera;
        SDL_Renderer* r = ui_->renderer();
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderFillRect(r, &dst);
        const float length = std::max(c.base_length, 1.0f), across = c.span_x();
        if (map_) {
            render::Mat4 proj;
            proj.m.fill(0);
            // x across, z down the window, every height on one plane.
            proj.at(0, 0) = 2 / across, proj.at(0, 3) = -2 * c.center_x / across;
            proj.at(1, 2) = -2 / length, proj.at(1, 3) = 2 * c.center_z / length;
            proj.at(2, 3) = 0.5f, proj.at(3, 3) = 1;
            render::DrawOptions o;
            for (float& k : o.clear) k = 0;
            o.clear[3] = 1;
            o.lod = 0;
            o.repeated = true;
            items_.clear();
            items_.push_back({map_.get(), render::Mat4::identity(), 0});
            items_.back().in_order = true;
            items_.back().background = true;
            map_view_->draw(r, dst, render::Mat4::identity(), proj, {c.center_x, 100, c.center_z}, items_, o);
        }
        const float kx = dst.w / c.window_w(), ky = dst.h / c.window_h();
        auto on = [&](float x, float z) { return SDL_FPoint{dst.x + c.map_x(x) * kx, dst.y + c.map_y(z) * ky}; };
        SDL_Rect clip_before{};
        const bool had = SDL_GetRenderClipRect(r, &clip_before) && clip_before.w > 0;
        const SDL_Rect clip{int(dst.x), int(dst.y), int(dst.w), int(dst.h)};
        SDL_SetRenderClipRect(r, &clip);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        // The cells; of the camera's, where the car may stand, blinking while it is moved (the colors: 0x618A98, 0x618AB8).
        const photo::PhotoCourse& p = c.course();
        int at = c.cell;
        if (s.mode == photo::Mode::Camera) at = c.camera_allowed() ? pointed_cell(c) : -1;
        for (size_t i = 0; i < p.cells.size(); ++i) {
            const photo::Cell& cell = p.cells[i];
            const bool here = int(i) == at;
            if (here)
                for (u16 k : cell.car_shapes) {
                    float rgba[4] = {0.845f, 0.196f, 0.1333f, 0.43f};
                    if (s.mode == photo::Mode::Car) {
                        const float b = std::max((s.blink - 0.5f) * 2, 0.0f), t = std::min(b * b, 1.0f);
                        for (float& v : rgba) v = std::min(v + (1 - v) * t, 1.0f);
                    }
                    if (k < p.shapes.size()) fill_shape(r, p.shapes[k], on, clip, rgba);
                }
            if (!cell.spot) {
                const float rgba[2][4] = {{0.196f, 0.3921f, 0.8313f, 0.3f}, {0.3921f, 0.549f, 0.7843f, 0.3f}};
                fill_shape(r, p.shapes[size_t(cell.shape)], on, clip, rgba[here]);
            }
        }
        // The view: a wedge from the camera as wide as the picture; its limits.
        if (s.mode != photo::Mode::Camera) {
            const float ratio = picture_ratio(s), wide = c.angle / (ratio >= 1 ? 1.0f / ratio : 1.0f), reach = 2 * c.most_length();
            auto ray = [&](float deg) {
                const float a = deg * kPi / 180.0f;
                return on(c.eye.x + reach * std::cos(a), c.eye.z + reach * std::sin(a));
            };
            SDL_Vertex v[3] = {};
            const SDL_FPoint corners[3] = {on(c.eye.x, c.eye.z), ray(c.yaw - 90 - wide * 0.5f), ray(c.yaw - 90 + wide * 0.5f)};
            for (int i = 0; i < 3; ++i) v[i].position = corners[i], v[i].color = {1, 1, 1, float(0x23) / 128.0f};
            SDL_RenderGeometry(r, nullptr, v, 3, nullptr, 0);
            if (c.limited) {
                SDL_SetRenderDrawColor(r, 255, 255, 255, u8(255.0f * float(0x50) / 128.0f));
                for (float deg : {c.least, c.greatest}) {
                    const SDL_FPoint e = ray(deg - 90);
                    SDL_RenderLine(r, corners[0].x, corners[0].y, e.x, e.y);
                }
            }
        }
        SDL_SetRenderClipRect(r, had ? &clip_before : nullptr);
    }
    static int pointed_cell(const photo::PhotoCamera& c) {
        photo::Vec2 p = c.pointer();
        return c.course().cell_at(p, 0.5f);
    }

    // A shape's inside (a point with an odd number of outlines round it), a row of the screen at a time.
    template <class On>
    void fill_shape(SDL_Renderer* r, const photo::Shape& shape, const On& on, const SDL_Rect& clip, const float rgba[4]) {
        rects_.clear();
        std::vector<std::vector<SDL_FPoint>> lines;
        float top = 1e9f, bottom = -1e9f;
        for (const auto& o : shape.outlines) {
            std::vector<SDL_FPoint> l;
            for (const photo::Vec2& p : o) l.push_back(on(p.x, p.z)), top = std::min(top, l.back().y), bottom = std::max(bottom, l.back().y);
            lines.push_back(std::move(l));
        }
        std::vector<float> cuts;
        for (int y = std::max(clip.y, int(std::floor(top))); y < std::min(clip.y + clip.h, int(std::ceil(bottom)) + 1); ++y) {
            const float at = float(y) + 0.5f;
            cuts.clear();
            for (const auto& l : lines)
                for (size_t i = 0, j = l.size() - 1; i < l.size(); j = i++) {
                    const SDL_FPoint &a = l[j], &b = l[i];
                    if ((a.y <= at) == (b.y <= at)) continue;
                    cuts.push_back(a.x + (b.x - a.x) * (at - a.y) / (b.y - a.y));
                }
            std::sort(cuts.begin(), cuts.end());
            for (size_t i = 0; i + 1 < cuts.size(); i += 2) rects_.push_back({cuts[i], float(y), cuts[i + 1] - cuts[i], 1});
        }
        SDL_SetRenderDrawColorFloat(r, rgba[0], rgba[1], rgba[2], rgba[3]);
        if (!rects_.empty()) SDL_RenderFillRects(r, rects_.data(), int(rects_.size()));
    }

    // ----- the photo: 32 pictures through the lens' points, added up (0x333A00)

    void begin_exposure() {
        menu::PhotoShoot& s = *rt_.photo;
        s.rendering = true;
        const bool stand = s.stand;
        const int w = s.aspect.w * photo::kTiles, h = s.aspect.h * photo::kTiles;
        exposure_.begin(stand ? h : w, stand ? w : h, s.correction(), {course_vignette(), photo::vignette(s.filters)});
        samples_ = photo::samples(photo::kSamples);
        rt_.photo_picture = std::make_shared<menu::PhotoPicture>();
    }

    void expose(Ui& ui) {
        menu::PhotoShoot& s = *rt_.photo;
        const photo::Sample& sample = samples_[size_t(exposure_.sample())];
        const auto [px, py] = scales(s);
        const Focus f = focus(s);
        const photo::LensShift shift = photo::lens_shift(sample, f.distance, f.f_number, 32, picture_ratio(s), px, py, exposure_.width(), exposure_.height());
        const bool shot = exposure_.shoot(ui, [&](Ui& u, const SDL_FRect& all) {
            RaceWorld::Lens lens;
            lens.shear_x = shift.shear_x, lens.shear_y = shift.shear_y;
            world_->set_lens(lens);
            world_->set_grade({});
            race::ViewPose p = pose(s);
            p.view = render::translate({shift.move_x, shift.move_y, 0}) * p.view;
            const RVec right{p.view.at(0, 0), p.view.at(0, 1), p.view.at(0, 2)}, up{p.view.at(1, 0), p.view.at(1, 1), p.view.at(1, 2)};
            p.eye = p.eye - right * shift.move_x - up * shift.move_y;
            world_->render(u, all, cars_, p, 0, -1);
            world_->set_lens(std::nullopt);
        });
        if (!shot) {
            exposure_.cancel();
            s.rendering = false;
            return;
        }
        if (exposure_.done()) {
            s.rendering = false;
            rt_.photo_picture = exposure_.develop(photo::jpeg_quality(rt_.game().option_text("photo_quality")), focus_record(s));
        }
    }

    // Where the car is in the picture (0x3785D0): a box round it, a little longer and taller, in -1 .. 1.
    std::optional<menu::JpegPicture::Focus> focus_record(const menu::PhotoShoot& s) const {
        const photo::CarBox& b = s.camera.car_box;
        const render::Mat4 v = s.camera.view();
        const auto [px, py] = scales(s);
        float x0 = 10, x1 = -10, y0 = 10, y1 = -10;
        for (int i = 0; i < 8; ++i) {
            const RVec e = v.transform_point(b.at + b.right * ((i & 1 ? 0.5f : -0.5f) * b.width) + b.up * (b.height * (i & 2 ? 1.4f : -0.15f)) +
                                             b.forward * (i & 4 ? b.front * 1.6f : -b.rear));
            const float w = -e.z;
            float x = e.x * px, y = e.y * py;
            if (w < 0.001f) x = x < 0 ? -1.0f : x > 0 ? 1.0f : x, y = y < 0 ? -1.0f : y > 0 ? 1.0f : y;
            else x /= w, y /= w;
            x = std::clamp(x, -10.0f, 10.0f), y = std::clamp(y, -10.0f, 10.0f);
            x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        }
        auto outside = [](float lo, float hi) { return hi <= -1 || 1 <= lo; };
        if (outside(x0, x1) || outside(y0, y1)) return std::nullopt;
        menu::JpegPicture::Focus f;
        f.x0 = std::max(x0, -1.0f), f.x1 = std::min(x1, 1.0f), f.y0 = std::max(y0, -1.0f), f.y1 = std::min(y1, 1.0f);
        f.x = (f.x0 + f.x1) * 0.5f, f.y = (f.y0 + f.y1) * 0.5f;
        return f;
    }

    // ----- touch and the mouse (ours)

    static constexpr float kTapSlop = 8;  // UI units a tap may move
    static constexpr float kReach = 72;   // UI units from where a hold started to the stick's full way
    static constexpr float kCarReach = 28; // map pixels round the car's mark a drag of the car starts in
    enum class Hold { None, Button, Finder, Map };
    struct HoldAt {
        Hold kind = Hold::None;
        const menu::LiveWidget* button = nullptr;
    };
    struct Finger {
        bool down = false, up = false, fresh = false, moved = false, mouse = false, car_move = false;
        SDL_FingerID id = 0;
        Hold hold = Hold::None;
        const menu::LiveWidget* button = nullptr;
        float x0 = 0, y0 = 0, x = 0, y = 0;
    };
    struct Round {
        SDL_FRect at;
        const menu::LiveWidget* widget;
    };
    static bool inside(const SDL_FRect& r, float x, float y) { return r.w > 1 && r.h > 1 && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }

    // What a press at (x, y), UI units, would hold: none off the photo page, in a dialog, or while the photo is taken.
    HoldAt hold_at(float x, float y) const {
        if (!error_.empty() || !rt_.photo || !on_shoot_page_ || rt_.photo->rendering) return {};
        for (const Round& r : round_)
            if (inside(r.at, x, y)) return {Hold::Button, r.widget};
        const photo::Mode m = rt_.photo->mode;
        if ((m == photo::Mode::Car || m == photo::Mode::Camera) && inside(map_rect_, x, y)) return {Hold::Map, nullptr};
        if (m == photo::Mode::None && inside(finder_rect_, x, y)) return {Hold::Finder, nullptr};
        return {};
    }

    // A press on the map, wherever the map is up (the pinch).
    bool map_live(float x, float y) const {
        return error_.empty() && rt_.photo && on_shoot_page_ && !rt_.photo->rendering && inside(map_rect_, x, y);
    }

    // Two fingers on the map: the length it shows over the fingers' spread, the map's own fingers given up. True when the event was
    // the pinch's.
    bool pinch_event(SDL_FingerID id, float x, float y, bool down, bool up) {
        Pinch& p = pinch_;
        int i = p.n > 0 && p.id[0] == id ? 0 : p.n > 1 && p.id[1] == id ? 1 : -1;
        if (down) {
            if (i >= 0 || p.n >= 2 || !map_live(x, y)) return false;
            if (p.n == 1 && !p.live) return false; // (a finger let go of the map's pair still down)
            i = p.n++;
            p.id[i] = id, p.x[i] = x, p.y[i] = y;
            if (i == 0) {
                p.x0 = x, p.y0 = y, p.live = true;
                return false; // (one finger: the map's or the pages')
            }
            p.on = true;
            p.d0 = std::max(std::hypot(p.x[1] - p.x[0], p.y[1] - p.y[0]), 1.0f);
            p.length0 = rt_.photo->camera.base_length;
            if (finger_.down) finger_ = {}; // (no tap, no let go: the pinch is not a move)
            claim_down_ = {p.x0, p.y0};
            return true;
        }
        if (i < 0) return false;
        p.x[i] = x, p.y[i] = y;
        if (p.on && p.n == 2 && rt_.photo) {
            const float d = std::max(std::hypot(p.x[1] - p.x[0], p.y[1] - p.y[0]), 1.0f);
            rt_.photo->touch_length = p.length0 * p.d0 / d;
        }
        const bool was_on = p.on;
        if (up) {
            if (was_on) claim_up_ = {x, y};
            if (i == 0) p.id[0] = p.id[1], p.x[0] = p.x[1], p.y[0] = p.y[1];
            if (--p.n == 0) p = {};
            else p.live = false;
        }
        return was_on;
    }

    // The pages' share of the mouse and fingers: what this screen held is not theirs.
    void pointer_frame(App& app) {
        using Kind = gt3r::PointerInput::Action::Kind;
        auto near = [](const SDL_FPoint& p, float x, float y) { return std::fabs(p.x - x) < 0.5f && std::fabs(p.y - y) < 0.5f; };
        std::vector<gt3r::PointerInput::Action> pages;
        for (const gt3r::PointerInput::Action& a : app.pointer()) {
            if ((a.kind == Kind::Drag || a.kind == Kind::DragEnd) && near(claim_down_, a.sx, a.sy)) continue;
            if (a.kind == Kind::Click && (near(claim_up_, a.x, a.y) || near(claim_down_, a.x, a.y))) continue;
            if (a.kind == Kind::Hover && finger_.down && finger_.mouse) continue;
            pages.push_back(a);
        }
        if (!finger_.down && !finger_.up && !pinch_.on) claim_down_ = claim_up_ = {-1e9f, -1e9f};
        if (!error_.empty()) return;
        const App::PointerPress& press = app.pointer_press();
        const bool held_here = press.down && near(claim_down_, press.sx, press.sy);
        menu_pointer_actions(pages, rt_, boxes_, pointer_drag_, page_x_, page_scale_, held_here ? nullptr : &press);
    }

    // The held finger as the pad: a round button Cross held on it with the left stick, the finder L1 held with it (the pan), the
    // map the place or the heading of what is moved (photo::Pad::at, ::heading) and a tap or a let go as Cross.
    void apply_touch() {
        touch_buttons_ = 0;
        touch_stick_ = {0, 0};
        if (cross_next_) tap_cross_ = true, cross_next_ = false;
        Finger& f = finger_;
        if (!f.down && !f.up) return;
        menu::PhotoShoot* s = rt_.photo.get();
        if (!s) return void(f = {});
        if (f.fresh) {
            f.fresh = false;
            if (f.hold == Hold::Button && page_scale_ > 0) {
                // On its own: the focus there (a tap), then Cross.
                const menu::LiveWidget* page = rt_.current_page();
                const bool focused = page && page->focus.lock().get() == f.button;
                menu::pointer_tap(rt_, boxes_, (f.x0 - page_x_) / page_scale_, f.y0 / page_scale_);
                if (!focused) rt_.key(menu::Key::Accept);
            } else if (f.hold == Hold::Finder) {
                rt_.key(menu::Key::L1);
            } else if (f.hold == Hold::Map && s->mode == photo::Mode::Car) {
                const photo::PhotoCamera& c = s->camera;
                const auto [mx, my] = map_pixel(c, f.x0, f.y0);
                f.car_move = std::hypot(mx - c.map_x(c.drag().x), my - c.map_y(c.drag().z)) < kCarReach;
            }
        }
        const float sx = std::clamp((f.x - f.x0) / kReach, -1.0f, 1.0f), sy = std::clamp((f.y - f.y0) / kReach, -1.0f, 1.0f);
        switch (f.hold) {
        case Hold::Button:
            touch_buttons_ |= menu::Runtime::Pad::kCross;
            if (!(f.button && f.button->name == "Shoot")) touch_stick_ = {sx, sy}; // (the shutter: Cross alone)
            break;
        case Hold::Finder: touch_buttons_ |= menu::Runtime::Pad::kL1, touch_stick_ = {sx, sy}; break;
        case Hold::Map: map_touch(*s, f); break;
        case Hold::None: break;
        }
        // (Let go: the buttons held one more step, so the scripts see them let go.)
        if (f.up) f = {};
    }

    // The map's pixel under a point of the screen.
    std::array<float, 2> map_pixel(const photo::PhotoCamera& c, float x, float y) const {
        return {(x - map_rect_.x) / map_rect_.w * c.window_w(), (y - map_rect_.y) / map_rect_.h * c.window_h()};
    }
    // The camera: it follows the finger, put down where the finger is let go. The car: a drag from its mark moves it, a press off
    // it turns it toward the finger, a tap on it puts it down.
    void map_touch(menu::PhotoShoot& s, const Finger& f) {
        photo::PhotoCamera& c = s.camera;
        if (map_rect_.w <= 1 || map_rect_.h <= 1) return;
        const auto [mx, my] = map_pixel(c, f.x, f.y);
        const photo::Vec2 at{c.center_x + (mx - c.window_w() * 0.5f) * c.span_x() / c.window_w(),
                             c.center_z + (my - c.window_h() * 0.5f) * c.base_length / c.window_h()};
        if (s.mode == photo::Mode::Camera) {
            s.touch_at = at;
            if (f.up) cross_next_ = true;
        } else if (s.mode == photo::Mode::Car) {
            if (f.car_move) {
                if (f.moved) s.touch_at = at;
                if (f.up && !f.moved) tap_cross_ = true;
            } else {
                // (The car's mark on the map is turned by -heading, its arrow up the map at 0.)
                const float dx = at.x - c.drag().x, dz = at.z - c.drag().z;
                if (dx * dx + dz * dz > 1e-6f) s.touch_heading = std::atan2(-dx, -dz) * 180.0f / kPi;
            }
        }
    }

    // ----- rumble (ours): a light one while the focusing sound ("zoom") plays, a short heavy one at the shutter ("shutter"),
    // on the first player's pad (or the phone, InputManager::set_rumble), with the game's vibration option on.

    static constexpr double kShutterRumble = 0.12;  // seconds of the shutter's
    static constexpr double kFocusFallback = 0.4;   // seconds of the focus's when its sound could not be followed
    void heard(const menu::SoundCall& call) {
        if (call.object != "sound" || call.method != "play" || call.args.empty()) return;
        const std::string name = call.args[0].to_string();
        if (name == "shutter") shutter_left_ = kShutterRumble;
        else if (name == "zoom") {
            audio::AppSound* sound = app_.sound();
            focus_played_ = sound ? sound->menu().last_played() : audio::MenuSound::Played{};
            focus_left_ = focus_played_.id ? 0 : kFocusFallback;
        }
    }
    void rumble(App& app, double dt) {
        shutter_left_ = std::max(0.0, shutter_left_ - dt), focus_left_ = std::max(0.0, focus_left_ - dt);
        audio::AppSound* sound = app.sound();
        if (focus_played_.id && !(sound && sound->menu().still_playing(focus_played_))) focus_played_ = {};
        const bool vibration = input::get_option(input::port_from_text(rt_.game().option_text("controllers_1p")), "VIBRATION");
        gt3r::PadRumble r{};
        if (vibration && shutter_left_ > 0) r = {255, 255};
        else if (vibration && (focus_played_.id || focus_left_ > 0)) r = {0, 60};
        const bool on = r.small || r.large;
        if (!on && !rumbling_) return;
        app.input().set_rumble(0, r);
        rumbling_ = on;
    }

    App& app_;
    menu::Runtime& rt_;
    PageDrawer drawer_;
    std::vector<menu::DrawnBox> boxes_; // the pages' widgets as last drawn, where (the pointer)
    menu::PointerDrag pointer_drag_;
    float page_x_ = 0, page_scale_ = 0;
    SDL_FRect map_rect_{}, finder_rect_{}; // where the map and the finder were last drawn, UI units
    std::vector<Round> round_;
    bool on_shoot_page_ = false;
    Finger finger_;
    struct Pinch {
        int n = 0;            // fingers down on the map
        bool on = false;      // two of them: the pinch
        bool live = false;    // the first still down (a second may start the pinch)
        SDL_FingerID id[2]{};
        float x[2]{}, y[2]{}, x0 = 0, y0 = 0, d0 = 1, length0 = 0;
    } pinch_;
    SDL_FPoint claim_down_{-1e9f, -1e9f}, claim_up_{-1e9f, -1e9f}; // the held press's ends (the pages do not get them)
    u32 touch_buttons_ = 0;
    std::array<float, 2> touch_stick_{};
    bool tap_cross_ = false, cross_next_ = false;
    PhotoFaces faces_;
    MenuCursor cursor_;
    Ui* ui_ = nullptr; // while a frame is drawn
    std::unique_ptr<RaceWorld> world_;
    std::vector<race::CarState> cars_;
    std::array<float, 3> stood_{};
    std::unique_ptr<render::GpuModel> map_;
    std::unique_ptr<render::View3D> map_view_;
    std::vector<render::DrawItem> items_;
    std::vector<SDL_FRect> rects_;
    std::function<void(const menu::LiveWidget&, float&, float&)> measure_before_;
    std::function<void(const menu::SoundCall&)> sound_before_;
    bool sound_hooked_ = false, rumbling_ = false;
    audio::MenuSound::Played focus_played_;
    double shutter_left_ = 0, focus_left_ = 0;
    double time_ = 0;
    bool preview_ = false;
    std::string error_;
    // The photo being taken.
    PhotoExposure exposure_;
    std::vector<photo::Sample> samples_;
};

} // namespace

std::unique_ptr<Screen> make_photo_screen(App& app, menu::Runtime& menus, const menu::RaceRequest& request) { return std::make_unique<PhotoScreen>(app, menus, request); }

} // namespace gt4r
