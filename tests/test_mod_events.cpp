// Mod events (formats/db/mod_events.h, menu/mod_event_lists.cpp): a file in GT3 Revisited's format read into this game's
// RACE rows, halls and records.

#include "menu_run_flow.h"

#include "gt4r/formats/db/mod_events.h"
#include "gt4r/formats/db/race_events.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/game_progress.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

using script::Value;

namespace {

// A Flow whose mods list names one event file with `text`.
struct ModEventFlow {
    std::filesystem::path dir;
    std::unique_ptr<Flow> f;
    bool keep = false; // the folder left for the next flow
    ModEventFlow(Disc& disc, const std::string& name, const std::string& text, bool fresh = true) {
        dir = std::filesystem::temp_directory_path() / ("gt4r_test_mod_event_" + name);
        if (fresh) std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir / "m" / "events");
        const std::filesystem::path ini = dir / "m" / "events" / (name + ".ini");
        std::ofstream(ini) << text;
        const std::string list = "m\t" + ini.string() + "\n";
        Disc* d = &disc;
        f = std::make_unique<Flow>(disc, "US", (dir / "data").string(), true, std::string(), std::string(),
                                   [d, list](const std::string& path) -> std::optional<Bytes> {
                                       if (path == "mods/.cars") return Bytes(list.begin(), list.end());
                                       const gt3r::Volume::Entry* e = d->volume().find(path);
                                       return e ? std::optional<Bytes>(d->volume().read(*e)) : std::nullopt;
                                   });
    }
    ~ModEventFlow() {
        f.reset();
        std::error_code ec;
        if (!keep) std::filesystem::remove_all(dir, ec);
    }
    ByteSpan row(const std::string& label) {
        const std::shared_ptr<menu::GameNatives> n = menu::natives_of(*f->rt);
        return n ? n->db().row("RACE", label) : ByteSpan();
    }
    bool won(const std::string& code) {
        script::Vm& vm = f->rt->vm();
        const Value a[1] = {Value::string(code)};
        return vm.call(vm.lookup("GTmodeProject::wonRace"), a).truthy();
    }
};

menu::RaceResult first_place(const std::string& race, menu::RaceResult::Kind kind) {
    menu::RaceResult r;
    r.kind = kind, r.race = race, r.finished = true, r.place = 0, r.time_ms = 60'000, r.distance_m = 2'000, r.score = 20;
    for (int i = 0; i < 6; ++i) {
        menu::RaceResult::Finisher c;
        c.entry = i, c.car = "civic_sir2_92", c.time_ms = 60'000 + u32(i) * 1'000, c.finished = true;
        r.order.push_back(c);
    }
    return r;
}

} // namespace

// The league a GT3 Revisited file names, as this game's halls.
TEST(mod_event_halls) {
    CHECK(db::mod_event_hall("r/beginner/beginner") == db::ModEventHall::Beginner);
    CHECK(db::mod_event_hall("r/amateur/amateur") == db::ModEventHall::Beginner);
    CHECK(db::mod_event_hall("") == db::ModEventHall::Beginner);
    CHECK(db::mod_event_hall("r/pro/pro") == db::ModEventHall::Professional);
    CHECK(db::mod_event_hall("professional") == db::ModEventHall::Professional);
    CHECK(db::mod_event_hall("Extreme") == db::ModEventHall::Extreme);
}

