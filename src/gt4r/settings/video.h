#pragma once

// The display's settings ([video] in config.ini): what is read at the start and what the Settings page changes. Pure (no window):
// the app applies them (app/app.cpp).
//
//   [video]
//   fullscreen = off         ; on | off (F11 changes it too)
//   aspect = fill            ; fill | 16:9 | 4:3 (a config without it, or with another word: fill)
//   stretch_images_to_16_9 = auto ; auto (on while an enabled mod has pictures squeezed for it) | on | off: a mod's pictures
//                            ; drawn narrow for a TV that stretches the console's picture to 16:9, each drawn 4/3 wider
//   split_screen = stacked   ; stacked | side_by_side: a two-player race's halves (side by side needs a picture of 16:9 or wider)
//   vsync = on               ; on | off
//   limit_60fps = off        ; on: displays faster than 60 Hz get about 60 frames a second
//   show_fps = off           ; on: the frames drawn a second in the top left corner
//   fps_resolution = off     ; on: with show_fps, the 3D resolution now beside them (Developer tools)
//   msaa = 4                 ; 1 | 2 | 4 | 8 (phones and tablets: 2)
//   anisotropy = 4           ; 1 | 2 | 4 | 8 | 16
//   render_scale = auto      ; auto | 0.5 .. 4.0, the 3D views' size beside the screen's
//   dynamic_resolution = off ; on: lowered to keep the frame rate (phones and tablets: on)
//   gamma = 1.00             ; 0.50 .. 2.00, above 1 lighter
//   menu_models = screen     ; screen (the 3D resolution, render_scale) | console (640x448): the cars and prizes in the menus
//   gpu = auto               ; auto | gles | gles_driver | off (the 2D pages only); taken at the start
//   loading_page = quick     ; quick | original: the pages between menu projects and before a race
//   texture_packs = on       ; off: the game's own textures
//   car_detail = full        ; original: the game's | high: more than that while the frame rate holds | full: every car's nearest model
//                            ; (phones and tablets: high)
//   reflections = high       ; high: the road's and the cars' reflection pictures at the 3D resolution, the cars' to 600 m,
//                            ; the cars' cube blurred to half the original's softness (View3D::render_env_cube)
//                            ; | original: the game's sizes, the cars' to 200 m
//   showroom_wheels = on     ; on: cars up close in races get the car menus' rims and tires (phones and tablets: off)

#include "platform/aspect.h"
#include "render/detail_budget.h"
#include "platform/render_scale.h"

#include <optional>
#include <string>
#include <vector>

namespace gt3r {
class IniDocument;
}

namespace gt4r::settings {

enum class Gpu { Automatic, Gles, GlesDriver, Off };
// Stretch images to 16:9: Automatic while an enabled mod has pictures squeezed for a 16:9 TV (squeezed_for_16_9).
enum class Stretch { Automatic, On, Off };
// The race cars' models: the game's choice by their size on screen, more than that while the frame rate holds, or every car's
// nearest model in every view (the shared engine's render::CarDetail, render/detail_budget.h).
using CarDetail = gt3r::render::CarDetail;

// Nintendo Switch (docs/SWITCH.md): the original's quality everywhere and no anti-aliasing, for the frame rate.
#if defined(__SWITCH__)
inline constexpr bool kSwitchDefaults = true;
#else
inline constexpr bool kSwitchDefaults = false;
#endif

struct Video {
    bool fullscreen = false, vsync = true, limit_60fps = false, show_fps = false;
    bool fps_resolution = false; // the frame rate counter shows the 3D resolution too (Developer tools)
    bool dynamic_resolution = gt3r::platform::is_mobile(), sharp_menu_models = true, texture_packs = true;
    // Stretch images to 16:9: a mod's pictures drawn narrow for a TV that stretches the console's picture to 16:9 (4/3 wider in shape
    // than the disc's) drawn 4/3 wider about their middles, in their shape (app/picture_shape.h); the pages and everything else as they are.
    Stretch stretch_16_9 = Stretch::Automatic;
    bool quick_loading = true; // the loading pages: quick (a short dip to black) or the original's
    // Race cars' nearest wheels and tires are their showroom models' (race::CarVisual::Options::showroom_car), read as a race
    // loads; off: the race models' (a picture on a disc for the rim).
    bool showroom_wheels = !gt3r::platform::is_mobile();
    // Reflection quality: the road's reflection picture and the cars' reflection cube at the 3D picture's resolution (their sizes
    // against the view as the original's against its frame; gt3r::race::wet_road_size), or at the game's own sizes. (Taken at
    // each picture.)
    bool sharp_reflections = !gt3r::platform::is_mobile(); // (High on computers, Original on phones and tablets)
    CarDetail car_detail = kSwitchDefaults ? CarDetail::Original : gt3r::render::default_car_detail(gt3r::platform::is_mobile()); // (taken at each picture)
    int msaa = kSwitchDefaults ? 1 : gt3r::platform::default_msaa(gt3r::platform::is_mobile()), anisotropy = 4;
    std::optional<float> render_scale; // none: automatic
    float gamma = 1.0f;
    gt3r::platform::Aspect aspect = gt3r::platform::Aspect::Fill; // (16:9 and 4:3 are the player's choices)
    // A two-player race's halves: one above the other, or side by side (a picture narrower than 16:9: above each other all the same).
    bool split_side_by_side = false;
    Gpu gpu = Gpu::Automatic; // (the Switch: always deko3d, its SDL_GPU driver; OpenGL ES only when deko3d does not start)

    bool operator==(const Video&) const = default;
    static Video load(const gt3r::IniDocument& config);
    // Writes what differs from what the document holds (the rest stays as it is, also where it is not written).
    void save(gt3r::IniDocument& config) const;
};

// The settings as config.ini's [video] words, for the log: "fullscreen off, vsync on, msaa 4, ... gpu auto" (show_fps and
// loading_page left out: they do not change the 3D picture or its cost).
std::string describe(const Video& v);

// The game's picture in a window of pw x ph pixels: its width in UI units (360 tall, even). 640 at 16:9 and 480 at 4:3, letterboxed;
// with fill the window's shape up to 4:1. `view`: a race's or replay's picture, which fill takes down to 1:1 (the 3D view and the
// display fill a screen squarer than 4:3); else (the menus' pages) never narrower than 4:3, with bars above and below.
int picture_width(gt3r::platform::Aspect a, int pw, int ph, bool view);
constexpr int kNarrowestView = 360; // 1:1

// The frames a second to draw on a display of `hz` with the limit: every second, third ... refresh, as near 60 as that comes from
// above (144 Hz: 72, 120: 60, 90: 90). 0: every refresh.
double limited_rate(double hz, bool limit);

// The 3D resolution's choices on a screen: 50% to what it allows (`limit`, platform::supersample_limit), the automatic one at its
// own place among them. `auto_top`: how far up dynamic resolution may take the automatic one.
struct Resolution {
    std::optional<float> scale; // none: automatic
    std::string name;           // "75%", "Automatic (100%)"
};
std::vector<Resolution> resolutions(float auto_scale, float auto_top, float limit);
// The choice nearest a configured scale.
size_t resolution_index(const std::vector<Resolution>& list, std::optional<float> scale);

std::string percent(float v);

} // namespace gt4r::settings
