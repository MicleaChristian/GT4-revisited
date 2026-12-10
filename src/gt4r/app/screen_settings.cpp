// The app's settings: the display, the sound, the controls, the discs and saved games, the mods. The game's own Options keep the
// game's own settings (volumes, units, the race display, the picture, the aids, the button configurations). Kept in config.ini and
// applied at once, except where a row says when.

#include "gt4r/app/app.h"
#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/formats/db/mod_events.h"
#include "gt4r/formats/db/mod_makers.h"
#include "gt4r/app/app_identity.h"
#include "gt4r/app/online.h"
#include "gt4r/app/screen_saves.h"
#include "gt4r/app/settings_vr.h"
#include "gt4r/app/page.h"
#include "gt4r/app/presence.h"
#include "gt4r/app/updates.h"
#include "gt4r/app/texture_dump.h"
#include "gt4r/input/player_controls.h"
#include "gt4r/settings/mod_files.h"
#include "formats/pcsx2_textures.h"
#include "app/text_keyboard.h"
#include "race/custom_cameras.h"

#include "base/file.h"
#include "base/log.h"
#include "base/log_file.h"
#include "gt3r_version.h"
#include "gt4r_version.h"
#include "platform/music_folder.h"
#include "platform/render_scale.h"
#include "platform/user_files.h"
#include "vfs/mod_archive.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <thread>

