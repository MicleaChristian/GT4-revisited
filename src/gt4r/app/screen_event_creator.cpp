// Event creator: the player's own Gran Turismo mode events, made here and played in Gran Turismo mode (formats/db/mod_events.h,
// docs/PLAYING.md "Mod events").
//
// The events are a mod of the player's, mods/my_events/: one events/<id>.ini each, its banner in pictures/<id>.png (640 x 285)
// and its ticket in pictures/<id>_icon.png (296 x 132). Every change is written as it is made; the mods are read again when the
// creator closes, and Gran Turismo mode lists the events in their hall from then on. The choices come off the open disc: its
// courses, its cars (mod cars too), the versions of each car its races field, the tune shops' parts that fit a car.
//
// Pages: the player's events; an event (title, description, banner, ticket, hall, single races or a championship, its car rules,
// prizes, opponents and races); a race (course, laps, the drivers' skill, its own opponents or the event's, how many race you,
// the start, tire wear, the grid and your place on it); a lineup (the event's opponents, or a race's own) and a car of it (the
// car, its version: as sold, as one of the disc's races fields it, or tuned with parts of your choice; its color and place in
// the list); the prizes (per place, the champion's bonus, a prize car); a championship's points; the car rules and the list of
// the cars allowed. "Put back" on an editing page restores what the page opened on.
//
// Export .zip writes the event as a mod of its own (formats/db/mod_events.h mod_event_zip) that the Mods page installs.

#include "gt4r/app/app.h"
#include "gt4r/app/car_picker.h"
#include "gt4r/app/page.h"

#include "app/text_keyboard.h"
#include "base/file.h"
#include "base/log.h"
#include "formats/png_reader.h"
#include "game/data/mod_events.h"
#include "gt4r/formats/db/mod_events.h"
#include "gt4r/formats/db/race_events.h"
#include "gt4r/formats/db/race_labels.h"
#include "gt4r/menu/runtime.h"
#include "gt4r/menu/save_editor.h"
#include "gt4r/script/vm.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <set>
#include <utility>

namespace gt4r {

namespace {

using gt3r::data::ModEventCar;
using gt3r::data::ModEventDef;
using gt3r::data::ModEventPrize;
using gt3r::data::ModEventRace;
using gt3r::data::ModEventTune;
using script::Value;

constexpr const char* kModId = "my_events";
constexpr int kMaxOpponents = 5;  // a race of this game races six cars, the player's included
constexpr int kMaxGridPlaces = 6; // a championship's points: a place each
constexpr size_t kMaxPool = 32;
constexpr int kMaxLaps = 99;
constexpr u32 kPrizeStep = 500;
constexpr SDL_DialogFileFilter kPngFilters[] = {{"Pictures (.png)", "png"}};
constexpr SDL_DialogFileFilter kZipFilters[] = {{"Mods (.zip)", "zip"}};

std::string money(u32 cr) {
    std::string s = std::to_string(cr);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return s + " Cr.";
}
std::string ordinal(int n) {
    const char* sfx = (n % 100) / 10 == 1 ? "th" : n % 10 == 1 ? "st" : n % 10 == 2 ? "nd" : n % 10 == 3 ? "rd" : "th";
    return std::to_string(n) + sfx;
}
std::string count_of(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }
bool is_tune(const ModEventCar& c) { return c.label.rfind("tune:", 0) == 0; }

// One of an event's pictures (the banner or the ticket): its saved file, a new one not written yet, or none.
struct EventPicture {
    int w, h;
    const char* suffix;        // pictures/<id><suffix>.png
    std::string saved;         // the host path of the saved file ("" none)
    std::optional<Bytes> png;  // a new one (w x h), written at the next save
    bool removed = false;
    SDL_Texture* tex = nullptr;
    bool tex_dirty = true;

    EventPicture(int w_, int h_, const char* s) : w(w_), h(h_), suffix(s) {}
    EventPicture(const EventPicture&) = delete;
    EventPicture& operator=(const EventPicture&) = delete;
    ~EventPicture() { drop_texture(); }
    void drop_texture() {
        if (tex) SDL_DestroyTexture(tex), tex = nullptr;
        tex_dirty = true;
    }

    std::string rel(const std::string& id) const { return "pictures/" + id + suffix + ".png"; }
    void open(const std::string& path) { saved = path, png.reset(), removed = false, drop_texture(); }
    bool has() const { return png || (!removed && !saved.empty() && gt3r::host_path_exists(saved)); }
    std::string state() const { return png ? "New picture" : has() ? "Chosen" : "None"; }
    // Its file's bytes: the new one, or the saved one.
    std::optional<Bytes> bytes() const {
        if (png) return png;
        return has() ? gt3r::read_host_file(saved) : std::nullopt;
    }
    void set(Bytes b) { png = std::move(b), removed = false, drop_texture(); }
    void remove() { png.reset(), removed = true, drop_texture(); }
    // Written under the mod's folder (a new one), or deleted (removed); `field` the event's name for it.
    bool save(const std::string& dir, const std::string& id, std::string& field) {
        const std::string r = rel(id);
        if (png) {
            gt3r::host_make_dir(dir + "/pictures");
            if (!gt3r::write_host_file(dir + "/" + r, *png)) return false;
            png.reset();
            field = r, saved = dir + "/" + r;
        } else if (removed) {
            if (!saved.empty()) gt3r::host_remove(saved);
            field.clear(), saved.clear();
        } else if (!has()) {
            field.clear();
        }
        removed = false;
        return true;
    }
    void draw(SDL_Renderer* renderer, const SDL_FRect& dst) {
        if (tex_dirty) {
            tex_dirty = false;
            if (std::optional<Bytes> b = bytes()) try {
                    const gt3r::PngImage img = gt3r::decode_png(*b, 4096);
                    tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, int(img.width), int(img.height));
                    if (tex) SDL_UpdateTexture(tex, nullptr, img.rgba.data(), int(img.width * 4)), SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);
                } catch (const std::exception&) {
                }
        }
        if (tex) SDL_RenderTexture(renderer, tex, nullptr, &dst);
    }
};

class EventCreatorScreen : public Screen {
public:
    explicit EventCreatorScreen(App& app) : app_(app) {
        db::SpecDb* sdb = app.db();
        if (!sdb || !app.vfs()) throw FormatError("This disc's database is not read yet.");
        if (sdb->prologue()) throw FormatError("Gran Turismo 4 Prologue has no Gran Turismo mode to add events to.");
        cars_ = CarCatalog::of(app);
        read_disc(app);
        read_events();
        pages_.emplace_back(Page::List);
    }

    ~EventCreatorScreen() override {
        if (dirty_ && pages_.size() > 1) persist();
        flush();
    }