// The entry rules in this game's numbering (getNeedDrivetrain 1 FR, 2 FF; no R license), the league's hall, and a single
// race's win kept (wonRace), as a championship's are.
TEST(disc_mod_event_rules_and_single_race_record) {
    Disc* disc = gt4_disc();
    if (!disc) SKIP("set GT4R_DISC to a Gran Turismo 4 disc");
    ModEventFlow m(*disc, "ff_cup",
                   "[event]\ntitle = FF Cup\nleague = r/pro/pro\nprizes = 1000, 500\n"
                   "[entry]\nlicense = r\ndrivetrain = ff\naspiration = turbo\n"
                   "[field]\nopponents = civic_sir2_92\n"
                   "[race1]\ncourse = tsukuba\nlaps = 1\n[race2]\ncourse = mini\nlaps = 1\n");
    CHECK(m.f->gt_mode_with_a_car());
    const std::string race1 = "pr_x_m_ff_cup_0001";
    const ByteSpan r = m.row(race1);
    CHECK(r.size() > 0x49);
    if (r.size() > 0x49) {
        std::printf("  %s: license %d drivetrain %d aspiration %d\n", race1.c_str(), r[0x45], r[0x46], r[0x48]);
        CHECK(r[0x45] == 5 && r[0x46] == 2 && r[0x48] == 2);
    }
    // Listed in the Professional Hall.
    script::Vm& vm = m.f->rt->vm();
    bool listed = false;
    if (const std::vector<Value>* items = vm.lookup("GTmodeProject::EventData::ProfessionalHallEvents").items())
        for (size_t i = 1; i < items->size(); ++i)
            listed = listed || vm.attribute((*items)[i], "race_code").to_string() == "pr_x_m_ff_cup_0000";
    CHECK(listed);
    // Each race won: its record (the script's race_record unit) says first place; both won, the event is won (wonRace).
    menu::GameState& g = m.f->rt->game();
    const Value record = vm.attribute(vm.lookup("game"), "race_record");
    auto result = [&](const std::string& code) {
        const Value a[1] = {Value::string(code)};
        const Value unit = vm.call(vm.attribute(record, "getUnit"), a);
        return unit.is_nil() ? std::string("nil") : vm.attribute(unit, "result").to_string();
    };
    CHECK(result(race1) == "NONE" && !m.won("pr_x_m_ff_cup_0000"));
    for (const char* race : {"pr_x_m_ff_cup_0001", "pr_x_m_ff_cup_0002"}) {
        g.race_session = {}, g.race_session.sequence = "solo_event", g.race_session.best_place = 99;
        m.f->rt->race_finished(first_place(race, menu::RaceResult::Kind::Event));
        std::printf("  %s: result %s\n", race, result(race).c_str());
        CHECK(result(race) == "1");
    }
    CHECK(m.won("pr_x_m_ff_cup_0000"));
    CHECK(m.f->clean());
}

// A mod event counts for nothing of the game's progress: a game played forward has the same completion with one in the
// Beginner Hall, won or not, and the Gran Turismo World Championship stays open without it won.
TEST(disc_mod_event_outside_completion) {
    Disc* disc = gt4_disc();
    if (!disc) SKIP("set GT4R_DISC to a Gran Turismo 4 disc");
    int plain = -1;
    {
        ModEventFlow m(*disc, "none", "");
        menu::play_progress(*m.f->rt, menu::default_progress_plan(*m.f->rt));
        plain = menu::completion_permille(*m.f->rt);
    }
    ModEventFlow m(*disc, "cup",
                   "[event]\ntitle = Cup\nleague = r/beginner/beginner\nprizes = 1000\n[field]\nopponents = civic_sir2_92\n"
                   "[race1]\ncourse = tsukuba\nlaps = 1\n[race2]\ncourse = mini\nlaps = 1\n");
    const menu::ProgressReport r = menu::play_progress(*m.f->rt, menu::default_progress_plan(*m.f->rt));
    CHECK(r.ok);
    script::Vm& vm = m.f->rt->vm();
    auto can = [&vm](const char* fn) { return vm.call(vm.lookup(std::string("GTmodeProject::") + fn), {}).truthy(); };
    const int won = menu::completion_permille(*m.f->rt);
    m.f->rt->game().mod_race_units.clear(); // (its records gone)
    const int not_won = menu::completion_permille(*m.f->rt);
    std::printf("  completion %d per mille without the event, %d with it won, %d with it not\n", plain, won, not_won);
    CHECK(plain >= 250 && won == plain && not_won == plain);
    CHECK(can("canEntryEndurance") && can("canEntryGTWorldChamp") && !can("canEntryExtreme"));
    // The lists have the event again after the script's judging.
    bool listed = false;
    if (const std::vector<Value>* items = vm.lookup("GTmodeProject::EventData::BeginnerHallEvents").items())
        for (size_t i = 1; i < items->size(); ++i) listed = listed || vm.attribute((*items)[i], "race_code").to_string() == "am_x_m_cup_0000";
    CHECK(listed && m.f->clean());
}