namespace gt4r {

namespace {

namespace fs = std::filesystem;
using gt3r::UiRect;
using Pointer = gt3r::PointerInput::Action;

constexpr SDL_DialogFileFilter kZipFilters[] = {{"Mods (.zip)", "zip"}, {"All files", "*"}};
constexpr SDL_DialogFileFilter kCameraFilters[] = {{"Cameras (.ini)", "ini"}, {"All files", "*"}};

std::string count_text(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

// Reading a mod's archive and unpacking it, off the app's thread.
class InstallJob {
public:
    enum class Stage { Reading, Planned, Installing, Done, Failed };
    InstallJob(std::string path, std::string mods_dir, std::string staging) : mods_dir_(std::move(mods_dir)), staging_(std::move(staging)) {
        thread_ = std::thread([this, path = std::move(path)] {
            zip_ = gt3r::ZipArchive::open(path, &error_);
            if (zip_) plan_ = gt3r::plan_mod_install(*zip_, gt3r::platform::picked_file_name(path), mods_dir_, &error_);
            stage_.store(plan_ ? Stage::Planned : Stage::Failed, std::memory_order_release);
        });
    }
    ~InstallJob() {
        if (thread_.joinable()) thread_.join();
    }
    void install() {
        thread_.join();
        stage_ = Stage::Installing;
        thread_ = std::thread([this] {
            const bool ok = gt3r::install_mod_archive(*zip_, *plan_, mods_dir_, staging_, &progress_, &error_);
            stage_.store(ok ? Stage::Done : Stage::Failed, std::memory_order_release);
        });
    }
    Stage stage() const { return stage_.load(std::memory_order_acquire); }
    const gt3r::ModArchivePlan& plan() const { return *plan_; } // from Planned on
    const std::string& error() const { return error_; }         // once Failed
    float progress() const {
        const u64 total = progress_.total;
        return total ? float(double(progress_.done) / double(total)) : 0.0f;
    }

private:
    std::string mods_dir_, staging_, error_;
    std::atomic<Stage> stage_{Stage::Reading};
    std::thread thread_;
    std::unique_ptr<gt3r::ZipArchive> zip_;
    std::optional<gt3r::ModArchivePlan> plan_;
    gt3r::ModInstallProgress progress_;
};

class SettingsScreen : public Screen {
public:
    enum Page { kDisplay, kAudio, kControls, kViews, kDisc, kMods, kPages };
    static_assert(int(kDisplay) == kDisplayPage && int(kMods) == kModsPage && int(kDisc) == kDiscPage);

    SettingsScreen(App& app, int page, std::string install) : scripted_(app.scripted()), page_(std::clamp(page, 0, int(kPages) - 1)), install_(std::move(install)) {}

    bool menu_input_any_device() const override { return true; }
    // (nothing is taken in while a job reads the disc or the mods)
    bool takes_dropped_file(const std::string& path) const override { return dump_.running() || job_ || is_zip(path); }
    static bool is_zip(const std::string& path) { return path.size() > 4 && gt3r::to_lower(path.substr(path.size() - 4)) == ".zip"; }

    void on_event(App& app, const SDL_Event& e) override {
        if (naming_) { // (a camera's name: a real keyboard types, ours is not needed)
            if (e.type == SDL_EVENT_TEXT_INPUT) keys_.close();
            const gt3r::TextKeyboard::Result r = gt3r::text_field_event(e, typed_text_, !keys_.is_open());
            if (r != gt3r::TextKeyboard::Result::None) typed_ = r;
            return;
        }
        if (e.type == SDL_EVENT_DROP_FILE && e.drop.data && is_zip(e.drop.data)) install(app, e.drop.data);
        // (back from a file manager: what was copied in or taken away)
        if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) look_again_ = true;
    }

    void update(App& app, double) override {
        if (!install_.empty()) {
            const std::string path = std::move(install_);
            install_.clear();
            install(app, path);
        }
        poll(app);
        poll_music_pick(app);
        poll_camera_file(app);
        if (naming_) return name_camera(app);
        if (look_again_ && !job_ && !dump_.running()) {
            look_again_ = false;
            discs_known_ = false;
            if (page_ == kMods) app.rescan_mods();
            if (page_ == kAudio) app.follow_music_folder(true); // (songs copied in meanwhile)
        }
        if (question_.open()) return question_.update(app);
        if (job_ && job_->stage() != InstallJob::Stage::Planned) return; // (unpacking: it waits)
        const MenuInput& m = app.menu();
        if (dump_.running()) {
            if (m.pressed(PadButton::Triangle)) dump_.cancel();
            return;
        }
        build(app);
        for (const Pointer& a : app.pointer()) {
            if (a.kind != Pointer::Kind::Click) continue;
            for (int i = 0; i < kPages; ++i)
                if (tabs_[i].contains(a.x, a.y)) return turn_to(app, i);
        }
        if (m.pressed(PadButton::Triangle)) return back(app);
        if (m.pressed(PadButton::L1) || m.pressed(PadButton::R1)) return turn_to(app, (page_ + (m.pressed(PadButton::R1) ? 1 : kPages - 1)) % kPages);
        if (on_tabs_) {
            if (m.horizontal()) return turn_to(app, (page_ + m.horizontal() + kPages) % kPages, true);
            if (m.vertical() > 0 || m.pressed(PadButton::Cross)) on_tabs_ = false;
            return;
        }
        const PageRows::Done done = rows_.update(app);
        if (done.above) on_tabs_ = true;
        build(app);
    }

    void render(App& app, Ui& ui) override {
        if (naming_ && keys_.is_open()) {
            page_header(app, ui, "SETTINGS", "The camera's name");
            return keys_.draw(ui, typed_text_);
        }
        page_header(app, ui, "SETTINGS", "GT4 Revisited " GT4R_VERSION);
        static constexpr const char* kNames[kPages] = {"Display", "Audio", "Controls", "Views & replays", "Disc & saves", "Mods"};
        float x = 20;
        for (int i = 0; i < kPages; ++i) {
            tabs_[i] = {x, 25, ui.tab_width(kNames[i]), 17};
            ui.tab(x, 25, 17, kNames[i], i == page_, on_tabs_ && i == page_);
            x += tabs_[i].w + 6;
        }
        if (page_ == kMods && mod_.empty() && app.vfs() && app.vfs()->mods().empty())
            ui.text(30, 150, "No mods are installed.", colors::kDim);
        rows_.render(ui, {20, 48, 600, 17 * 16 + 1}, !on_tabs_);
        if (naming_) ui.text(24, 327, Ui::elide("Type its name, then Enter: " + typed_text_ + "_", 590), colors::kAccent);
        else if (!message_.empty()) ui.text(24, 327, Ui::elide(message_, 590), message_bad_ ? colors::kBad : colors::kGood);
        std::string hint = on_tabs_ ? std::string("{Left/Right}: page") : rows_.hint();
        hint += (hint.empty() ? "" : "  ") + std::string(on_tabs_ ? "" : "{L1} {R1}: page  ") + (mod_.empty() && !camera_page_ ? "{Triangle}: back" : "{Triangle}: the list");
        ui.footer(hint);
        if (job_ && (job_->stage() == InstallJob::Stage::Reading || job_->stage() == InstallJob::Stage::Installing)) work(ui, job_->stage() == InstallJob::Stage::Reading ? "Reading the archive" : "Installing", job_->progress());
        if (dump_.running()) work(ui, "Saving the textures (" + std::to_string(dump_.saved()) + ")", dump_.progress(), "{Triangle}: stop");
        if (question_.open()) question_.render(ui);
    }

private:
    void turn_to(App& app, int page, bool keep_tabs = false) {
        if (page == page_) return;
        stop_preview(app);
        page_ = page, mod_.clear(), message_.clear(), song_list_ = false, camera_page_ = 0;
        rows_.selected = 0, rows_.scroll.first = 0;
        on_tabs_ = keep_tabs;
        look_again_ = page == kMods || page == kDisc;
    }
    void back(App& app) {
        if (camera_page_) { // a camera's page: back to the list, at it
            select_camera_ = std::exchange(camera_page_, 0);
            return;
        }
        if (song_list_) {
            song_list_ = false, rows_.selected = 0, rows_.scroll.first = 0;
            return;
        }
        if (!mod_.empty()) {
            mod_.clear(), message_.clear();
            rows_.selected = list_row_, rows_.scroll.first = list_first_;
            return;
        }
        stop_preview(app);
        app.pop();
    }
    void say(std::string text, bool bad = false) { message_ = std::move(text), message_bad_ = bad; }

    static void work(Ui& ui, const std::string& what, float done, const char* hint = nullptr) {
        ui.fill(0, 0, ui.width(), ui.height(), Color{0, 0, 0, 170});
        ui.fill_round(170, 150, 300, 60, 6, colors::kPanel);
        ui.text_center(162, what, colors::kText);
        ui.bar(190, 182, 260, 6, done, colors::kAccent);
        if (hint) ui.text_center(194, hint, colors::kDim);
    }

    void build(App& app) {
        rows_.rows.clear();
        switch (page_) {
        case kDisplay: return display(app), vr_display_rows(app, rows_); // (a headset's build: its rows first)
        case kAudio: return song_list_ ? song_list(app) : audio(app);
        case kControls: return controls(app);
        case kViews: return views(app);
        case kDisc: return disc(app);
        default: return mod_.empty() ? mods(app) : mod(app);
        }
    }

    // --- Display ---

    void display(App& app) {
        App* a = &app;
        const settings::Video v = app.video();
        const auto set = [a](auto&& change) {
            settings::Video n = a->video();
            change(n);
            a->set_video(n);
        };
        if (!gt3r::platform::is_mobile()) // (phones and tablets: always the whole screen)
            rows_.choice("Screen", {"Window", "Full screen"}, v.fullscreen, [set](size_t i) { set([&](auto& n) { n.fullscreen = i == 1; }); });
        {
            using gt3r::platform::Aspect;
            static constexpr Aspect kShapes[] = {Aspect::Fill, Aspect::Wide, Aspect::Classic};
            const size_t at = v.aspect == Aspect::Wide ? 1 : v.aspect == Aspect::Classic ? 2 : 0;
            rows_.choice("Aspect ratio", {"Fill the screen", "16:9", "4:3"}, at, [set](size_t i) { set([&](auto& n) { n.aspect = kShapes[std::min<size_t>(i, 2)]; }); });
            // (Side by side needs a picture of 16:9 or wider: at 4:3 the halves are one above the other.)
            PageRow& r = rows_.choice("Two-player split", {"Top and bottom", "Side by side"}, v.split_side_by_side,
                                      [set](size_t i) { set([&](auto& n) { n.split_side_by_side = i == 1; }); });
            if (v.split_side_by_side && v.aspect == Aspect::Classic) r.tag = "top and bottom at 4:3";
        }
        // (for mods drawn for a TV that stretches the console's 4:3 picture to 16:9: their pictures drawn narrow, each drawn wider)
        {
            using settings::Stretch;
            static constexpr Stretch kWays[] = {Stretch::Automatic, Stretch::On, Stretch::Off};
            const size_t at = v.stretch_16_9 == Stretch::On ? 1 : v.stretch_16_9 == Stretch::Off ? 2 : 0;
            // (Automatic: on while an enabled mod has pictures drawn narrow for a TV that stretches the console's picture)
            const std::string automatic = app.stretches_16_9() && v.stretch_16_9 == Stretch::Automatic ? "Automatic, on for your mods" : "Automatic";
            rows_.choice("Stretch images to 16:9", {automatic, "On", "Off"}, at, [set](size_t i) { set([&](auto& n) { n.stretch_16_9 = kWays[std::min<size_t>(i, 2)]; }); });
        }
#if !defined(__SWITCH__) // (the Switch's screen: always in step, always 60)
        rows_.choice("VSync", {"Lowest input delay", "No tearing"}, v.vsync, [set](size_t i) { set([&](auto& n) { n.vsync = i == 1; }); });
        {
            const double hz = app.refresh_rate(), rate = settings::limited_rate(hz, true);
            const std::string all = hz > 0 ? "The display's, " + std::to_string(int(std::lround(hz))) + " fps" : "The display's";
            const std::string less = rate > 0 ? std::to_string(int(std::lround(rate))) + " fps" : hz > 0 ? all : "60 fps";
            PageRow& r = rows_.choice("Frame rate", {all, less}, v.limit_60fps, [set](size_t i) { set([&](auto& n) { n.limit_60fps = i == 1; }); });
            if (hz > 0 && rate <= 0) r.enabled = false, r.value = all;
        }
#endif
        rows_.choice("Frame rate counter", {"Hidden", "Shown"}, v.show_fps, [set](size_t i) { set([&](auto& n) { n.show_fps = i == 1; }); });
        rows_.slider("Gamma", v.gamma, gt3r::render::kGammaMin, gt3r::render::kGammaMax, gt3r::render::kGammaStep,
                     [](float g) {
                         char b[32];
                         std::snprintf(b, sizeof b, gt3r::render::gamma_changes(g) ? "%.2f" : "%.2f, unchanged", double(g));
                         return std::string(b);
                     },
                     [set](float g) { set([&](auto& n) { n.gamma = gt3r::render::gamma_changes(g) ? g : 1.0f; }); });
        PageRow& gamma = rows_.rows.back();
        gamma.other = [set] { set([](auto& n) { n.gamma = 1.0f; }); }, gamma.other_hint = "unchanged";
        gamma.enabled = app.gpu() != nullptr;

        const std::vector<int> levels = app.gpu() ? app.gpu()->msaa_levels() : std::vector<int>{1, 2, 4, 8};
        const int in_use = app.gpu() ? app.gpu()->msaa() : v.msaa;
        std::vector<std::string> names;
        size_t at = 0;
        for (size_t i = 0; i < levels.size(); ++i) {
            names.push_back(levels[i] > 1 ? std::to_string(levels[i]) + "x MSAA" : "None");
            if (in_use >= levels[i]) at = i;
        }
        rows_.choice("Anti-aliasing", names, at, [set, levels](size_t i) { set([&](auto& n) { n.msaa = levels[i]; }); }).enabled = app.gpu() != nullptr;
        static constexpr int kAniso[] = {1, 2, 4, 8, 16};
        const int aniso = app.gpu() ? app.gpu()->anisotropy() : v.anisotropy;
        at = 0;
        for (size_t i = 0; i < 5; ++i)
            if (aniso >= kAniso[i]) at = i;
        rows_.choice("Anisotropic filtering", {"None", "2x", "4x", "8x", "16x"}, at, [set](size_t i) { set([&](auto& n) { n.anisotropy = kAniso[i]; }); }).enabled =
            app.gpu() && app.gpu()->anisotropy_supported();
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(app.window(), &pw, &ph);
        const float automatic = gt3r::platform::auto_render_scale(pw, ph, gt3r::platform::is_mobile());
        const std::vector<settings::Resolution> sizes = settings::resolutions(automatic, v.dynamic_resolution ? std::max(automatic, gt3r::platform::dynamic_ceiling(pw, ph)) : automatic,
                                                                              gt3r::platform::supersample_limit(float(pw), float(ph)));
        names.clear();
        for (const settings::Resolution& r : sizes) names.push_back(r.name);
        rows_.choice("3D resolution", names, settings::resolution_index(sizes, v.render_scale), [set, sizes](size_t i) { set([&](auto& n) { n.render_scale = sizes[i].scale; }); }).enabled = app.gpu() != nullptr;
        std::string lowered = "Lowered when the GPU is too slow";
        if (const auto* d = app.dynamic_scale()) lowered += " (now " + settings::percent(d->scale()) + ")";
        rows_.choice("Dynamic resolution", {"Never lowered", lowered}, v.dynamic_resolution, [set](size_t i) { set([&](auto& n) { n.dynamic_resolution = i == 1; }); }).enabled = app.gpu() != nullptr;
        rows_.choice("Cars and prizes in menus", {"640x448, as the console's", "The 3D resolution"}, v.sharp_menu_models, [set](size_t i) { set([&](auto& n) { n.sharp_menu_models = i == 1; }); }).enabled = app.gpu() != nullptr;

        rows_.choice("Car detail in races", {"Original", "High", "Full"}, size_t(v.car_detail),
                     [set](size_t i) { set([&](auto& n) { n.car_detail = settings::CarDetail(i); }); });
        rows_.choice("Reflection quality", {"Original", "High"}, v.sharp_reflections, [set](size_t i) { set([&](auto& n) { n.sharp_reflections = i == 1; }); });
        rows_.choice("Showroom wheels in races", {"Off", "On"}, v.showroom_wheels, [set](size_t i) { set([&](auto& n) { n.showroom_wheels = i == 1; }); });
        rows_.choice("Loading pages", {"Quick", "Original"}, !v.quick_loading, [set](size_t i) { set([&](auto& n) { n.quick_loading = i == 0; }); });

#if defined(__SWITCH__)
        // The Switch's two renderers (docs/SWITCH.md): deko3d is its SDL_GPU driver, so Gpu::Automatic.
        std::vector<std::pair<std::string, std::string>> gpus{{"0", "deko3d"}, {"1", "OpenGL ES"}};
#else
        std::vector<std::pair<std::string, std::string>> gpus{{"0", "Automatic"}};
#if GT3R_GLES
#ifdef SDL_PLATFORM_WINDOWS
        gpus.emplace_back("1", "OpenGL ES (ANGLE)"), gpus.emplace_back("2", "OpenGL ES (the driver's)");
#else
        gpus.emplace_back("1", "OpenGL ES");
#endif
#endif
        gpus.emplace_back("3", "None: the 2D pages only");
#endif
        PageRow& gpu = rows_.pick("3D renderer", gpus, std::to_string(int(v.gpu)), [set](const std::string& s) { set([&](auto& n) { n.gpu = settings::Gpu(std::atoi(s.c_str())); }); });
        if (app.renderer_needs_restart()) gpu.tag = "after a restart";
#if GT3R_GLES
        if (app.gpu() && app.gpu()->gles()) rows_.info("Graphics driver", gt3r::render::gles::description());
        else
#endif
            rows_.info("Graphics driver", driver_name(app));
    }

    static std::string driver_name(App& app) {
        std::string d = app.gpu() ? app.gpu()->driver_name() : SDL_GetRendererName(app.renderer());
        return d == "metal" ? "Metal" : d == "vulkan" ? "Vulkan" : d == "direct3d12" ? "Direct3D 12" : d;
    }

    // --- Audio ---

    void audio(App& app) {
        App* a = &app;
        const App::Sound s = app.sound_settings();
        const auto set = [a](auto&& change) {
            App::Sound n = a->sound_settings();
            change(n);
            a->set_sound(n);
        };
        std::vector<std::pair<std::string, std::string>> devices{{"", "The system's"}};
        for (const std::string& d : gt3r::AudioEngine::playback_devices()) devices.emplace_back(d, d);
        if (std::none_of(devices.begin(), devices.end(), [&](const auto& d) { return d.first == s.device; })) devices.emplace_back(s.device, s.device + " (not connected)");
        rows_.pick("Output device", devices, s.device, [set](const std::string& d) { set([&](auto& n) { n.device = d; }); });
        rows_.slider("Music volume", s.music, 0, 1, 0.05f, settings::percent, [this, set, a](float v) {
            set([&](auto& n) { n.music = v; });
            preview(*a);
        });
        rows_.slider("Effects volume", s.effects, 0, 1, 0.05f, settings::percent, [set, a](float v) {
            set([&](auto& n) { n.effects = v; });
            if (audio::AppSound* sound = a->sound()) sound->menu().play("ok");
        });
        rows_.choice("Sounds behind you", {"Plain stereo", "As the console sends them, for a surround decoder"}, s.rear_cue, [set](size_t i) { set([&](auto& n) { n.rear_cue = i == 1; }); });
        your_music(app);
    }

    // Your music (audio/your_music.h): the songs' source, the next race's first song, the folder, what is in it, the pause's song.
    void your_music(App& app) {
        App* a = &app;
        audio::YourMusic& music = app.your_music();
        const gt3r::race::MusicLibrary& lib = music.library();
        const auto keep = [a](const char* key, const char* value) {
            a->config().set("music", key, value);
            a->save_config();
        };
        rows_.heading("Your music: MP3, FLAC, WAV and Ogg files play as race songs");
        static constexpr audio::SongSource kSources[] = {audio::SongSource::Game, audio::SongSource::Yours, audio::SongSource::Both};
        const size_t source = music.source() == audio::SongSource::Game ? 0 : music.source() == audio::SongSource::Yours ? 1 : 2;
        PageRow& src = rows_.choice("Race songs", {"The game's music list", "Your songs", "Both, mixed"}, source, [a, keep](size_t i) {
            a->your_music().set_source(kSources[std::min<size_t>(i, 2)]);
            keep("source", std::string(audio::song_source_name(kSources[std::min<size_t>(i, 2)])).c_str());
        });
        if (source != 0 && !lib.has_songs()) src.tag = "the game's until songs are found";
        rows_.choice("Next race starts with", {"The next song", "The same song"}, music.same_song(), [a, keep](size_t i) {
            a->your_music().set_same_song(i == 1);
            keep("next_race", i == 1 ? "same" : "next");
        });
        // Phones and tablets: a chosen folder by its name (its path is long), the game's as the Files app shows it.
        const bool mobile = gt3r::platform::is_mobile(), chosen = app.music_folder_chosen();
        std::string shown = app.music_folder();
        while (shown.size() > 1 && (shown.back() == '/' || shown.back() == '\\')) shown.pop_back();
        if (mobile) shown = shown.substr(shown.find_last_of("/\\") + 1);
#if defined(__SWITCH__)
        rows_.info("Music folder", app.music_folder()); // (no folder window: songs are copied here)
        (void)mobile, (void)chosen, (void)shown;
#else
        PageRow& folder = rows_.action("Music folder", chosen ? shown : mobile ? "GT4 Revisited > music" : "music, in the data folder", "choose another", [this, a] { choose_music_folder(*a); });
        if (chosen) folder.other = [a] { a->set_music_folder(""); }, folder.other_hint = "the game's music folder";
        if (!mobile || !chosen) rows_.action("Open the music folder", "", mobile ? "in the Files app" : "copy songs in", [this, a] { show(*a, a->music_folder()); });
#endif
        // Android: reading audio files not allowed (refused, or turned off in its settings).
        if (music_refused_ || (chosen && !app.music_access()))
            rows_.action("Allow music access", "Permissions > Music and audio", "open Android's settings", [this] {
                if (!gt3r::platform::open_app_settings()) say("Android's settings could not be opened", true);
            });
        std::string songs = lib.scanning() ? "looking for songs..." : lib.has_songs() ? count_text(lib.songs().size(), "song", "songs") : "none yet";
        if (!lib.scanning()) {
            if (chosen && !app.music_access()) songs = "music access is off";
            else if (!lib.folder_found() && !app.music_folder().empty() && !lib.has_songs()) songs = "folder not found";
            else if (lib.capped()) songs += " (the first ones kept)";
            // Files in other formats (AAC, Opus...) and damaged ones are skipped: said, as they are missing.
            if (const size_t skipped = lib.unplayable() + lib.broken())
                songs += ", " + count_text(skipped, "file", "files") + " skipped (" + (lib.broken() ? "damaged, or not MP3, FLAC, WAV or Ogg)" : "not MP3, FLAC, WAV or Ogg)");
        }
        rows_.action("Songs", songs, "look for new songs", [a] { a->your_music().rescan(); });
        if (lib.has_songs()) {
            const std::string checked = std::to_string(music.playlist().checked_count()) + " of " + std::to_string(lib.songs().size()) + " on the list";
            rows_.action("Your songs' list", checked, "check or uncheck songs", [this] { song_list_ = true, rows_.selected = 0, rows_.scroll.first = 0; });
        }
        rows_.choice("Song on the race's pause", {"Not shown", "Its title, and {L1} {R1} to skip"}, app.show_song(), [keep](size_t i) { keep("show_song", i ? "on" : "off"); });
    }

    // The player's songs, each checked (on the list) or not.
    void song_list(App& app) {
        App* a = &app;
        audio::YourMusic& music = app.your_music();
        rows_.heading("Your songs: checked songs play (in the game's list's order, or shuffled as it is)");
        for (const gt3r::race::CustomSong& song : music.library().songs()) {
            const bool on = music.playlist().checked(song.id);
            std::string label = song.title.empty() ? song.rel : song.title;
            if (!song.artist.empty()) label += " / " + song.artist;
            PageRow& r = rows_.action(Ui::elide(label, 420), on ? "on the list" : "off", on ? "take it off" : "put it on", [a, id = song.id, on] { a->your_music().set_checked(id, !on); });
            r.bad = !on;
        }
    }

    void choose_music_folder(App& app) {
        if (music_picking_) return;
        if (app.scripted()) { // (a scripted run's answer: GT4R_DIALOG)
            if (const char* path = SDL_getenv("GT4R_DIALOG")) app.set_music_folder(path);
            return;
        }
        if (!gt3r::platform::start_folder_pick(app.window(), app.music_folder(), gt3r::platform::FolderUse::Music)) return say("A folder picker could not be shown", true);
        music_picking_ = true;
    }

    void poll_music_pick(App& app) {
        if (pack_picking_) return;
        // (also a picker left open by an earlier Settings page: answered here)
        const std::optional<gt3r::platform::FolderAnswer> answer = gt3r::platform::take_folder_pick();
        if (!answer) return;
        music_picking_ = false;
        using Kind = gt3r::platform::FolderAnswer::Kind;
        music_refused_ = answer->kind == Kind::NoAccess;
        switch (answer->kind) {
        case Kind::Picked: app.set_music_folder(answer->path); return;
        case Kind::Cancelled: break;
        case Kind::NoAccess: say("Music access was not allowed: Allow music access opens Android's settings", true); break;
        case Kind::Elsewhere: say("Choose a folder on this device or its memory card (not in a cloud drive)", true); break;
        default: say("A folder picker could not be shown", true); break;
        }
        app.follow_music_folder(false); // (access may have been allowed before a cancel)
    }
    // The menus' music while its volume is changed.
    void preview(App& app) {
        if (previewing_) return;
        if (audio::AppSound* sound = app.sound(); sound && sound->menu().start_music("arcade")) previewing_ = true;
    }
    void stop_preview(App& app) {
        if (!previewing_) return;
        previewing_ = false;
        if (audio::AppSound* sound = app.sound()) sound->menu().stop_music();
    }

    // --- Controls ---

    void controls(App& app) {
        App* a = &app;
        gt3r::InputManager& in = app.input();
        // (a touch screen's on-screen controls are player 1's whenever no controller is)
        const std::string first = in.device_name(0);
        rows_.action("Player 1's controls", app.touch_ui() && first == "Keyboard" ? std::string("Touch screen") : first, "open", [a] { a->push(make_controls_screen(*a, 0)); });
        rows_.action("Player 2's controls", in.device_name(1), "open", [a] { a->push(make_controls_screen(*a, 1)); });
        const auto keep = [a] {
            input::save_config(a->input(), a->config());
            a->save_config();
        };
        if (!gt3r::platform::is_mobile()) // (a phone's app in the background stops)
            rows_.choice("Another window in front", {"The race pauses", "Controllers keep driving"}, in.background(), [&in, keep](size_t i) { in.set_background(i == 1), keep(); });
#ifdef SDL_PLATFORM_WINDOWS
        PageRow& xbox = rows_.choice("Xbox controllers", {"XInput", "Raw Input, with the triggers' motors"}, in.xbox_rawinput(), [&in, keep](size_t i) { in.set_xbox_rawinput(i == 1), keep(); });
        if (const char* started = SDL_GetHint(SDL_HINT_JOYSTICK_RAWINPUT); started && in.xbox_rawinput() != (*started == '1')) xbox.tag = "after a restart";
#endif
        if (app.touch_ui()) touch(app);
        rows_.heading("Connected");
        const std::vector<std::string> names = in.device_names();
        for (const std::string& n : names) rows_.info(n, "");
        if (names.empty()) rows_.info(app.touch_ui() ? "Only the touch screen" : "Only the keyboard", "");
    }

    // Phones and tablets: the on-screen controls (the shared engine's, input/touch_controls.h) and the phone's own vibration.
    void touch(App& app) {
        App* a = &app;
        const gt3r::TouchConfig c = app.touch_config();
        using TC = gt3r::TouchConfig;
        const auto set = [a, c](const std::function<void(TC&)>& change) {
            TC n = c;
            change(n);
            a->set_touch_config(n);
        };
        const auto percent = [](float v) { return std::to_string(int(std::lround(v * 100))) + " %"; };
        rows_.heading("Touch screen");
        rows_.action("Layout", "", "place, size and hide the controls", [a] { a->push(make_touch_editor_screen()); });
        rows_.choice("On-screen controls", {"Shown after a touch", "Always shown", "Never shown"}, size_t(c.mode), [set](size_t i) { set([&](TC& n) { n.mode = TC::Mode(i); }); });
        rows_.choice("Steering", {"Drag on the left half", "Tilt the device", "Left and right buttons"}, size_t(c.steering),
                     [set](size_t i) { set([&](TC& n) { n.steering = TC::Steering(i); }); });
        rows_.choice("Pedals", {"Higher on the pedal, harder", "As hard as the screen is pressed", "Always all the way"}, size_t(c.pedals),
                     [set](size_t i) { set([&](TC& n) { n.pedals = TC::Pedals(i); }); });
        rows_.slider("Steering drag for full lock", c.steer_range, 0.03f, 0.5f, 0.01f, [percent](float v) { return percent(v) + " of the screen"; },
                     [set](float v) { set([&](TC& n) { n.steer_range = v; }); });
        rows_.slider("Tilt for full lock", c.tilt_range, 10, 90, 1, [](float v) { return std::to_string(int(std::lround(v))) + " degrees"; },
                     [set](float v) { set([&](TC& n) { n.tilt_range = v; }); });
        rows_.choice("Look around", {"Off", "Drag sideways on the open screen"}, c.look, [set](size_t i) { set([&](TC& n) { n.look = i == 1; }); });
        rows_.slider("Controls' opacity", c.opacity, 0.05f, 1, 0.05f, percent, [set](float v) { set([&](TC& n) { n.opacity = v; }); });
        rows_.slider("Controls' size", c.size, 0.6f, 1.6f, 0.05f, percent, [set](float v) { set([&](TC& n) { n.size = v; }); });
        rows_.choice("Pedals on the", {"Right, steering on the left", "Left, steering on the right"}, c.left_handed,
                     [set](size_t i) { set([&](TC& n) { n.left_handed = i == 1; }); });
        if (gt3r::InputManager::phone_vibration_available()) {
            gt3r::InputManager& in = app.input();
            rows_.choice("Phone vibration", {"Off", "When the controls have no motor"}, in.phone_vibration(), [a, &in](size_t i) {
                in.set_phone_vibration(i == 1);
                input::save_config(a->input(), a->config());
                a->save_config();
            });
        }
    }

    // --- Views & replays ---

    // The race reads these from the config as it starts and as its pause closes (race/replay_effects.h). `otherwise`:
    // the value while the config has none of `options`.
    void config_row(App& app, const char* label, const char* section, const char* key, const std::vector<std::pair<std::string, std::string>>& options, const char* otherwise) {
        App* a = &app;
        std::string now = gt3r::to_lower(app.config().get(section, key).value_or(otherwise));
        if (std::none_of(options.begin(), options.end(), [&](const auto& o) { return o.first == now; })) now = otherwise;
        rows_.pick(label, options, now, [a, section, key](const std::string& v) {
            a->config().set(section, key, v);
            a->save_config();
            a->log_display(); // (the replays' passes are among its settings)
        });
    }

    void views(App& app) {
        const std::vector<gt3r::race::CustomCamera> cams = gt3r::race::load_custom_cameras(app.config());
        if (new_camera_ && gt3r::race::find_custom_camera(cams, new_camera_)) // a new camera saved: its page
            camera_page_ = std::exchange(new_camera_, 0), rows_.selected = 0, rows_.scroll.first = 0;
        if (camera_page_ && gt3r::race::find_custom_camera(cams, camera_page_)) return camera_page(app, cams);
        camera_page_ = 0;
        rows_.heading("Races");
        config_row(app, "Views", "cameras", "race_views", {{"original", "The game's three"}, {"all", "All"}}, "original");
        config_row(app, "In-car camera", "cameras", "in_car_shake", {{"off", "Steady"}, {"on", "Shakes as the game's"}}, "on");
        your_cameras(app, cams);
        rows_.heading("Replays");
        const std::vector<std::pair<std::string, std::string>> drawn{{"off", "Not drawn"}, {"on", "As the game draws it"}};
        config_row(app, "Heat haze", "video", "heat_haze", drawn, "off");
        config_row(app, "Vignette", "video", "replay_vignette", drawn, "on");
        config_row(app, "Motion trail", "video", "replay_trail", drawn, "on");
        config_row(app, "Depth of field", "video", "depth_of_field", {{"off", "Not drawn"}, {"standard", "Standard"}, {"high", "High"}}, "high");
        if (!app.gpu())
            for (PageRow& r : rows_.rows) r.enabled = false;
    }

    // --- Your cameras (engine race/custom_cameras.h): the change-view button comes to them after the built-in views, in the
    // list's order. A camera's row opens its page (camera_page_) to rename, switch, edit, reorder, copy, export or delete it.
    // The camera editor is a race (make_camera_editor_screen): it needs a disc, and saves the camera itself.

    void your_cameras(App& app, const std::vector<gt3r::race::CustomCamera>& cams) {
        App* a = &app;
        rows_.heading("Your cameras");
        for (const gt3r::race::CustomCamera& c : cams) {
            const int id = c.id;
            if (select_camera_ == id) rows_.selected = int(rows_.rows.size()), select_camera_ = 0;
            rows_.action(c.name, c.enabled ? "Enabled" : "Disabled", "open", [this, id] {
                camera_page_ = id, message_.clear(), rows_.selected = 0, rows_.scroll.first = 0;
            });
        }
        const bool disc = app.db() != nullptr, room = int(cams.size()) < gt3r::race::CustomCamera::kMaxCameras;
        PageRow& add = rows_.action("New camera", !disc ? "needs a disc" : room ? "placed round your car in a moment of a race" : "as many as there can be", "place it", [this, a, cams] {
            gt3r::race::CustomCamera c;
            c.id = gt3r::race::new_custom_camera_id(cams);
            c.name = gt3r::race::new_custom_camera_name(cams);
            new_camera_ = c.id; // (its page once saved)
            a->push(make_camera_editor_screen(*a, std::move(c), true));
        });
        add.enabled = disc && room;
        PageRow& in = rows_.action("Import cameras", room ? "a camera file's, added after yours" : "as many as there can be", "choose the file", [this, a] {
            camera_import_ = true;
            camera_file_.open_file(*a, kCameraFilters, int(SDL_arraysize(kCameraFilters)));
        });
        in.enabled = room && !camera_file_.waiting();
        PageRow& out = rows_.action("Export all cameras", "into a file, to keep or to share", "choose the place", [this, a, cams] { export_cameras(*a, cams, "GT4R cameras.ini"); });
        out.enabled = !cams.empty() && !camera_file_.waiting();
    }

    void camera_page(App& app, const std::vector<gt3r::race::CustomCamera>& cams) {
        App* a = &app;
        const size_t i = size_t(std::find_if(cams.begin(), cams.end(), [&](const gt3r::race::CustomCamera& c) { return c.id == camera_page_; }) - cams.begin());
        const gt3r::race::CustomCamera c = cams[i];
        const auto store = [a](const std::vector<gt3r::race::CustomCamera>& v) {
            gt3r::race::save_custom_cameras(a->config(), v);
            a->save_config();
        };
        rows_.heading("Your cameras  >  " + c.name);
        rows_.action("Name", c.name, "type a new one", [this, c] {
            naming_ = true, naming_started_ = false, naming_id_ = c.id, typed_text_ = c.name, typed_ = gt3r::TextKeyboard::Result::None;
            if (!Ui::prompts_keyboard()) keys_.open("Camera name", "OK", false);
        });
        rows_.choice("Status", {"Disabled", "Enabled"}, c.enabled ? 1 : 0, [cams, i, store](size_t v) {
            std::vector<gt3r::race::CustomCamera> n = cams;
            n[i].enabled = v == 1;
            store(n);
        });
        PageRow& edit = rows_.action("Edit the view", app.db() ? "round your car in a moment of a race" : "needs a disc", "place it", [a, c] { a->push(make_camera_editor_screen(*a, c, false)); });
        edit.enabled = app.db() != nullptr;
        rows_.info("Order", std::to_string(i + 1) + " of " + std::to_string(cams.size()) + ", after the built-in views");
        PageRow& up = rows_.action("Move earlier", "the camera button comes to it sooner", "move it", [cams, i, store] {
            std::vector<gt3r::race::CustomCamera> n = cams;
            std::swap(n[i], n[i - 1]);
            store(n);
        });
        up.enabled = i > 0;
        PageRow& down = rows_.action("Move later", "the camera button comes to it later", "move it", [cams, i, store] {
            std::vector<gt3r::race::CustomCamera> n = cams;
            std::swap(n[i], n[i + 1]);
            store(n);
        });
        down.enabled = i + 1 < cams.size();
        PageRow& copy = rows_.action("Duplicate", "a copy after it, to make a variation", "copy it", [this, cams, i, store] {
            std::vector<gt3r::race::CustomCamera> n = cams;
            gt3r::race::CustomCamera k = n[i];
            k.id = gt3r::race::new_custom_camera_id(n);
            k.name = (k.name + " copy").substr(0, gt3r::race::CustomCamera::kMaxName);
            n.insert(n.begin() + std::ptrdiff_t(i) + 1, k);
            store(n);
            camera_page_ = k.id, rows_.selected = 0;
        });
        copy.enabled = int(cams.size()) < gt3r::race::CustomCamera::kMaxCameras;
        PageRow& out = rows_.action("Export this camera", "into a file, to keep or to share", "choose the place", [this, a, c] { export_cameras(*a, {c}, gt3r::race::camera_file_name(c.name)); });
        out.enabled = !camera_file_.waiting();
        rows_.action("Delete", "", "delete it", [this, cams, i, store] {
            question_.ask("Delete the camera?", {"\"" + cams[i].name + "\" is removed."}, "Delete", "Keep", [this, cams, i, store] {
                std::vector<gt3r::race::CustomCamera> n = cams;
                n.erase(n.begin() + std::ptrdiff_t(i));
                store(n);
                camera_page_ = 0;
                if (!n.empty()) select_camera_ = n[std::min(i, n.size() - 1)].id;
            });
        });
    }

    void export_cameras(App& app, std::vector<gt3r::race::CustomCamera> cams, const std::string& name) {
        camera_import_ = false, camera_export_ = std::move(cams);
        camera_file_.save_file(app, kCameraFilters, int(SDL_arraysize(kCameraFilters)), name);
    }

    // The file window's answer: the cameras written to it, or the ones in it added.
    void poll_camera_file(App& app) {
        std::string path, error;
        if (!camera_file_.take(path, error)) return;
        if (path.empty()) {
            if (!error.empty()) say(error, true);
            return;
        }
        const std::string file = gt3r::platform::picked_file_name(path);
        if (!camera_import_) {
            const std::string text = gt3r::race::export_custom_cameras(camera_export_);
            const bool ok = gt3r::write_host_file(path, ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()));
            say(ok ? "Exported " + count_text(camera_export_.size(), "camera", "cameras") + " to " + file : "Could not save " + file, !ok);
            return;
        }
        const std::optional<Bytes> b = gt3r::read_host_file(path);
        const std::vector<gt3r::race::CustomCamera> in = b ? gt3r::race::import_custom_cameras(std::string_view(reinterpret_cast<const char*>(b->data()), b->size())) : std::vector<gt3r::race::CustomCamera>{};
        if (in.empty()) return say(b ? "No cameras in " + file : "Could not read " + file, true);
        std::vector<gt3r::race::CustomCamera> cams = gt3r::race::load_custom_cameras(app.config());
        const int added = gt3r::race::add_custom_cameras(cams, in);
        gt3r::race::save_custom_cameras(app.config(), cams);
        app.save_config();
        std::string said = "Imported " + count_text(size_t(added), "camera", "cameras") + " from " + file;
        if (size_t(added) < in.size()) said += " (" + std::to_string(gt3r::race::CustomCamera::kMaxCameras) + " cameras at most)";
        say(said);
        if (added > 0) select_camera_ = cams[cams.size() - size_t(added)].id, camera_page_ = 0;
    }

