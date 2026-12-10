#pragma once
// The game's pages with a button of GT4 Revisited's own beside or over them (app/screen_menu_viewer.cpp draws and uses it):
//   - GT4R menu, which leaves the game for the app's own menu underneath it (the game saved first): beside the title (Arcade's
//     top page, arcade TopRoot; Prologue's board, prologue SchoolRoot, which is also its School Mode's home) and Gran Turismo
//     mode's home, its map (gtmode TopRoot), where its races and pages come back to;
//   - Controller Settings, in place of the Options' controller pages' tables (option KeyconfigRoot, ControllerRoot,
//     SteeringRoot): the app's own controls over the game;
//   - Display Settings, in place of the Options' Screen page's table (option ScreenRoot: 16:9, the picture's vertical and
//     horizontal place, 480p / 1080i): the app's own Settings > Display, which decides the picture's shape and size.

#include <string_view>

namespace gt4r::menu {

enum class AppButton { None, Menu, Keys, Display };

inline AppButton app_button(std::string_view project, std::string_view page) {
    if ((project == "arcade" && page == "TopRoot") || (project == "prologue" && page == "SchoolRoot") || (project == "gtmode" && page == "TopRoot"))
        return AppButton::Menu;
    if (project == "option" && (page == "KeyconfigRoot" || page == "ControllerRoot" || page == "SteeringRoot")) return AppButton::Keys;
    if (project == "option" && page == "ScreenRoot") return AppButton::Display;
    return AppButton::None;
}

// Whether Select does what the button does, on a page with one: only where the page's scripts do nothing with Select.
// Arcade's top page has no use for it; Prologue's board takes it while the focus is in its ring of signs (`in_ring`: between
// the status and the tests), and the button is hidden then. Gran Turismo mode's map reads it (0xFF63) only as the first and last
// key of its button code (16 keys; 10,000,000 credits once more than 365 days have passed): Select is the button's there, so that
// code cannot be entered. The Driving Missions page (MissionRoot) has a code that does the same, and the license and event pages
// have theirs: Select is the page's on all of them. The controller pages: Select opens Controller Settings; the Screen page,
// Display Settings.
inline bool select_is_app_button(std::string_view project, std::string_view page, bool in_ring) {
    switch (app_button(project, page)) {
    case AppButton::Keys:
    case AppButton::Display: return true;
    case AppButton::Menu: return project != "prologue" || !in_ring;
    default: return false;
    }
}

// Where the GT4R menu button goes over the page when the window has no room beside or under it: its top left corner in page
// units (640 x 480). In the page's upper left corner, where the title has only its background and the map scrolls under it; on
// Prologue's board inside the corner of its ring of signs, beside the logo.
struct OverPage {
    float x, y;
};
inline OverPage app_button_over_page(std::string_view project) {
    return project == "prologue" ? OverPage{96, 86} : OverPage{8, 8};
}

} // namespace gt4r::menu