    void update(App& app, double) override {
        if (typing_ != Typing::None) return edit_text(app);
        take_files(app);
        if (pages_.size() > 1 && dirty_) persist();
        PageState& p = pages_.back();
        build(p);
        p.rows.update(app);
        if (go_) {
            const std::function<void()> go = std::exchange(go_, {});
            go();
            return;
        }
        if (app.menu().pressed(PadButton::Triangle)) back();
    }

    void on_event(App&, const SDL_Event& e) override {
        if (typing_ == Typing::None) return;
        if (e.type == SDL_EVENT_TEXT_INPUT) keys_.close(); // (a real keyboard types: ours is not needed)
        const gt3r::TextKeyboard::Result r = gt3r::text_field_event(e, typed_text_, !keys_.is_open());
        if (r != gt3r::TextKeyboard::Result::None) typed_ = r;
    }

    void render(App& app, Ui& ui) override {
        PageState& p = pages_.back();
        build(p);
        if (typing_ != Typing::None && keys_.is_open()) {
            page_header(app, ui, "EVENT CREATOR", typing_label_);
            return keys_.draw(ui, typed_text_);
        }
        page_header(app, ui, "EVENT CREATOR", title(p));
        p.rows.render(ui, {20, 28, 380, 17 * 18 + 1});
        side(app, ui, p);
        if (typing_ != Typing::None) note_ = "Type, then Enter (Esc: cancel): " + typed_text_ + "_";
        const std::string hint = p.rows.hint();
        ui.footer(hint + (hint.empty() ? "" : "  ") + "{Triangle}: back");
    }

private:
    enum class Page { List, Event, Race, Pool, Entry, Prizes, Points, Rules, Allowed, Courses };
    enum class Typing { None, Title, Description, Sum };
    struct PageState {
        Page kind = Page::List;
        int race = -1;  // Race, Pool (-1: the event's opponents), Courses
        int entry = -1; // Entry
        PageRows rows;
        std::optional<ModEventDef> opened; // the event as an editing page found it (Put back)
        explicit PageState(Page k = Page::List, int r = -1, int e = -1) : kind(k), race(r), entry(e) {}
    };
    struct Version {
        std::string label, name; // an ENEMY_CARS label ("" as sold) and "As in Sunday Cup"
    };

    // ---- The disc ------------------------------------------------------------------------------------------------------
    void read_disc(App& app) {
        gt3r::Vfs* vfs = app.vfs();
        const auto read = [vfs](const std::string& path) { return vfs->read(path); };
        menu::SaveEditor editor(read, menus_config(app, "boot"));
        editor.start(menu::GameState{});
        const db::RaceEvents rows(*app.db(), read);
        const std::string region = app.disc() ? app.disc()->info().region : std::string("us");
        std::set<std::string> seen;
        for (const menu::SaveEditor::Course& c : editor.courses()) {
            if (!seen.insert(c.label).second || !vfs->exists("crs/" + c.label)) continue;
            courses_.push_back({c.label, can_show(c.name) ? c.name : c.label});
        }
        for (const db::CourseEntry& c : app.db()->courses())
            if (!seen.count(c.label) && !c.name.empty() && can_show(c.name) && c.label.rfind("l_", 0) != 0 && vfs->exists("crs/" + c.label))
                seen.insert(c.label), courses_.push_back({c.label, c.name});
        if (courses_.empty() || cars_->cars().empty()) throw FormatError("This disc has no courses or cars to race.");
        // The versions of each car the disc's Gran Turismo mode races field (their ENEMY_CARS rows), named after a race.
        for (const menu::SaveEditor::EventList& l : editor.events())
            for (const menu::SaveEditor::Event& e : l.events)
                for (const menu::SaveEditor::EventRace& r : e.races)
                    for (const std::string& label : db::race_labels(r.label, region))
                        if (std::optional<db::RaceEvent> ev = rows.event(label)) {
                            for (const db::Opponent& o : rows.pool(*ev)) {
                                if (o.enemy.empty() || !cars_->find(o.car) || enemy_car_.count(o.enemy)) continue;
                                enemy_car_[o.enemy] = o.car;
                                versions_[o.car].push_back({o.enemy, "As in " + (can_show(e.name) ? e.name : e.code)});
                            }
                            break;
                        }
        // What the disc's races pay at most (the limit for an event's prizes), and whether any race has tire wear.
        for (const std::string& label : rows.labels())
            if (std::optional<db::RaceEvent> e = rows.event(label)) {
                for (size_t k = 0; k < 6; ++k) max_prize_ = std::max<u32>(max_prize_, u32(e->prize[k]) * 100);
                max_bonus_ = std::max<u32>(max_bonus_, u32(std::max<s16>(e->prize_x2c, 0)) * 100);
                if (e->bytes.size() > 0x4F && e->bytes[0x4F]) wear_ = true;
            }
        if (!max_prize_) max_prize_ = 100000;
        if (!max_bonus_) max_bonus_ = 100000;
        // The first race of each hall: a new event's opponents.
        for (int h = 0; h < 3; ++h) {
            const char* code = h == 0 ? "am_sunday_0001" : h == 1 ? "pr_clubman_0001" : "ex_gtallstar_1001";
            if (std::optional<db::RaceEvent> e = rows.event(code))
                for (const db::Opponent& o : rows.pool(*e))
                    if (!o.enemy.empty() && cars_->find(o.car)) hall_field_[h].push_back({o.enemy, o.paint < 0 ? 0xFFFFFFFFu : u32(o.paint)});
        }
        if (const db::Table* t = app.db()->table("ALLOW_ENTRY")) list_room_ = t->row_size() / 8;
    }

    std::string mod_dir() const { return app_.mods_dir() + "/" + kModId; }
    void read_events() {
        std::vector<std::string> failed;
        events_ = db::read_mod_event_folder(mod_dir(), &failed);
        for (const std::string& f : failed) LOG_WARN("Event creator: %s", f.c_str());
    }

    // The menus, for what the course data says (its field) and the game's championship points.
    menu::Runtime* menus() {
        if (!menus_) try {
                gt3r::Vfs* vfs = app_.vfs();
                menus_ = std::make_unique<menu::Runtime>([vfs](const std::string& path) { return vfs->read(path); }, menus_config(app_, "boot"));
                menus_->boot();
            } catch (const std::exception& e) {
                LOG_WARN("Event creator: menus: %s", e.what());
            }
        return menus_.get();
    }
    // The opponents a course holds (MCourseData.GetMaxCarNum less the player's car), at most a race's five.
    int course_room(const std::string& course) {
        if (const auto it = rooms_.find(course); it != rooms_.end()) return it->second;
        int n = kMaxOpponents + 1;
        if (menu::Runtime* rt = menus()) try {
                script::Vm& vm = rt->vm();
                const Value a[1] = {Value::string(course)};
                n = int(vm.call(vm.lookup("main::menu::MCourseData::GetMaxCarNum"), a).as_float());
            } catch (const std::exception& e) {
                LOG_WARN("Event creator: the course's field: %s", e.what());
            }
        return rooms_[course] = std::clamp(n - 1, 1, kMaxOpponents);
    }
    int game_points(int place) {
        if (menu::Runtime* rt = menus()) return rt->points_for_place(place);
        return 0;
    }