    // A camera's name: a real keyboard's typing, or ours on a pad.
    void name_camera(App& app) {
        if (!naming_started_) {
            naming_started_ = true;
            window_ = SDL_GetRenderWindow(app.renderer());
            if (window_) SDL_StartTextInput(window_);
            return; // (the press that opened it is not its first key)
        }
        gt3r::TextKeyboard::Result r = std::exchange(typed_, gt3r::TextKeyboard::Result::None);
        if (keys_.is_open())
            if (const gt3r::TextKeyboard::Result pressed = keys_.update(app.menu(), {}, typed_text_); pressed != gt3r::TextKeyboard::Result::None) r = pressed;
        if (r == gt3r::TextKeyboard::Result::None) return;
        naming_ = false;
        keys_.close();
        if (window_) SDL_StopTextInput(window_), window_ = nullptr;
        std::string name(gt3r::trim(typed_text_));
        if (r != gt3r::TextKeyboard::Result::Done || name.empty()) return;
        std::vector<gt3r::race::CustomCamera> cams = gt3r::race::load_custom_cameras(app.config());
        for (gt3r::race::CustomCamera& c : cams)
            if (c.id == naming_id_) c.name = name.substr(0, gt3r::race::CustomCamera::kMaxName);
        gt3r::race::save_custom_cameras(app.config(), cams);
        app.save_config();
    }

