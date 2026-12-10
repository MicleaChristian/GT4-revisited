// The game's pages with a button of the app's own (menu/app_button.h): GT4R menu beside the title and Gran Turismo mode's map,
// Controller Settings on the Options' controller pages, Display Settings on its Screen page, and where Select does the same.

#include "test_framework.h"

#include "gt4r/menu/app_button.h"

using namespace gt4r::menu;

TEST(menu_app_button_pages) {
    CHECK(app_button("arcade", "TopRoot") == AppButton::Menu);     // the title
    CHECK(app_button("prologue", "SchoolRoot") == AppButton::Menu); // Prologue's board, School Mode's home
    CHECK(app_button("gtmode", "TopRoot") == AppButton::Menu);     // Gran Turismo mode's map
    CHECK(app_button("arcade", "GameRoot") == AppButton::None);
    CHECK(app_button("gtmode", "HomeRoot") == AppButton::None);
    CHECK(app_button("event", "TopRoot") == AppButton::None);
    CHECK(app_button("option", "KeyconfigRoot") == AppButton::Keys);
    CHECK(app_button("option", "ControllerRoot") == AppButton::Keys);
    CHECK(app_button("option", "SteeringRoot") == AppButton::Keys);
    CHECK(app_button("option", "ScreenRoot") == AppButton::Display);
    CHECK(app_button("option", "MonitorRoot") == AppButton::None);
    CHECK(app_button("option", "TopRoot") == AppButton::None);
}

TEST(menu_app_button_select) {
    CHECK(select_is_app_button("arcade", "TopRoot", false));
    CHECK(select_is_app_button("prologue", "SchoolRoot", false));
    CHECK(!select_is_app_button("prologue", "SchoolRoot", true)); // (the ring of signs takes Select)
    CHECK(select_is_app_button("gtmode", "TopRoot", false));      // (as on the title)
    CHECK(select_is_app_button("option", "KeyconfigRoot", false));
    CHECK(select_is_app_button("option", "ScreenRoot", false));
    CHECK(!select_is_app_button("arcade", "GameRoot", false));
    // Over the page: the upper left corner; on Prologue's board inside its ring of signs (the top row's end at page y 77, the left
    // column's at x 75) and above the logo's top (y 117).
    CHECK(app_button_over_page("arcade").x < 20 && app_button_over_page("arcade").y < 20);
    CHECK(app_button_over_page("gtmode").x < 20 && app_button_over_page("gtmode").y < 20);
    CHECK(app_button_over_page("prologue").x > 75 && app_button_over_page("prologue").y > 77 && app_button_over_page("prologue").y + 29.4f <= 117);
}