    std::string course_name(const std::string& label) const {
        for (const auto& [l, n] : courses_)
            if (l == label) return n;
        return label;
    }
    const ModEventTune* tune(const std::string& name) const {
        for (const ModEventTune& t : ed_.tunes)
            if (t.name == name) return &t;
        return nullptr;
    }
    ModEventTune* tune(const std::string& name) { return const_cast<ModEventTune*>(std::as_const(*this).tune(name)); }
    std::string entry_car(const ModEventCar& c) const {
        if (is_tune(c)) {
            const ModEventTune* t = tune(c.label.substr(5));
            return t ? t->car : std::string();
        }
        if (const auto it = enemy_car_.find(c.label); it != enemy_car_.end()) return it->second;
        return c.label;
    }
    std::vector<Version> versions(const std::string& car) const {
        std::vector<Version> out = {{"", "As sold"}};
        if (const auto it = versions_.find(car); it != versions_.end()) out.insert(out.end(), it->second.begin(), it->second.end());
        out.push_back({"tune:", "Your tune"});
        return out;
    }
    std::string entry_name(const ModEventCar& c) const {
        std::string out = cars_->name(entry_car(c));
        if (is_tune(c)) return out + ", tuned";
        if (enemy_car_.count(c.label))
            for (const Version& v : versions(entry_car(c)))
                if (v.label == c.label) return out + ", " + v.name.substr(6);
        return out;
    }
    std::string paint_name(const std::string& car, u32 paint) {
        if (paint == 0xFFFFFFFFu) return "Drawn at the start";
        const std::vector<CarCatalog::Paint>& p = cars_->paints(car);
        return paint < p.size() ? p[paint].name : "Color " + std::to_string(paint + 1);
    }

    // The lineup a Pool or Entry page edits: the event's opponents (race -1) or a race's own.
    std::vector<ModEventCar>& pool(int race) { return race < 0 || race >= int(ed_.races.size()) ? ed_.field : ed_.races[size_t(race)].opponents; }
    const std::vector<ModEventCar>& race_pool(const ModEventRace& r) const { return !ed_.championship && !r.opponents.empty() ? r.opponents : ed_.field; }
    int racing_you(const ModEventRace& r) {
        const int most = course_room(r.course);
        const int n = r.cars > 0 ? r.cars : std::min(int(race_pool(r).size()), kMaxOpponents);
        return std::clamp(n, 1, most);
    }

    // ---- Pages ---------------------------------------------------------------------------------------------------------
    std::string title(const PageState& p) const {
        const std::string t = ed_.title;
        switch (p.kind) {
        case Page::List: return "Your Gran Turismo mode events";
        case Page::Event: return t;
        case Page::Race: return t + ": race " + std::to_string(p.race + 1);
        case Page::Courses: return t + ": race " + std::to_string(p.race + 1) + ", its course";
        case Page::Pool: return t + (p.race < 0 ? std::string(": opponents") : ": race " + std::to_string(p.race + 1) + ", its cars");
        case Page::Entry: return t + ": an opponent";
        case Page::Prizes: return t + ": prizes";
        case Page::Points: return t + ": points";
        case Page::Rules: return t + ": car rules";
        case Page::Allowed: return t + ": cars allowed";
        }
        return t;
    }

    void build(PageState& p) {
        PageRows& r = p.rows;
        r.rows.clear();
        switch (p.kind) {
        case Page::List: return build_list(r);
        case Page::Event: return build_event(r);
        case Page::Race: return build_race(r, p.race);
        case Page::Courses: return build_courses(r, p.race);
        case Page::Pool: return build_pool(r, p.race);
        case Page::Entry: return build_entry(r, p.race, p.entry);
        case Page::Prizes: return build_prizes(r);
        case Page::Points: return build_points(r);
        case Page::Rules: return build_rules(r);
        case Page::Allowed: return build_allowed(r);
        }
    }

    void build_list(PageRows& r) {
        r.action("New event", "", "make a new event", [this] { go_ = [this] { new_event(); }; });
        for (size_t i = 0; i < events_.size(); ++i) {
            const ModEventDef& d = events_[i];
            r.action(d.title.empty() ? d.id : d.title, (d.championship ? "Championship, " : "") + count_of(d.races.size(), "race", "races"),
                     "edit it", [this, i] { go_ = [this, i] { edit_event(i); }; });
        }
    }

    static const char* hall_name(db::ModEventHall h) {
        return h == db::ModEventHall::Professional ? "Professional Hall" : h == db::ModEventHall::Extreme ? "Extreme Hall" : "Beginner Hall";
    }

    void build_event(PageRows& r) {
        r.action("Title", ed_.title, "type it", [this] { type(Typing::Title, "Title", ed_.title); });
        r.action("Description", ed_.description.empty() ? std::string("None") : ed_.description, "type it",
                 [this] { type(Typing::Description, "Description", ed_.description); });
        PageRow& banner = r.action("Banner", banner_.state(), "choose a picture (PNG, 640 x 285 shown)", [this] { picking_icon_ = false, picture_window_.open_file(app_, kPngFilters, 1); });
        if (banner_.has()) banner.other = [this] { banner_.remove(), dirty_ = true; }, banner.other_hint = "no banner";
        PageRow& ticket = r.action("Ticket", ticket_.state(), "choose a picture (PNG, 296 x 132 shown)", [this] { picking_icon_ = true, picture_window_.open_file(app_, kPngFilters, 1); });
        if (ticket_.has()) ticket.other = [this] { ticket_.remove(), dirty_ = true; }, ticket.other_hint = "no ticket";
        const db::ModEventHall hall = db::mod_event_hall(ed_.league);
        r.choice("Hall", {"Beginner Hall", "Professional Hall", "Extreme Hall"}, size_t(hall), [this](size_t i) {
            ed_.league = db::mod_event_league(db::ModEventHall(i)), dirty_ = true;
        });
        r.choice("Format", {"Single races", "Championship"}, ed_.championship ? 1 : 0, [this](size_t i) { ed_.championship = i == 1, dirty_ = true; });
        r.action("Car rules", rules_summary(), "which cars may enter", [this] { open(Page::Rules); });
        r.action("Prizes", money(ed_.prizes[0]) + " for 1st", "the prize money and a prize car", [this] { open(Page::Prizes); });
        r.action("Opponents", count_of(ed_.field.size(), "car", "cars"),
                 ed_.championship ? "the cars of the championship's field" : "the cars a race without its own lineup draws from",
                 [this] { open(Page::Pool, -1); });
        r.heading("Races");
        for (size_t k = 0; k < ed_.races.size(); ++k) {
            const ModEventRace& race = ed_.races[k];
            const bool own = !ed_.championship && !race.opponents.empty();
            r.action("Race " + std::to_string(k + 1), course_name(race.course) + ", " + count_of(size_t(race.laps), "lap", "laps") + (own ? ", own cars" : ""),
                     "its course, laps and opponents", [this, k] { open(Page::Race, int(k)); });
        }
        if (int(ed_.races.size()) < ModEventDef::kMaxRaces)
            r.action("Add a race", "", "up to " + std::to_string(ModEventDef::kMaxRaces), [this] {
                go_ = [this] {
                    ModEventRace race;
                    race.course = ed_.races.empty() ? courses_.front().first : ed_.races.back().course;
                    race.laps = ed_.races.empty() ? 3 : ed_.races.back().laps;
                    open_now(Page::Race, int(ed_.races.size()));
                    ed_.races.push_back(race), dirty_ = true;
                };
            });
        r.heading("");
        r.action("Export .zip", "", "save it as a mod others install from the Mods page", [this] {
            if (ed_.field.empty()) return void(note_ = "Choose its opponents first.");
            export_window_.save_file(app_, kZipFilters, 1, (id_.empty() ? db::mod_event_id(ed_.title) : id_) + ".zip");
        });
        if (!id_.empty())
            r.action(armed_ ? "Delete: press again" : "Delete", "", "delete the event (press twice)", [this] {
                if (!std::exchange(armed_, !armed_)) return;
                go_ = [this] { delete_event(); };
            });
    }