// A mod event's results are kept with the saved game: a game played forward (its events won, the mod's among them) and saved
// has them again when the next start loads it, in the file beside the save.
TEST(disc_mod_event_records_saved) {
    Disc* disc = gt4_disc();
    if (!disc) SKIP("set GT4R_DISC to a Gran Turismo 4 disc");
    const std::string text = "[event]\ntitle = Cup\nleague = r/beginner/beginner\nchampionship = yes\nprizes = 1000\nbonus = 5000\n"
                             "[field]\nopponents = civic_sir2_92\n[race1]\ncourse = tsukuba\nlaps = 1\n[race2]\ncourse = mini\nlaps = 1\n";
    std::map<std::string, u32> played;
    {
        ModEventFlow m(*disc, "saved", text);
        m.keep = true;
        const menu::ProgressReport r = menu::play_progress(*m.f->rt, menu::default_progress_plan(*m.f->rt));
        CHECK(r.ok && m.won("am_x_m_saved_0200"));
        played = m.f->rt->game().mod_race_units;
    }
    ModEventFlow m(*disc, "saved", text, false);
    m.f->rt->boot();
    m.f->rt->start_project(m.f->rt->first_project());
    m.f->rt->settle();
    for (int i = 0; i < 6 && !m.f->rt->finished(); ++i) m.f->press({m.f->page() == "MovieRoot" ? menu::Key::Start : menu::Key::Accept});
    const menu::GameState& g = m.f->rt->game();
    std::printf("  %zu records played, %zu loaded\n", played.size(), g.mod_race_units.size());
    CHECK(m.f->rt->finished() && !played.empty() && g.mod_race_units == played);
    script::Vm& vm = m.f->rt->vm();
    const Value a[1] = {Value::string("am_x_m_saved_0200")};
    const Value unit = vm.call(vm.attribute(vm.attribute(vm.lookup("game"), "race_record"), "getUnit"), a);
    CHECK(!unit.is_nil() && vm.attribute(unit, "result").to_string() == "1");
    std::filesystem::path file;
    for (const auto& e : std::filesystem::recursive_directory_iterator(m.dir / "data"))
        if (e.path().extension() == ".modevents") file = e.path();
    CHECK(!file.empty());
    if (!file.empty()) {
        std::ifstream in(file);
        const std::string all((std::istreambuf_iterator<char>(in)), {});
        CHECK(all.find("am_x_m_saved_0200") != std::string::npos);
    }
    CHECK(m.f->clean());
}