    // --- Disc & saves ---

    void disc(App& app) {
        App* a = &app;
        if (!discs_known_) {
            discs_known_ = true;
            discs_.clear();
            for (const std::string& p : app.recent_discs()) discs_.push_back({p, p.find("://") != std::string::npos || gt3r::host_path_exists(p), app.disc_record(p)});
        }
        const std::string current = app.disc() ? app.config().get("game", "disc").value_or("") : "";
        if (app.disc()) {
            const DiscInfo& d = app.disc()->info();
            rows_.info("Disc", d.description + (d.serial.empty() ? std::string() : ", " + d.key + " v" + d.version));
            rows_.info("Its files", d.verified ? "a tested release's own" : d.modified ? "a modified copy of a tested release" : "not a tested release");
            if (d.problem.empty()) rows_.info("The image", "complete");
            else {
                PageRow& r = rows_.info("The image", "not complete");
                r.bad = true;
                for (const std::string& line : Ui::wrap(d.problem, 560)) rows_.info(line, "");
            }
        }
        rows_.action("Open a disc image", ".iso or .chd", "choose the file", [a] { a->show_open_dialog(); });
        if (!app.last_error().empty()) {
            rows_.info("The last one could not be opened", "").bad = true;
            for (const std::string& line : Ui::wrap(app.last_error(), 560)) rows_.info(line, "");
        }
        if (!discs_.empty()) rows_.heading("Discs opened before");
        for (const Known& k : discs_) {
            const bool open = !current.empty() && gt3r::platform::same_disc_path(k.path, current);
            const std::string what = k.record ? k.record->description + (k.record->modified ? ", modified" : "") : std::string();
            PageRow& r = rows_.action(gt3r::platform::disc_file_name(k.path), open ? "in use" : !k.there ? "not found" : what, open || !k.there ? "" : "open", [a, open, k] {
                if (!open && k.there) a->request_disc(k.path);
            });
            r.bad = !k.there;
            r.other = [this, a, path = k.path] { a->forget_disc(path), discs_known_ = false; }, r.other_hint = "off the list";
        }
        rows_.heading("Saves");
#if !defined(__SWITCH__) // (no folder window: saves stay in the data folder)
        PageRow& saves = rows_.action("Save folder", app.save_dir_chosen() ? app.save_dir() : std::string("the data folder"), "choose another", [this, a] { folder_.open_folder(*a); });
        if (app.save_dir_chosen()) saves.other = [this, a] { use_save_folder(*a, ""); }, saves.other_hint = "the data folder";
#endif
        rows_.action("Saved games", "", "open the list", [a] { a->push(make_saves_screen(*a)); });
        // The server the races over the internet meet through (the offered one until another or none is chosen; the Multi-LAN
        // Race's page takes a name typed).
#if !defined(__SWITCH__) // (no online races on the Switch)
        rows_.heading("Online races");
        {
            const std::string now = online_server(app.config());
            std::vector<std::pair<std::string, std::string>> servers{{"", "none"}, {kOfferedServer, kOfferedServer}};
            if (!now.empty() && now != kOfferedServer) servers.emplace_back(now, now);
            rows_.pick("Internet server", servers, now, [a](const std::string& v) {
                a->config().set("online", "server", v);
                a->save_config();
            });
        }
#endif
        updates_rows(app);
        rows_.heading("This app");
        rows_.choice("Starts in", {"The game", "The home screen"}, app.config().get("game", "start").value_or("game") == "hub", [a](size_t i) {
            a->config().set("game", "start", i ? "hub" : "game");
            a->save_config();
        });
#if defined(__SWITCH__)
        // (nothing to open a folder or a file with: where they are)
        rows_.info("Data folder", app.data_dir());
        rows_.info("Log", gt3r::log_file::path());
        rows_.info("Version", "GT4 Revisited " GT4R_VERSION ", engine " GT3R_VERSION);
        rows_.info("Settings file", app.config_path());
        return;
#endif
        rows_.action("Data folder", app.data_dir(), "open it", [this, a] { show(*a, a->data_dir()); });
        rows_.action("Screenshots (F12)", "", "open the folder", [this, a] {
            SDL_CreateDirectory((a->data_dir() + "screenshots").c_str());
            show(*a, a->data_dir() + "screenshots");
        });
        const std::string log = gt3r::log_file::path();
        if (!log.empty()) {
            rows_.action("Log of this session", "", "open it", [this, a, log] { show(*a, log); });
            const std::string before = app.data_dir() + log_file_name(true);
            if (gt3r::host_path_exists(before)) rows_.action("Log of the session before", "", "open it", [this, a, before] { show(*a, before); });
            rows_.action("Copy both logs", "to the clipboard", "copy", [this, log, before] { copy_logs(log, before); });
        }
        rows_.info("Version", "GT4 Revisited " GT4R_VERSION ", engine " GT3R_VERSION);
        rows_.info("Settings file", app.config_path());
    }