    void build_race(PageRows& r, int k) {
        if (k < 0 || k >= int(ed_.races.size())) return;
        ModEventRace& race = ed_.races[size_t(k)];
        r.action("Course", course_name(race.course), "choose another", [this, k] {
            go_ = [this, k] {
                pages_.emplace_back(Page::Courses, k);
                for (size_t i = 0; i < courses_.size(); ++i)
                    if (courses_[i].first == ed_.races[size_t(k)].course)
                        pages_.back().rows.selected = int(i), pages_.back().rows.scroll.first = std::max(0, int(i) - 8);
            };
        });
        {
            std::vector<std::string> laps;
            for (int n = 1; n <= kMaxLaps; ++n) laps.push_back(std::to_string(n));
            r.choice("Laps", laps, size_t(std::clamp(race.laps, 1, kMaxLaps) - 1), [&race, this](size_t i) { race.laps = int(i) + 1, dirty_ = true; });
        }
        r.choice("Skill", {"The hall's", "Easy", "Normal", "Hard"}, size_t(std::clamp(race.skill, -1, 2) + 1),
                 [&race, this](size_t i) { race.skill = int(i) - 1, dirty_ = true; });
        if (!ed_.championship) {
            r.choice("Opponents", {"The event's", "Its own cars"}, race.opponents.empty() ? 0 : 1, [&race, this](size_t i) {
                if (i == 1 && race.opponents.empty()) race.opponents = ed_.field;
                if (i == 0) race.opponents.clear();
                dirty_ = true;
            });
            if (!race.opponents.empty())
                r.action("Its cars", count_of(race.opponents.size(), "car", "cars"), "the cars this race draws from", [this, k] { open(Page::Pool, k); });
        }
        {
            const int most = course_room(race.course), now = racing_you(race);
            std::vector<std::string> counts;
            for (int n = 1; n <= most; ++n) counts.push_back(count_of(size_t(n), "car", "cars"));
            r.choice("Racing you", counts, size_t(now - 1), [&race, this](size_t i) { race.cars = int(i) + 1, dirty_ = true; });
        }
        r.choice("Start", {"The course's", "Standing", "Rolling"}, size_t(std::clamp(race.start, -1, 1) + 1),
                 [&race, this](size_t i) { race.start = int(i) - 1, dirty_ = true; });
        if (wear_)
            r.choice("Tire wear", {"The hall's", "Off", "On"}, size_t(std::clamp(race.wear, -1, 1) + 1),
                     [&race, this](size_t i) { race.wear = int(i) - 1, dirty_ = true; });
        r.choice("Grid", {"The game's", "As listed"}, race.grid == 1 ? 1 : 0, [&race, this](size_t i) { race.grid = int(i), dirty_ = true; });
        r.choice("Your place", {"Last", "1st (pole)"}, race.place == 1 ? 1 : 0, [&race, this](size_t i) { race.place = int(i), dirty_ = true; });
        r.heading("");
        put_back_row(r);
        r.action(armed_ ? "Remove: press again" : "Remove race", "", "take the race out of the event (press twice)", [this, k] {
            if (!std::exchange(armed_, !armed_)) return;
            if (ed_.races.size() <= 1) return void(note_ = "An event needs a race: change this one instead.");
            go_ = [this, k] {
                ed_.races.erase(ed_.races.begin() + k), dirty_ = true;
                pages_.pop_back();
            };
        });
    }

    void build_courses(PageRows& r, int k) {
        for (size_t i = 0; i < courses_.size(); ++i)
            r.action(courses_[i].second, "", "race here", [this, k, i] {
                go_ = [this, k, i] {
                    if (k >= 0 && k < int(ed_.races.size())) ed_.races[size_t(k)].course = courses_[i].first, dirty_ = true;
                    pages_.pop_back();
                };
            });
    }

    void build_pool(PageRows& r, int race) {
        std::vector<ModEventCar>& p = pool(race);
        if (p.size() < kMaxPool)
            r.action("Add a car", "", "choose a car, then its version and color", [this, race] {
                go_ = [this, race] {
                    CarPickerOptions o;
                    o.title = "EVENT CREATOR: AN OPPONENT";
                    if (!pool(race).empty()) o.now = {entry_car(pool(race).back()), 0};
                    app_.push(make_car_picker(app_, cars_, o, [this, race](const PickedCar& c) {
                        std::vector<ModEventCar>& q = pool(race);
                        if (q.size() >= kMaxPool) return;
                        q.push_back({c.label, u32(c.paint)}), dirty_ = true;
                        open_now(Page::Entry, race, int(q.size()) - 1);
                    }));
                };
            });
        for (size_t i = 0; i < p.size(); ++i)
            r.action(std::to_string(i + 1) + ".", entry_name(p[i]), "its version, color and place in the list", [this, race, i] { open(Page::Entry, race, int(i)); });
        r.heading("");
        put_back_row(r);
    }