// The opponents: a car label the car as sold (its own parts set, no settings), an ENEMY_CARS label that opponent of the disc,
// `tune:` the car with the tune's parts; a single race's own lineup its own pool. The drivers' pace from the Arcade race of the
// skill, tire wear and catch-up off, the start and grid asked, and the hall's first race the base of a file that names none.
TEST(disc_mod_event_opponents_and_race_rules) {
    Disc* disc = gt4_disc();
    if (!disc) SKIP("set GT4R_DISC to a Gran Turismo 4 disc");
    ModEventFlow m(*disc, "opp",
                   "[event]\ntitle = Opponents\nleague = professional\nprizes = 1000\n"
                   "[field]\nopponents = civic_sir2_92:2, gt4sample_megane_20_ide_00, tune:hot:1, no_such_car\n"
                   "[tune:hot]\ncar = lancer_ex_1800gsr_ic_turbo_83\nparts = sus_semi_racing, tbk_2, tir_r3, ayc_on\n"
                   "[race1]\ncourse = tsukuba\nlaps = 1\nskill = hard\nstart = rolling\ntire_wear = off\ncatch_up = off\ngrid = listed\nplace = 1\n"
                   "[race2]\ncourse = tsukuba\nlaps = 1\nskill = easy\nopponents = civic_sir2_92\n"
                   "[race3]\ncourse = tsukuba\nlaps = 1\n");
    CHECK(m.f->gt_mode_with_a_car());
    const std::shared_ptr<menu::GameNatives> n = menu::natives_of(*m.f->rt);
    db::SpecDb& sdb = *n->db().db;
    const db::RaceEvents events(sdb, [](const std::string&) { return std::optional<Bytes>(); });
    auto pool = [&](const std::string& code) {
        const std::optional<db::RaceEvent> e = events.event(code);
        return e ? events.pool(*e) : std::vector<db::Opponent>();
    };
    const std::vector<db::Opponent> field = pool("pr_x_m_opp_0001");
    for (const db::Opponent& o : field) std::printf("  field: %s %s parts %s settings %08X paint %d\n", o.enemy.c_str(), o.car.c_str(), o.parts.c_str(), o.param_id, o.paint);
    CHECK(field.size() == 3);
    if (field.size() == 3) {
        const db::Table* cars = sdb.table("GENERIC_CAR");
        const ByteSpan civic = cars->row(*sdb.labels("GENERIC_CAR")->id("civic_sir2_92"));
        CHECK(field[0].car == "civic_sir2_92" && field[0].parts_id == u32(civic[0] | civic[1] << 8 | civic[2] << 16 | u32(civic[3]) << 24) &&
              field[0].param_id == 0xFFFFFFFFu && field[0].paint == 2);
        CHECK(field[1].enemy == "gt4sample_megane_20_ide_00");
        CHECK(field[2].car == "lancer_ex_1800gsr_ic_turbo_83" && field[2].paint == 1);
        // The tune's set: the car's own but its suspension, turbine kit and tires.
        const ByteSpan lancer = cars->row(*sdb.labels("GENERIC_CAR")->id("lancer_ex_1800gsr_ic_turbo_83"));
        const ByteSpan own = sdb.table("DEFAULT_PARTS")->row(u32(lancer[0] | lancer[1] << 8 | lancer[2] << 16 | u32(lancer[3]) << 24));
        const ByteSpan tuned = sdb.table("DEFAULT_PARTS")->row(field[2].parts_id);
        std::vector<int> changed;
        for (size_t t = 1; t <= 26 && own.size() >= 208 && tuned.size() >= 208; ++t)
            if (!std::equal(own.begin() + 8 * (t - 1), own.begin() + 8 * t, tuned.begin() + 8 * (t - 1))) changed.push_back(int(t));
        std::printf("  tune: types changed");
        for (int t : changed) std::printf(" %d", t);
        std::printf("\n");
        CHECK((changed == std::vector<int>{3, 14, 25, 26}));
    }
    const std::vector<db::Opponent> own = pool("pr_x_m_opp_0002");
    CHECK(own.size() == 1 && own[0].car == "civic_sir2_92");
    const db::ModEventStatus* st = nullptr;
    for (const db::ModEventStatus& s : sdb.mod_events().statuses()) st = &s;
    CHECK(st && st->loaded());
    if (st) {
        for (const std::string& w : st->warnings) std::printf("  warning: %s\n", w.c_str());
        auto warned = [&](const char* about) {
            return std::any_of(st->warnings.begin(), st->warnings.end(), [about](const std::string& w) { return w.find(about) != std::string::npos; });
        };
        CHECK(warned("ayc_on") && warned("no_such_car"));
    }
    // The pace: Arcade's Hard (and Easy) race's percents; race 3 the base's, the Clubman Cup's first.
    const ByteSpan r1 = m.row("pr_x_m_opp_0001"), r2 = m.row("pr_x_m_opp_0002"), r3 = m.row("pr_x_m_opp_0003");
    const ByteSpan hard = m.row("formula_h"), easy = m.row("formula"), clubman = m.row("pr_clubman_0001");
    auto pace = [](ByteSpan a, ByteSpan b) { return a.size() > 0x6A && b.size() > 0x6A && std::equal(a.begin() + 0x57, a.begin() + 0x63, b.begin() + 0x57); };
    CHECK(pace(r1, hard) && pace(r2, easy) && pace(r3, clubman) && !pace(r3, m.row("am_sunday_0001")));
    CHECK(r1.size() > 0x6A && r1[0x4F] == 0 && std::all_of(r1.begin() + 0x65, r1.begin() + 0x6B, [](u8 b) { return b == 0; }));
    const db::ModRaceRules* rules = sdb.mod_events().rules("pr_x_m_opp_0001");
    CHECK(rules && rules->start == 1 && rules->grid == 1 && rules->place == 1);
    const db::ModRaceRules* plain = sdb.mod_events().rules("pr_x_m_opp_0003");
    CHECK(plain && plain->start == -1 && plain->grid == 0 && plain->place == 0);
    CHECK(m.f->clean());
}