    // The update check (app/updates.h) and the Discord status (app/presence.h).
    void updates_rows(App& app) {
        App* a = &app;
        Updates& up = updates();
#if defined(__SWITCH__)
        // Switch: no update check (docs/SWITCH.md); the version is under "This app".
        (void)a, (void)up;
        return;
#endif
        rows_.heading("Updates");
        const bool launcher = started_by_launcher(); // (it installs every release: only online play's minimum here, no download)
        rows_.choice(launcher ? "Online version check" : "Check for updates", {"Only when asked", "At startup"}, Updates::enabled(app),
                     [a](size_t i) { Updates::set_enabled(*a, i == 1); });
        rows_.action("Check now", up.status_text(), "ask " + Updates::server(app), [a] { updates().check_now(*a); });
        rows_.info("This version", net::this_version().to_string());
        rows_.info("Latest release", (up.latest().known() ? up.latest().number() : std::string("unknown")) + (up.checked().empty() ? "" : "  (as of " + up.checked() + ")"));
        // (races through the relay server need it; the local network and addresses never do)
        rows_.info("Online play needs", up.min_online().known() ? "version " + up.min_online().number() + " or later" : "any version");
        const gt3r::net::UpdateLinks links = up.links();
        const bool due = up.prompt() != gt3r::net::UpdatePrompt::None;
        if (!launcher)
            rows_.action("Download update", due ? "version " + up.latest().number() : up.known() ? std::string("up to date") : std::string("no release known"), "open the update", [] { updates().open_dialog(); }).enabled = due;
        rows_.action("Release notes", links.notes.empty() ? std::string("not known yet") : links.notes, "open the page", [] { updates().open_notes(); }).enabled = !links.notes.empty();
        if (Presence::supported() && !Presence::app_id(app).empty()) {
            rows_.heading("Discord");
            rows_.choice("Show what you're playing", {"No", "Yes"}, Presence::enabled(app), [a](size_t i) { discord_status().set_enabled(*a, i == 1); });
            // (online through a relay server: the session code, for friends to join with)
            rows_.choice("Show the join code", {"No", "Yes"}, Presence::show_join_code(app), [a](size_t i) { discord_status().set_show_join_code(*a, i == 1); });
            rows_.info("Discord", discord_status().status_text(app));
        }
    }