    void build_entry(PageRows& r, int race, int i) {
        std::vector<ModEventCar>& p = pool(race);
        if (i < 0 || i >= int(p.size())) return;
        ModEventCar& c = p[size_t(i)];
        const std::string car = entry_car(c);
        r.action("Car", cars_->name(car), "choose another (as sold)", [this, race, i, car] {
            go_ = [this, race, i, car] {
                CarPickerOptions o;
                o.title = "EVENT CREATOR: AN OPPONENT";
                o.now = {car, 0};
                app_.push(make_car_picker(app_, cars_, o, [this, race, i](const PickedCar& pc) {
                    if (i < int(pool(race).size())) pool(race)[size_t(i)] = {pc.label, u32(pc.paint)}, dirty_ = true;
                }));
            };
        });
        const std::vector<Version> vs = versions(car);
        size_t vi = 0;
        for (size_t k = 0; k < vs.size(); ++k)
            if (is_tune(c) ? vs[k].label == "tune:" : vs[k].label == c.label) vi = k;
        std::vector<std::string> names;
        for (const Version& v : vs) names.push_back(v.name);
        r.choice("Version", names, vi, [this, &c, vs, car](size_t k) {
            const std::string& l = vs[k].label;
            c.label = l.empty() ? car : l == "tune:" ? "tune:" + new_tune(car) : l;
            dirty_ = true;
        });
        {
            const std::vector<CarCatalog::Paint>& paints = cars_->paints(car);
            std::vector<std::string> pn = {"Drawn at the start"};
            for (const CarCatalog::Paint& pt : paints) pn.push_back(pt.name);
            const size_t now = c.color == 0xFFFFFFFFu ? 0 : std::min<size_t>(c.color + 1, pn.size() - 1);
            r.choice("Color", pn, now, [this, &c](size_t k) { c.color = k == 0 ? 0xFFFFFFFFu : u32(k - 1), dirty_ = true; });
        }
        if (p.size() > 1) {
            std::vector<std::string> places;
            for (size_t k = 1; k <= p.size(); ++k) places.push_back(std::to_string(k) + " of " + std::to_string(p.size()));
            r.choice("In the list", places, size_t(i), [this, race, i](size_t to) {
                std::vector<ModEventCar>& q = pool(race);
                const ModEventCar moved = q[size_t(i)];
                q.erase(q.begin() + i), q.insert(q.begin() + long(to), moved);
                pages_.back().entry = int(to), dirty_ = true;
            });
        }
        if (is_tune(c))
            if (ModEventTune* t = tune(c.label.substr(5))) {
                r.heading("Its parts");
                db::SpecDb* sdb = app_.db();
                for (const db::ModTuneCategory& cat : db::mod_tune_categories()) {
                    std::vector<std::pair<std::string, std::string>> offered;
                    for (const auto& it : cat.items)
                        if (sdb && fits(car, it.first)) offered.push_back(it);
                    if (offered.empty()) continue;
                    std::vector<std::string> stages = {"Stock"};
                    size_t now = 0;
                    for (size_t k = 0; k < offered.size(); ++k) {
                        stages.push_back(offered[k].second);
                        if (std::find(t->parts.begin(), t->parts.end(), offered[k].first) != t->parts.end()) now = k + 1;
                    }
                    r.choice(cat.name, stages, now, [this, t, offered](size_t k) {
                        for (const auto& it : offered) std::erase(t->parts, it.first);
                        if (k > 0) t->parts.push_back(offered[k - 1].first);
                        dirty_ = true;
                    });
                }
            }
        r.heading("");
        put_back_row(r);
        r.action(armed_ ? "Remove: press again" : "Remove", "", "take it out of the list (press twice)", [this, race, i] {
            if (!std::exchange(armed_, !armed_)) return;
            go_ = [this, race, i] {
                std::vector<ModEventCar>& q = pool(race);
                if (i < int(q.size())) q.erase(q.begin() + i), dirty_ = true;
                pages_.pop_back();
            };
        });
    }
    bool fits(const std::string& car, const std::string& item) {
        const std::string key = car + "|" + item;
        if (const auto it = fits_.find(key); it != fits_.end()) return it->second;
        return fits_[key] = db::mod_tune_item_fits(*app_.db(), car, item);
    }
    // A new tune of `car` (its name: the car's and a number), stock until parts are chosen.
    std::string new_tune(const std::string& car) {
        std::string name;
        for (int n = 1; name.empty() || tune(name); ++n) name = car + "_" + std::to_string(n);
        ed_.tunes.push_back({name, car, {}});
        return name;
    }

    PageRow& sum_row(PageRows& r, std::string label, u32& v, u32 cap) {
        PageRow& row = r.action(std::move(label), money(v), "type a sum", [this, &v, cap] { type_sum(&v, cap); });
        row.kind = PageRow::Kind::Choice;
        row.change = [this, &v, cap](int d) {
            v = u32(std::clamp<s64>(s64(v) + d * s64(kPrizeStep), 0, cap)), dirty_ = true;
        };
        return row;
    }

    void build_prizes(PageRows& r) {
        for (size_t k = 0; k < 6; ++k) sum_row(r, ordinal(int(k) + 1) + " place", ed_.prizes[k], max_prize_);
        if (ed_.championship) {
            sum_row(r, "Champion's bonus", ed_.bonus, max_bonus_);
            r.action("Points", points_summary(), "the points each place scores", [this] { open(Page::Points); });
        }
        const std::string won = ed_.championship ? "winning the championship" : ed_.races.size() == 1 ? "winning the race" : "winning every race";
        PageRow& car = r.action("Prize car", ed_.prize_cars.empty() ? std::string("None") : cars_->name(ed_.prize_cars.front().car),
                                "choose a car, given once for " + won, [this] {
                                    go_ = [this] {
                                        CarPickerOptions o;
                                        o.title = "EVENT CREATOR: THE PRIZE CAR";
                                        if (!ed_.prize_cars.empty()) o.now = {ed_.prize_cars.front().car, std::max(0, ed_.prize_cars.front().paint)};
                                        app_.push(make_car_picker(app_, cars_, o, [this](const PickedCar& c) {
                                            ed_.prize_cars = {{c.label, c.paint}}, dirty_ = true;
                                        }));
                                    };
                                });
        if (!ed_.prize_cars.empty()) {
            car.other = [this] { ed_.prize_cars.clear(), dirty_ = true; }, car.other_hint = "none";
            ModEventPrize& pc = ed_.prize_cars.front();
            std::vector<std::string> pn = {"Random"};
            for (const CarCatalog::Paint& pt : cars_->paints(pc.car)) pn.push_back(pt.name);
            r.choice("Its color", pn, size_t(std::clamp(pc.paint + 1, 0, int(pn.size()) - 1)), [this, &pc](size_t k) { pc.paint = int(k) - 1, dirty_ = true; });
        }
        r.heading("");
        put_back_row(r);
    }