// A championship's own points, and its prize car: on PresentData's lists as the disc's events' cars, given by the map's present
// page once the championship is won, its mark kept with the event's records.
TEST(disc_mod_event_points_and_prize_car) {
    Disc* disc = gt4_disc();
    if (!disc) SKIP("set GT4R_DISC to a Gran Turismo 4 disc");
    ModEventFlow m(*disc, "prize",
                   "[event]\ntitle = Prize\nleague = r/beginner/beginner\nchampionship = yes\nprizes = 1000\nbonus = 5000\n"
                   "prize_cars = lancer_ex_1800gsr_ic_turbo_83:0, civic_sir2_92\npoints = 25, 18, 15\n"
                   "[field]\nopponents = civic_sir2_92\n[race1]\ncourse = tsukuba\nlaps = 1\n[race2]\ncourse = mini\nlaps = 1\n");
    const menu::ProgressReport r = menu::play_progress(*m.f->rt, menu::default_progress_plan(*m.f->rt));
    if (!r.ok) std::printf("  error: %s\n", r.error.c_str());
    const std::shared_ptr<menu::GameNatives> n = menu::natives_of(*m.f->rt);
    CHECK(menu::championship_points(n->db(), 0, "am_x_m_prize_0201") == 25 && menu::championship_points(n->db(), 2, "am_x_m_prize_0200") == 15 &&
          menu::championship_points(n->db(), 3, "am_x_m_prize_0201") == 0 && menu::championship_points(n->db(), 0, "am_sunday_0501") == 10);
    script::Vm& vm = m.f->rt->vm();
    const std::vector<Value>* detail = vm.lookup("GTmodeProject::PresentData::detail_carlist").items();
    const std::vector<Value>* content = vm.lookup("GTmodeProject::PresentData::content_carlist").items();
    CHECK(detail && content && !detail->empty() && detail->back().to_string() == "am_x_m_prize_0200" && content->back().to_string() == "lancer_ex_1800gsr_ic_turbo_83");
    CHECK(n->mod_presents.size() == 1 && detail && n->disc_presents + 1 == detail->size());
    const menu::GameState& g = m.f->rt->game();
    bool got = false;
    for (const menu::GarageEntry& e : g.garage) got = got || (e.used && e.car == "lancer_ex_1800gsr_ic_turbo_83");
    std::printf("  won %d, prize car got %d, mark %d\n", int(m.won("am_x_m_prize_0200")), int(got), int(g.mod_race_units.count("present:am_x_m_prize_0200")));
    CHECK(r.ok && m.won("am_x_m_prize_0200") && got && g.mod_race_units.count("present:am_x_m_prize_0200"));
    CHECK(m.f->clean());
}