    void use_save_folder(App& app, const std::string& path) {
        bool its_own = false;
        const std::string why = app.set_save_dir(path, &its_own);
        if (!why.empty()) return say(why, true);
        say((its_own ? "The games already there are used: " : "Games, replays and photos are kept there now: ") + (app.save_dir_chosen() ? app.save_dir() : std::string("the data folder")));
    }

    void show(App& app, const std::string& path) {
        if (app.scripted()) return say("(not opened in a scripted run) " + path);
        if (!gt3r::platform::open_user_folder(path, app.data_dir())) say("It could not be opened: " + path, true);
    }

    void copy_logs(const std::string& now, const std::string& before) {
        std::string text;
        for (const std::string& p : {before, now})
            if (const auto b = gt3r::read_host_file(p)) text += "--- " + fs::path(p).filename().string() + "\n" + std::string(b->begin(), b->end()) + "\n";
        // (the clipboard of a scripted run is left alone)
        if (scripted_ || SDL_SetClipboardText(text.c_str())) say("Copied (" + std::to_string(text.size() / 1024 + 1) + " KB).");
        else say(std::string("Not copied: ") + SDL_GetError(), true);
    }

    // --- Mods ---

    static std::string contents(const gt3r::ModInfo& m) {
        std::string out;
        const auto add = [&out](const std::string& s) { out += (out.empty() ? "" : ", ") + s; };
        if (!m.files.empty()) add(count_text(m.files.size(), "file", "files"));
        if (!m.makers.empty()) add(count_text(m.makers.size(), "maker", "makers"));
        if (!m.cars.empty()) add(count_text(m.cars.size(), "car", "cars"));
        if (m.texture_count() != 0) add(count_text(m.texture_count(), "texture", "textures"));
        return out.empty() ? "nothing this game reads" : out;
    }