    std::string points_summary() {
        if (ed_.points.empty()) return "The game's";
        std::string s;
        for (int v : ed_.points) s += (s.empty() ? "" : ", ") + std::to_string(v);
        return s;
    }
    void build_points(PageRows& r) {
        for (int p = 0; p < kMaxGridPlaces; ++p) {
            const int v = ed_.points.empty() ? game_points(p) : p < int(ed_.points.size()) ? ed_.points[size_t(p)] : 0;
            PageRow& row = r.info(ordinal(p + 1), count_of(size_t(v), "point", "points"));
            row.kind = PageRow::Kind::Choice;
            row.change = [this, p](int d) {
                if (ed_.points.empty())
                    for (int k = 0; k < kMaxGridPlaces; ++k) ed_.points.push_back(game_points(k));
                if (int(ed_.points.size()) <= p) ed_.points.resize(size_t(p) + 1, 0);
                int& e = ed_.points[size_t(p)];
                e = std::clamp(e + d, 0, ModEventDef::kMaxPointsValue);
                while (ed_.points.size() > 1 && ed_.points.back() == 0) ed_.points.pop_back();
                dirty_ = true;
            };
        }
        r.heading("");
        r.action("The game's points", "", "score as the game's championships do", [this] { ed_.points.clear(), dirty_ = true; });
        put_back_row(r);
    }

    std::string rules_summary() const {
        static const char* const kDrives[] = {"", "FF", "FR", "4WD", "MR", "RR"};
        std::string out;
        const auto add = [&](const std::string& t) { out += (out.empty() ? "" : ", ") + t; };
        if (ed_.license) add(std::string(kLicenses[std::clamp(ed_.license, 0, 5)]) + " license");
        if (ed_.car_class == 1) add("race cars");
        if (ed_.car_class == 3) add("production cars");
        if (ed_.drivetrain) add(kDrives[std::clamp(ed_.drivetrain, 0, 5)]);
        if (ed_.aspiration) add(ed_.aspiration == 1 ? "NA" : "turbo");
        if (!ed_.allowed.empty()) add(count_of(ed_.allowed.size(), "car", "cars"));
        return out.empty() ? "Any car" : out;
    }
    static constexpr const char* kLicenses[] = {"None", "B", "A", "International B", "International A", "S"};
    void build_rules(PageRows& r) {
        r.choice("License", {kLicenses, kLicenses + 6}, size_t(std::clamp(ed_.license, 0, 5)), [this](size_t i) { ed_.license = int(i), dirty_ = true; });
        r.choice("Car type", {"Any", "Race cars", "Production cars"}, ed_.car_class == 1 ? 1 : ed_.car_class == 3 ? 2 : 0,
                 [this](size_t i) { ed_.car_class = i == 1 ? 1 : i == 2 ? 3 : 0, dirty_ = true; });
        r.choice("Drivetrain", {"Any", "FF", "FR", "4WD", "MR", "RR"}, size_t(std::clamp(ed_.drivetrain, 0, 5)), [this](size_t i) { ed_.drivetrain = int(i), dirty_ = true; });
        r.choice("Engine", {"Any", "NA", "Turbo"}, size_t(std::clamp(ed_.aspiration, 0, 2)), [this](size_t i) { ed_.aspiration = int(i), dirty_ = true; });
        r.action("Cars allowed", ed_.allowed.empty() ? std::string("Any") : count_of(ed_.allowed.size(), "car", "cars"), "the list of the cars that may enter",
                 [this] { open(Page::Allowed); });
        r.heading("");
        r.action("Any car", "", "clear every rule above", [this] {
            ed_.license = ed_.car_class = ed_.drivetrain = ed_.aspiration = 0;
            ed_.allowed.clear(), dirty_ = true;
        });
        put_back_row(r);
    }

    void build_allowed(PageRows& r) {
        if (ed_.allowed.size() < list_room_)
            r.action("Add a car", "", "choose a car", [this] {
                go_ = [this] {
                    CarPickerOptions o;
                    o.title = "EVENT CREATOR: A CAR ALLOWED";
                    o.colors = false;
                    app_.push(make_car_picker(app_, cars_, o, [this](const PickedCar& c) {
                        if (std::find(ed_.allowed.begin(), ed_.allowed.end(), c.label) == ed_.allowed.end() && ed_.allowed.size() < list_room_)
                            ed_.allowed.push_back(c.label), dirty_ = true;
                    }));
                };
            });
        for (size_t i = 0; i < ed_.allowed.size(); ++i)
            r.action(cars_->name(ed_.allowed[i]), "", "take it off the list", [this, i] {
                go_ = [this, i] {
                    if (i < ed_.allowed.size()) ed_.allowed.erase(ed_.allowed.begin() + long(i)), dirty_ = true;
                };
            });
        r.heading("");
        if (!ed_.allowed.empty()) r.action("Clear the list", "", "any car may enter", [this] { ed_.allowed.clear(), dirty_ = true; });
        put_back_row(r);
    }

    void put_back_row(PageRows& r) {
        r.action("Put back", "", "undo this page's changes", [this] {
            go_ = [this] {
                if (pages_.back().opened) ed_ = *pages_.back().opened, dirty_ = true;
                pages_.pop_back();
            };
        });
    }

    // ---- The right side ------------------------------------------------------------------------------------------------
    void side(App& app, Ui& ui, const PageState& p) {
        const float x = 416, w = 208;
        float y = 32;
        const auto line = [&](const std::string& t, Color c = colors::kText) {
            for (const std::string& l : Ui::wrap(t, w)) ui.text(x, y, l, c), y += 12;
        };
        if (p.kind == Page::List) {
            const int sel = p.rows.selected - 1;
            if (sel >= 0 && sel < int(events_.size())) {
                const ModEventDef& d = events_[size_t(sel)];
                line(d.title, colors::kAccent);
                if (!d.description.empty()) line(d.description, colors::kDim);
                y += 6;
                line(hall_name(db::mod_event_hall(d.league)), colors::kDim);
                std::string races;
                for (const ModEventRace& r : d.races) races += (races.empty() ? "" : ", ") + course_name(r.course);
                line(races, colors::kDim);
                line("1st: " + money(d.prizes[0]), colors::kDim);
                if (!d.prize_cars.empty()) line("Prize car: " + cars_->name(d.prize_cars.front().car), colors::kDim);
            } else {
                line("Make your own Gran Turismo mode events: the courses, the laps and the cars you race, single races or a "
                     "championship, the prize money and a prize car. Gran Turismo mode lists them in the hall you choose.", colors::kDim);
                y += 6;
                line("They are kept in the mods folder as mods/my_events.", colors::kDim);
            }
        } else if (p.kind == Page::Event) {
            const SDL_FRect banner{x, y, w, w * 285 / 640};
            ui.fill(banner.x, banner.y, banner.w, banner.h, colors::kPanel);
            banner_.draw(app.renderer(), banner);
            if (!banner_.tex) ui.text_center_in(banner.x, banner.w, banner.y + banner.h / 2 - 5, "No banner", colors::kDim);
            y += banner.h + 6;
            const SDL_FRect ticket{x, y, 120, 120 * 132 / 296};
            ui.fill(ticket.x, ticket.y, ticket.w, ticket.h, colors::kPanel);
            ticket_.draw(app.renderer(), ticket);
            if (!ticket_.tex) ui.text_center_in(ticket.x, ticket.w, ticket.y + ticket.h / 2 - 5, "No ticket", colors::kDim);
            y += ticket.h + 8;
            line("In Gran Turismo mode: " + std::string(hall_name(db::mod_event_hall(ed_.league))), colors::kDim);
            if (ed_.field.empty()) line("No opponents yet.", colors::kBad);
        } else if (p.kind == Page::Race && p.race >= 0 && p.race < int(ed_.races.size())) {
            const ModEventRace& r = ed_.races[size_t(p.race)];
            line(course_name(r.course), colors::kAccent);
            line("Room for " + count_of(size_t(course_room(r.course)), "opponent", "opponents") + " here.", colors::kDim);
            y += 6;
            line(ed_.championship || r.opponents.empty() ? "It draws from the event's opponents:" : "It draws from its own cars:", colors::kDim);
            for (const ModEventCar& c : race_pool(r)) {
                if (y > 320) break;
                line(entry_name(c));
            }
        } else if (p.kind == Page::Pool) {
            line(std::to_string(pool(p.race).size()) + " of at most " + std::to_string(kMaxPool) + " cars.", colors::kDim);
            line("A race draws its opponents from them; with its grid as listed, in this order.", colors::kDim);
        } else if (p.kind == Page::Entry) {
            line("As sold: the car as the dealers sell it. \"As in\": the car as one of the disc's races fields it. Your tune: the "
                 "car with the tune shops' parts you choose, the rest its own.", colors::kDim);
        } else if (p.kind == Page::Prizes) {
            line("Up to " + money(max_prize_) + " a place, what this disc's races pay.", colors::kDim);
            line("The prize car is given once, the first time the event is won.", colors::kDim);
        } else if (p.kind == Page::Points) {
            line("The points each place scores in a round of the championship.", colors::kDim);
        } else if (p.kind == Page::Rules || p.kind == Page::Allowed) {
            line("The rules Gran Turismo mode checks before you enter: the license, the car's type, drivetrain and engine, and "
                 "the list of the cars allowed.", colors::kDim);
            if (p.kind == Page::Allowed) line(std::to_string(ed_.allowed.size()) + " of at most " + std::to_string(list_room_) + " cars.", colors::kDim);
        }
        if (!note_.empty()) y += 8, line(note_, colors::kAccent);
    }

    // ---- Moving between pages ------------------------------------------------------------------------------------------
    void open(Page kind, int race = -1, int entry = -1) {
        go_ = [this, kind, race, entry] { open_now(kind, race, entry); };
    }
    void open_now(Page kind, int race = -1, int entry = -1) {
        PageState p(kind, race, entry);
        if (kind != Page::Event) p.opened = ed_;
        pages_.push_back(std::move(p));
        armed_ = false, note_.clear();
    }
    void back() {
        armed_ = false, note_.clear();
        if (pages_.size() > 1) {
            if (dirty_) persist();
            if (pages_.back().kind == Page::Event) read_events();
            pages_.pop_back();
            return;
        }
        app_.pop();
    }

    ModEventRace first_race() const {
        ModEventRace r;
        r.course = courses_.front().first, r.laps = 3;
        return r;
    }
    void new_event() {
        ed_ = ModEventDef{};
        ed_.title = "My event " + std::to_string(events_.size() + 1);
        ed_.league = db::mod_event_league(db::ModEventHall::Beginner);
        ed_.prizes = {5000, 3000, 2000, 1000, 500, 250};
        for (u32& p : ed_.prizes) p = std::min(p, max_prize_);
        ed_.bonus = std::min<u32>(10000, max_bonus_);
        ed_.races.push_back(first_race());
        ed_.field = hall_field_[0];
        if (ed_.field.empty()) ed_.field.push_back({cars_->cars().front().label, 0xFFFFFFFFu});
        id_.clear();
        banner_.open({}), ticket_.open({});
        dirty_ = true;
        open_now(Page::Event);
    }
    void edit_event(size_t i) {
        ed_ = events_[i];
        id_ = ed_.id;
        banner_.open(ed_.picture.empty() ? std::string() : mod_dir() + "/" + ed_.picture);
        ticket_.open(ed_.icon.empty() ? std::string() : mod_dir() + "/" + ed_.icon);
        // Lineups this disc cannot race (cars it lacks) drop those cars; races on courses it lacks go.
        const auto keep = [this](std::vector<ModEventCar>& v) { std::erase_if(v, [this](const ModEventCar& c) { return !cars_->find(entry_car(c)); }); };
        keep(ed_.field);
        for (ModEventRace& r : ed_.races) keep(r.opponents);
        std::erase_if(ed_.races, [this](const ModEventRace& r) { return std::none_of(courses_.begin(), courses_.end(), [&](const auto& c) { return c.first == r.course; }); });
        if (ed_.races.empty()) ed_.races.push_back(first_race());
        dirty_ = false;
        open_now(Page::Event);
    }