    void mods(App& app) {
        App* a = &app;
        rows_.action("Install a mod", gt3r::platform::is_mobile() ? ".zip" : ".zip, or drop it on the window", "choose the file", [this, a] { archive_.open_file(*a, kZipFilters, SDL_arraysize(kZipFilters)); });
#if defined(__SWITCH__)
        rows_.info("Mods folder", app.mods_dir());
#else
        rows_.action("Mods folder", app.mods_dir(), "open it", [this, a] { show(*a, a->mods_dir()); });
#endif
        {
            const settings::Video v = app.video();
            rows_.choice("Texture packs", {"The game's own textures", "The mods' textures"}, v.texture_packs, [a](size_t i) {
                settings::Video n = a->video();
                n.texture_packs = i == 1;
                a->set_video(n);
            });
        }
        rows_.action("Save the game's textures", "for making a pack", "save them", [this, a] {
            question_.ask("Save the game's textures?", {"Every car's, course's and figure's texture as a PNG picture,", "a few minutes and about a gigabyte, into", Ui::elide(dump_dir(*a), 340)}, "Save", "Cancel",
                          [this, a] { dump_.start(*a, dump_dir(*a)); });
        });
        rows_.action("Add a PCSX2 texture pack", "folder or ZIP", "choose a source", [this, a] {
            if (pack_picking_ || job_ || dump_.running()) return;
            question_.ask("Add a PCSX2 texture pack",
                          {"Choose a folder to use it in place, or a ZIP to unpack into Mods."},
                          "Choose ZIP", "Choose folder",
                          [this, a] { archive_.open_file(*a, kZipFilters, SDL_arraysize(kZipFilters)); },
                          [this, a] {
                              if (a->scripted()) {
                                  if (const char* path = SDL_getenv("GT4R_DIALOG")) register_pack(*a, path);
                                  return;
                              }
                              pack_picking_ = gt3r::platform::start_folder_pick(a->window(), "", gt3r::platform::FolderUse::Saves);
                              if (!pack_picking_) say("A folder picker could not be shown.", true);
                          });
        });
        if (!app.vfs() || app.vfs()->mods().empty()) return;
        rows_.heading("The upper one wins where two change the same file");
        for (const settings::ModPlace& place : places(app))
            for (const gt3r::ModInfo& m : app.vfs()->mods())
                if (m.id == place.id) {
                    PageRow& r = rows_.choice(m.version.empty() ? m.name : m.name + "  " + m.version, {"Not used", "Used"}, m.enabled, [a, id = m.id](size_t i) { a->set_mod_enabled(id, i == 1); });
                    r.value = (m.for_disc ? r.value : "For another disc") + "   " + contents(m);
                    r.enabled = true;
                    if (!m.for_disc) r.change = nullptr;
                    r.press = [this, id = m.id] { mod_ = id, message_.clear(), list_row_ = rows_.selected, list_first_ = rows_.scroll.first, rows_.selected = 0, rows_.scroll.first = 0; }, r.press_hint = "open";
                    r.other = [this, a, id = m.id] { ask_remove(*a, id); }, r.other_hint = "remove";
                }
    }

    static std::vector<settings::ModPlace> places(App& app) {
        std::vector<settings::ModPlace> out;
        for (const gt3r::ModInfo& m : app.vfs()->mods()) out.push_back({m.id, m.priority});
        settings::sort_places(out);
        return out;
    }

    const gt3r::ModInfo* find(App& app, const std::string& id) const {
        if (app.vfs())
            for (const gt3r::ModInfo& m : app.vfs()->mods())
                if (m.id == id) return &m;
        return nullptr;
    }