    // ---- Saving --------------------------------------------------------------------------------------------------------
    void persist() {
        dirty_ = false;
        const std::string dir = mod_dir();
        gt3r::host_make_dir(dir + "/events");
        if (!gt3r::host_path_exists(dir + "/mod.ini")) {
            const std::string ini = "[mod]\nname = My events\ndescription = Events made with the Event creator.\n";
            gt3r::write_host_file(dir + "/mod.ini", ByteSpan(reinterpret_cast<const u8*>(ini.data()), ini.size()));
        }
        if (id_.empty()) { // a new event: a file name of its own
            const std::string base = db::mod_event_id(ed_.title);
            id_ = base;
            for (int n = 2; gt3r::host_path_exists(dir + "/events/" + id_ + ".ini"); ++n) id_ = base + "_" + std::to_string(n);
        }
        ed_.id = id_;
        // A race draws no more cars than its course holds.
        for (ModEventRace& r : ed_.races)
            if (r.cars > course_room(r.course) || (r.cars == 0 && course_room(r.course) < kMaxOpponents)) r.cars = course_room(r.course);
        // The tunes a lineup still names (a car switched back leaves its tune behind).
        std::erase_if(ed_.tunes, [this](const ModEventTune& t) {
            const auto named = [&](const std::vector<ModEventCar>& v) {
                return std::any_of(v.begin(), v.end(), [&](const ModEventCar& c) { return c.label == "tune:" + t.name; });
            };
            return !named(ed_.field) && std::none_of(ed_.races.begin(), ed_.races.end(), [&](const ModEventRace& r) { return named(r.opponents); });
        });
        if (!banner_.save(dir, id_, ed_.picture) || !ticket_.save(dir, id_, ed_.icon)) return void(note_ = "Could not save the picture.");
        const std::string text = gt3r::data::format_mod_event(ed_);
        if (!gt3r::write_host_file(dir + "/events/" + id_ + ".ini", ByteSpan(reinterpret_cast<const u8*>(text.data()), text.size())))
            return void(note_ = "Could not save the event.");
        saved_ = true;
        LOG_INFO("Event creator: saved %s (%s)", ed_.title.c_str(), id_.c_str());
    }
    // The mods read again (Gran Turismo mode lists the events), once the creator closes.
    void flush() {
        if (std::exchange(saved_, false)) app_.rescan_mods();
    }
    void delete_event() {
        const std::string dir = mod_dir();
        gt3r::host_remove(dir + "/events/" + id_ + ".ini");
        gt3r::host_remove(dir + "/" + banner_.rel(id_));
        gt3r::host_remove(dir + "/" + ticket_.rel(id_));
        LOG_INFO("Event creator: deleted %s", id_.c_str());
        saved_ = true, dirty_ = false;
        id_.clear();
        read_events();
        pages_.resize(1);
    }

    // The file windows' answers: a picture chosen, the .zip's place.
    void take_files(App& app) {
        std::string path, error;
        if (picture_window_.take(path, error)) {
            if (!error.empty()) note_ = error;
            if (path.empty()) return;
            const std::optional<Bytes> b = gt3r::read_host_file(path);
            std::string why = "it could not be read";
            const std::optional<Bytes> png = b ? db::mod_event_picture(*b, picking_icon_ ? db::kModEventIconW : db::kModEventPictureW,
                                                                        picking_icon_ ? db::kModEventIconH : db::kModEventPictureH, &why)
                                               : std::nullopt;
            if (!png) return void(note_ = "That is not a PNG picture this app can read (" + why + ").");
            (picking_icon_ ? ticket_ : banner_).set(*png), dirty_ = true;
        }
        if (export_window_.take(path, error)) {
            if (!error.empty()) note_ = error;
            if (path.empty()) return;
            const Bytes zip = db::mod_event_zip(ed_, id_.empty() ? db::mod_event_id(ed_.title) : id_, banner_.bytes(), ticket_.bytes());
            note_ = gt3r::write_host_file(path, zip) ? "Exported: others install it from the Mods page." : "Could not save the .zip.";
        }
        (void)app;
    }

    // ---- Typing --------------------------------------------------------------------------------------------------------
    void type(Typing what, std::string label, std::string now) {
        go_ = [this, what, label, now] {
            typing_ = what, typing_label_ = label, typed_text_ = now, typed_ = gt3r::TextKeyboard::Result::None, typing_started_ = false;
            if (!Ui::prompts_keyboard())
                keys_.open(label, "Done", false, what == Typing::Sum ? gt3r::TextKeyboard::Layout::Number : gt3r::TextKeyboard::Layout::Text);
        };
    }
    void type_sum(u32* v, u32 cap) {
        sum_ = v, sum_cap_ = cap;
        type(Typing::Sum, "A sum (credits)", std::to_string(*v));
    }
    void edit_text(App& app) {
        if (!typing_started_) {
            typing_started_ = true;
            window_ = SDL_GetRenderWindow(app.renderer());
            if (window_) SDL_StartTextInput(window_);
            return; // (the press that opened it is not its first key)
        }
        gt3r::TextKeyboard::Result r = std::exchange(typed_, gt3r::TextKeyboard::Result::None);
        if (keys_.is_open())
            if (const gt3r::TextKeyboard::Result pressed = keys_.update(app.menu(), {}, typed_text_); pressed != gt3r::TextKeyboard::Result::None) r = pressed;
        if (typing_ == Typing::Sum) std::erase_if(typed_text_, [](char c) { return !std::isdigit(static_cast<unsigned char>(c)); });
        if (r == gt3r::TextKeyboard::Result::None) return;
        const Typing what = std::exchange(typing_, Typing::None);
        keys_.close();
        if (window_) SDL_StopTextInput(window_), window_ = nullptr;
        note_.clear();
        if (r != gt3r::TextKeyboard::Result::Done) return;
        const std::string t(gt3r::trim(typed_text_));
        if (what == Typing::Title && !t.empty()) ed_.title = t;
        if (what == Typing::Description) ed_.description = t;
        if (what == Typing::Sum && sum_ && !t.empty()) {
            const unsigned long long v = std::strtoull(t.substr(0, 10).c_str(), nullptr, 10);
            if (v > sum_cap_) note_ = "At most " + money(sum_cap_) + ", what this disc's races pay.";
            *sum_ = u32(std::min<unsigned long long>(v, sum_cap_));
        }
        dirty_ = true;
    }

    App& app_;
    std::shared_ptr<CarCatalog> cars_;
    std::vector<std::pair<std::string, std::string>> courses_; // label, name
    std::map<std::string, std::vector<Version>> versions_;    // per car: the disc's versions of it
    std::map<std::string, std::string> enemy_car_;            // an ENEMY_CARS label's car
    std::array<std::vector<ModEventCar>, 3> hall_field_;      // each hall's first race's opponents
    std::map<std::string, int> rooms_;
    std::map<std::string, bool> fits_;
    std::unique_ptr<menu::Runtime> menus_;
    u32 max_prize_ = 0, max_bonus_ = 0;
    size_t list_room_ = 0;
    bool wear_ = false;

    std::vector<ModEventDef> events_;
    std::vector<PageState> pages_;
    std::function<void()> go_;
    ModEventDef ed_;
    std::string id_; // its file's name ("" not saved yet)
    bool dirty_ = false, saved_ = false, armed_ = false;
    std::string note_;
    EventPicture banner_{db::kModEventPictureW, db::kModEventPictureH, ""};
    EventPicture ticket_{db::kModEventIconW, db::kModEventIconH, "_icon"};
    bool picking_icon_ = false;
    FileWindow picture_window_, export_window_;

    Typing typing_ = Typing::None;
    std::string typing_label_, typed_text_;
    gt3r::TextKeyboard::Result typed_ = gt3r::TextKeyboard::Result::None;
    bool typing_started_ = false;
    SDL_Window* window_ = nullptr;
    gt3r::TextKeyboard keys_;
    u32* sum_ = nullptr;
    u32 sum_cap_ = 0;
};

} // namespace

std::unique_ptr<Screen> make_event_creator_screen(App& app) { return std::make_unique<EventCreatorScreen>(app); }

} // namespace gt4r