    // One mod's page.
    void mod(App& app) {
        App* a = &app;
        const gt3r::ModInfo* m = find(app, mod_);
        if (!m) {
            mod_.clear();
            return mods(app);
        }
        rows_.heading(m->version.empty() ? m->name : m->name + "  " + m->version);
        const std::string id = m->id;
        if (m->for_disc) rows_.choice("In the game", {"Not used", "Used"}, m->enabled, [a, id](size_t i) { a->set_mod_enabled(id, i == 1); });
        else {
            std::string discs;
            for (const std::string& d : m->discs) discs += (discs.empty() ? "" : ", ") + d;
            rows_.info("For the discs", discs);
        }
        const std::vector<settings::ModPlace> all = places(app);
        size_t at = 0;
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i].id == id) at = i;
        if (at > 0) rows_.action("Move up", "over " + name_of(app, all[at - 1].id), "move", [this, a, all, at] { reorder(*a, all, at, -1); });
        if (at + 1 < all.size()) rows_.action("Move down", "under " + name_of(app, all[at + 1].id), "move", [this, a, all, at] { reorder(*a, all, at, 1); });
#if defined(__SWITCH__)
        rows_.info("Its folder", m->root);
#else
        rows_.action("Its folder", m->root, "open it", [this, a, root = m->root] { show(*a, root); });
#endif
        rows_.action("Remove", "", "remove it", [this, a, id] { ask_remove(*a, id); });
        rows_.info("Holds", contents(*m));
        if (!m->author.empty()) rows_.info("By", m->author);
        for (const std::string& line : Ui::wrap(m->description, 560)) rows_.info(line, "");
        mod_makers(app, *m);
        mod_cars(app, *m);
        mod_events(app, *m);
        if (!m->liveries.empty()) rows_.info("Liveries of mods are not read by this game yet", "");
    }
    // A mod's events (formats/db/mod_events.h): each one's title and hall, or why it is not in the game, and what of its file
    // this game does otherwise or leaves out.
    void mod_events(App& app, const gt3r::ModInfo& m) {
        if (m.events.empty()) return;
        rows_.heading("Its events");
        db::SpecDb* sdb = m.active() ? app.db() : nullptr;
        if (!sdb) {
            rows_.info(count_text(m.events.size(), "event", "events"), m.active() ? "the disc's car database is not read" : "not used");
            return;
        }
        if (sdb->prologue()) {
            rows_.info(count_text(m.events.size(), "event", "events"), "Gran Turismo 4 Prologue takes no mod events");
            return;
        }
        const db::ModEvents& events = sdb->mod_events();
        for (const db::ModEventStatus& e : events.statuses()) {
            if (e.mod != m.id) continue;
            const db::ModEventSeries* s = e.loaded() ? events.series_of(e.series + "_0000") : nullptr;
            std::string name = s ? s->title : e.file.substr(e.file.find_last_of("/\\") + 1);
            std::string where = e.error;
            if (s) {
                const db::ModEventHall h = db::mod_event_hall(s->league);
                where = std::string("in the ") + (h == db::ModEventHall::Extreme ? "Extreme" : h == db::ModEventHall::Professional ? "Professional" : "Beginner") +
                        " Hall, " + count_text(s->races.size(), "race", "races");
            }
            rows_.info(name, e.loaded() && !e.warnings.empty() ? where + "; " + e.warnings.front() : where);
            if (e.loaded())
                for (size_t i = 1; i < e.warnings.size() && i < 6; ++i) rows_.info("", e.warnings[i]);
        }
    }
    // A mod's makers (formats/db/mod_makers.h): each one's name, or why it is not in the game.
    void mod_makers(App& app, const gt3r::ModInfo& m) {
        if (m.makers.empty()) return;
        rows_.heading("Its makers");
        db::SpecDb* sdb = m.active() ? app.db() : nullptr;
        if (!sdb) {
            rows_.info(count_text(m.makers.size(), "maker", "makers"), m.active() ? "the disc's car database is not read" : "not used");
            return;
        }
        if (sdb->prologue()) {
            rows_.info(count_text(m.makers.size(), "maker", "makers"), "Gran Turismo 4 Prologue takes no mod makers");
            return;
        }
        for (const db::ModMakers::Status& s : sdb->mod_makers().statuses()) {
            if (s.mod != m.id) continue;
            const db::ModMakerDef* def = s.error.empty() ? sdb->mod_makers().by_key(s.key) : nullptr;
            const bool replaced = s.error.empty() && def && def->file != s.file; // (a later mod's file of the same key)
            rows_.info(s.name.empty() ? s.key : s.name, !s.error.empty() ? s.error : replaced ? "replaced by " + def->mod + "'s" : s.warnings.empty() ? "in the game" : "in the game; " + s.warnings.front());
            if (s.error.empty())
                for (size_t i = 1; i < s.warnings.size() && i < 4; ++i) rows_.info("", s.warnings[i]);
        }
    }
    // A mod's cars (formats/db/mod_cars.h): each one's name, or why it is not in the game.
    void mod_cars(App& app, const gt3r::ModInfo& m) {
        if (m.cars.empty()) return;
        rows_.heading("Its cars");
        db::SpecDb* sdb = m.active() ? app.db() : nullptr;
        if (!sdb) {
            rows_.info(count_text(m.cars.size(), "car", "cars"), m.active() ? "the disc's car database is not read" : "not used");
            return;
        }
        if (sdb->prologue()) {
            rows_.info(count_text(m.cars.size(), "car", "cars"), "Gran Turismo 4 Prologue takes no mod cars");
            return;
        }
        for (const db::ModCarStatus& c : sdb->mod_cars().statuses()) {
            if (c.mod != m.id) continue;
            rows_.info(c.name.empty() ? c.label : c.name, c.loaded() ? (c.warnings.empty() ? "in the game" : "in the game; " + c.warnings.front()) : c.error);
            if (c.loaded())
                for (size_t i = 1; i < c.warnings.size() && i < 4; ++i) rows_.info("", c.warnings[i]);
        }
    }

    std::string name_of(App& app, const std::string& id) const {
        const gt3r::ModInfo* m = find(app, id);
        return m ? m->name : id;
    }

    void reorder(App& app, const std::vector<settings::ModPlace>& all, size_t at, int direction) {
        for (const settings::ModPlace& p : settings::move_mod(all, at, direction)) {
            const std::string path = app.mods_dir() + "/" + p.id + "/mod.ini";
            const std::optional<Bytes> was = gt3r::read_host_file(path);
            const std::string text = settings::with_priority(was ? std::string_view(reinterpret_cast<const char*>(was->data()), was->size()) : std::string_view(), p.priority);
            if (!gt3r::write_host_file(path, gt3r::ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size()))) return say("It could not be written: " + path, true);
        }
        app.rescan_mods();
    }

    void ask_remove(App& app, const std::string& id) {
        App* a = &app;
        const gt3r::ModInfo* m = find(app, id);
        if (!m) return;
        question_.ask("Remove " + m->name + "?", {"Its folder and everything in it is deleted:", Ui::elide(m->root, 340)}, "Remove", "Keep", [this, a, id] {
            std::string error;
            a->course_ahead().forget(); // (it may be reading the mod's files)
            if (gt3r::remove_mod_folder(a->mods_dir(), id, &error)) say("Removed.");
            else say(error, true);
            mod_.clear();
            a->rescan_mods();
        });
    }

    void install(App& app, const std::string& path) {
        if (job_ || dump_.running()) return;
        page_ = kMods, mod_.clear(), on_tabs_ = false;
        say("");
        job_ = std::make_unique<InstallJob>(path, app.mods_dir(), app.data_dir() + "mods-staging");
    }

    void register_pack(App& app, const std::string& picked) {
        if (job_ || dump_.running() || !app.disc() || !app.vfs()) return;
        std::string error;
        const auto serial = gt3r::texture_pack::pcsx2_serial(app.disc()->info().serial);
        const auto id = gt3r::texture_pack::register_pcsx2_pack(app.mods_dir(), picked, serial, error);
        if (id.empty()) return say(error, true);
        app.config().set(app.vfs()->mods_section(), id, "on");
        app.save_config();
        app.rescan_mods();
        say("Texture pack added.");
    }

    static std::string dump_dir(App& app) { return app.data_dir() + "textures/" + app.disc()->info().key; }

    void poll(App& app) {
        std::string path, error;
        if (archive_.take(path, error)) {
            if (!error.empty()) say(error, true);
            else if (!path.empty()) install(app, path);
        }
        if (folder_.take(path, error)) {
            if (!error.empty()) say(error, true);
            else if (!path.empty()) use_save_folder(app, path);
        }
        if (pack_picking_) {
            if (const auto answer = gt3r::platform::take_folder_pick()) {
                pack_picking_ = false;
                using Kind = gt3r::platform::FolderAnswer::Kind;
                if (answer->kind == Kind::Picked) register_pack(app, answer->path);
                else if (answer->kind != Kind::Cancelled) say("Could not keep access to the selected folder.", true);
            }
        }
        if (dump_.finished()) {
            std::string message = dump_.message();
            const bool ok = dump_.ok();
            dump_.close(app);
            say(message, !ok);
        }
        if (!job_) return;
        switch (job_->stage()) {
        case InstallJob::Stage::Planned: {
            if (question_.open() || asked_) break;
            const gt3r::ModArchivePlan& plan = job_->plan();
            bool replaces = false;
            std::vector<std::string> lines;
            for (const gt3r::ArchiveMod& m : plan.mods) {
                replaces = replaces || m.replaces;
                if (lines.size() < 6) lines.push_back(m.name + (m.version.empty() ? "" : " " + m.version) + (m.replaces ? "  (replaces " + (m.installed_version.empty() ? std::string("the one there") : m.installed_version) + ")" : ""));
            }
            if (!replaces) {
                job_->install();
                break;
            }
            asked_ = true;
            question_.ask("Replace what is installed?", lines, "Replace", "Cancel", [this] { job_->install(), asked_ = false; });
            break;
        }
        case InstallJob::Stage::Done: {
            std::string names;
            for (const gt3r::ArchiveMod& m : job_->plan().mods) names += (names.empty() ? "" : ", ") + m.name;
            job_.reset();
            app.rescan_mods();
            say("Installed: " + names);
            break;
        }
        case InstallJob::Stage::Failed:
            say("Not installed: " + job_->error(), true);
            job_.reset();
            break;
        default: break;
        }
        if (job_ && asked_ && !question_.open() && job_->stage() == InstallJob::Stage::Planned) job_.reset(), asked_ = false; // (cancelled)
    }

    struct Known {
        std::string path;
        bool there = false;
        std::optional<gt3r::platform::DiscRecord> record;
    };

    bool scripted_ = false;
    int page_ = 0, list_row_ = 0, list_first_ = 0;
    bool on_tabs_ = false, look_again_ = true, discs_known_ = false, message_bad_ = false, previewing_ = false, asked_ = false;
    bool song_list_ = false, music_picking_ = false, music_refused_ = false; // (Your music)
    PageRows rows_;
    UiRect tabs_[kPages];
    PageQuestion question_;
    std::vector<Known> discs_;
    FileWindow archive_, folder_;
    bool pack_picking_ = false;
    std::unique_ptr<InstallJob> job_;
    TextureDump dump_;
    std::string install_, message_, mod_;
    // Your cameras: the camera whose page is open (0: the list), one to select in the list, a new one the editor may save.
    int camera_page_ = 0, select_camera_ = 0, new_camera_ = 0;
    FileWindow camera_file_;
    bool camera_import_ = false;
    std::vector<gt3r::race::CustomCamera> camera_export_;
    bool naming_ = false, naming_started_ = false;
    int naming_id_ = 0;
    std::string typed_text_;
    gt3r::TextKeyboard keys_;
    gt3r::TextKeyboard::Result typed_ = gt3r::TextKeyboard::Result::None;
    SDL_Window* window_ = nullptr;
};

} // namespace

std::unique_ptr<Screen> make_settings_screen(App& app, int page, const std::string& install) { return std::make_unique<SettingsScreen>(app, page, install); }

} // namespace gt4r
