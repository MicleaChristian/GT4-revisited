// MRaceData: an event of the car database's RACE table as the menus read it (the natives at
// 0x1A0F80 on; docs/formats/database.md "RACE"), and the opponents' pool of a race (its file
// specdb/<set>/RACES/<the race's code>).

#include "gt4r/menu/game_bspec.h"
#include "gt4r/formats/db/race_labels.h"
#include "gt4r/formats/db/mod_events.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/race_natives.h"
#include "gt4r/menu/prologue_passcode.h"
#include "gt4r/menu/prologue_license.h"
#include "gt4r/sim/car_spec.h"
#include "gt4r/sim/pit_tires.h"
#include "gt4r/sim/showroom.h"

#include "gt4r/formats/db/specdb_prologue.h"

#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace gt4r::menu {

using script::Args;
using script::Kind;
using script::Value;
using script::Vm;

namespace {

u16 r16(ByteSpan r, size_t o) { return r.size() >= o + 2 ? u16(r[o] | r[o + 1] << 8) : 0; }
u32 r32(ByteSpan r, size_t o) { return r.size() >= o + 4 ? u32(r[o]) | u32(r[o + 1]) << 8 | u32(r[o + 2]) << 16 | u32(r[o + 3]) << 24 : 0; }
u8 r8(ByteSpan r, size_t o) { return o < r.size() ? r[o] : 0; }

} // namespace

// The race's pool of opponents: u32 count, u32 0, then {u64 ENEMY_CARS code, s64 paint + 1
// (-1: any)} each (0x4472C0).
std::vector<std::pair<std::string, int>> race_entries(Database& d, const std::string& race) {
    std::vector<std::pair<std::string, int>> out;
    const u64 code = d.code(kRaceTable, race);
    if (code == kNoCode || !d.db) return out;
    // (Prologue's files carry its own table numbers: specdb_prologue.h.)
    // (the mods' cars that join the pool with it: SpecDb::race_file)
    const std::optional<Bytes> file = d.db->prologue() ? d.rt->reader()(d.db->folder() + db::prologue::races_file(u32(code))) : d.db->race_file(u32(code));
    if (!file || file->size() < 8) return out;
    const u32 n = r32(*file, 0);
    for (u32 i = 0; i < n && 8 + (i + 1) * 16 <= file->size(); ++i) {
        const size_t o = 8 + i * 16;
        const u32 table = d.db->prologue() ? db::prologue::table_id(r32(*file, o + 4)) : r32(*file, o + 4);
        const u64 c = u64(r32(*file, o)) | u64(table) << 32;
        const s64 paint = s64(u64(r32(*file, o + 8)) | u64(r32(*file, o + 12)) << 32);
        out.emplace_back(d.label(c), paint < 0 ? -1 : int(paint - 1));
    }
    return out;
}

void install_race_classes(GameNatives& n, script::Module& menu) {
    GameNatives* np = &n;
    auto cls = make_class(menu, "MRaceData");
    // available(label): the RACE table has the label (0x1A2A90).
    static_fn(*cls, "available", [np](Vm&, const Value&, Args a) { return number(np->db().code(kRaceTable, arg_text(a, 0)) != kNoCode); });
    cls->construct = [np](Vm&, Args a) {
        auto race = std::make_shared<Object>("MRaceData");
        const std::string label = arg_text(a, 0);
        race->set("race_code", text(label));
        // The license tests' and missions' rows carry the region ("usl0m0001" for "l0m0001"): the
        // labels tried as Database::race_unit does (0x430D20).
        std::string found = label;
        for (const std::string& tried : db::race_labels(label, np->rt.region()))
            if (!label.empty() && np->db().code(kRaceTable, tried) != kNoCode) {
                found = tried;
                break;
            }
        auto row = [np, found]() { return np->db().row("RACE", found); };
        // The medal times as text: minutes, seconds (+0x76 ..) and milliseconds (+0x1A ..).
        auto medal = [row](size_t m, size_t ms) {
            return [row, m, ms] {
                const ByteSpan r = row();
                u32 t = u32(r8(r, m)) * 60000 + u32(r8(r, m + 1)) * 1000 + r16(r, ms);
                if (!t) t = kNoTime;
                return text(time_text(t));
            };
        };
        race->property("gold_time", medal(0x76, 0x1A));
        race->property("silver_time", medal(0x78, 0x1C));
        race->property("bronze_time", medal(0x7A, 0x1E));
        race->property("entry_num", [row] { return number(r8(row(), 0x3E)); });
        race->property("course_code", [row, np] {
            const ByteSpan r = row();
            return r.size() >= 8 ? text(np->db().label(u64(r32(r, 0)) | u64(r32(r, 4)) << 32)) : text("");
        });
        // car_code(i): the label of entry i of the race's pool (an ENEMY_CARS row's).
        race->method("car_code", [np, label](Vm&, const Value&, Args a) {
            const auto entries = race_entries(np->db(), label);
            const s32 i = arg_int(a, 0);
            return i >= 0 && size_t(i) < entries.size() ? text(entries[size_t(i)].first) : Value{};
        });
        auto byte = [row](size_t at, s32 scale) {
            return [row, at, scale](Vm&, const Value&, Args) { return number(s32(r8(row(), at)) * scale); };
        };
        race->method("getNeedLicense", byte(0x45, 1));
        race->method("getNeedDrivetrain", byte(0x46, 1));
        race->method("getNeedAspiration", byte(0x48, 1));
        race->method("getNeedCarType", byte(0x49, 1));
        race->method("getNeedTire", byte(0x4A, 1));
        race->method("getNeedPs", byte(0x92, 10));
        race->method("getNeedPrice", byte(0x93, 10000));
        race->method("getLimitedWeight", byte(0x94, 10));
        race->method("getLimitedLength", byte(0x95, 100));
        race->method("getNeedCountryID", byte(0x96, 1));
        race->method("getNumberOfLaps", byte(0x43, 1));
        race->method("getLimitTime", [row](Vm&, const Value&, Args) { return number(r16(row(), 0x18)); });
        // getNeedCountry(): the countries by name (0x692860).
        race->method("getNeedCountry", [row](Vm&, const Value&, Args) {
            static const char* const one[7] = {"JP", "US", "GB", "IT", "FR", "DE"};
            const u8 c = r8(row(), 0x96);
            if (c >= 1 && c <= 6) return Value::array({text(one[c - 1])});
            if (c == 7) return Value::array({text("DE"), text("BE"), text("SE"), text("FR"), text("IT"), text("GB"), text("NL"), text("ES")});
            return Value::array({});
        });
        race->method("getNeedYearRange", [row](Vm&, const Value&, Args) {
            const ByteSpan r = row();
            return Value::array({number(s16(r16(r, 0x38))), number(s16(r16(r, 0x3A)))});
        });
        // Prizes: places 1 .. 6 (+0x20, u16 x 100 credits); the series' (+0x2C).
        race->method("getPrize", [row](Vm&, const Value&, Args a) {
            const s32 p = arg_int(a, 0);
            return number(p >= 0 && p < 6 ? s32(r16(row(), 0x20 + 2 * size_t(p))) * 100 : 0);
        });
        race->method("getPrizeGC", [row](Vm&, const Value&, Args) { return number(s32(s16(r16(row(), 0x2C))) * 100); });
        // The championship's points: 10, 6, 4, 3, 2, 1 (the program's table at 0x6A6EF0).
        race->method("getAdditionalDriversPoints", [np, found](Vm&, const Value&, Args a) { return number(championship_points(np->db(), arg_int(a, 0), found)); });
        // getAllowedCarList(): the GENERIC_CAR labels of the row's ALLOW_ENTRY row (0x1A2BB0: its 60 slots of 8 bytes,
        // a slot of all 0xFF empty and skipped, not the list's end); nil when the race has none.
        race->method("getAllowedCarList", [row, np](Vm&, const Value&, Args) {
            const ByteSpan r = row();
            if (r.size() < 0x10 || r32(r, 0x08) == 0xFFFFFFFFu) return Value{};
            const db::Table* allow = np->db().db ? np->db().db->table("ALLOW_ENTRY") : nullptr;
            const ByteSpan list = allow ? allow->row(r32(r, 0x08)) : ByteSpan{};
            std::vector<Value> out;
            for (size_t o = 0; o + 8 <= list.size() && o < 60 * 8; o += 8) {
                if (r32(list, o) == 0xFFFFFFFFu && r32(list, o + 4) == 0xFFFFFFFFu) continue;
                out.push_back(text(np->db().label(make_code(kCarTable, r32(list, o)))));
            }
            return Value::array(std::move(out));
        });
        return object_value(race);
    };
}

} // namespace gt4r::menu

namespace gt4r::menu {

// A championship's points for a place (0 first; the program's signed bytes at 0x6A6EF0, read
// from the user's own program; none when its tables are not mapped).
s32 championship_points(Database& d, int place, const std::string& race) {
    if (!race.empty() && d.db && !d.db->prologue())
        if (const db::ModEventSeries* m = d.db->mod_events().series_of(race); m && !m->points.empty())
            return place >= 0 && size_t(place) < m->points.size() ? m->points[size_t(place)] : 0;
    if (place < 0 || place >= 6 || !d.program.known()) return 0;
    return s32(s8(d.program.b(kChampionshipPoints + u32(place))));
}

s32 Runtime::points_for_place(int place) {
    const std::shared_ptr<GameNatives> n = natives_of(*this);
    return n ? championship_points(n->db(), place) : 0;
}

// A distance driven added to a car's condition as the race's step does (0x35DE20, 0x35DD00):
// the odometer (whole meters, capped at 100,000,000; 0x343518), and unless the car has no
// wear the engine's distance up to its limit (0x3435E8), the oil's (0x343708: from below 0 it
// counts up to 0 and then starts again at three times its run-in length; else up to its limit)
// and the body's (0x3439E8). The limits from the program's static block (0x620CD8 +0xD0 on, in
// 100,000 m: the new engine -3, its limit 100 from that, the run-in -2 x 0.5, the oil's limit
// 60; 0x350678) and the body's from 0x620AF6 (x 1,000 m; 0x366100). ❓ Added once for the whole
// distance here, where the race adds it a step at a time (the oil's start again differs by the
// step that crosses 0).
void add_distance(Database& d, CarRecord& rec, float meters) {
    rec.set_odometer(std::min<u32>(rec.odometer() + u32(meters), 100'000'000));
    if (rec.no_wear() || !d.program.known()) return;
    const sim::Program& p = d.program;
    const float k = 100'000.0f;
    const float engine_new = -float(p.b(0x620CD8 + 0xD0)) * k, engine_max = float(p.b(0x620CD8 + 0xD3)) * k + engine_new;
    const float run_in = -float(p.b(0x620CD8 + 0xD5)) * k * 0.5f, oil_max = float(p.b(0x620CD8 + 0xD7)) * k;
    const float body_max = float(s16(p.h(0x620AF6))) * 1000.0f;
    rec.set_condition(1, std::min(rec.condition(1) + meters, engine_max));
    float oil = rec.condition(2);
    if (oil < 0) {
        oil += meters;
        if (oil >= 0) oil = -run_in * 3.0f + oil;
    } else
        oil = std::min(oil + meters, oil_max);
    rec.set_condition(2, oil);
    rec.set_condition(4, std::min(rec.condition(4) + meters, body_max));
}

// The race count of a championship's label and the index of one of its races: the label ends
// in two digits of each ("..._0500": five races, the championship itself; "..._0503": its third).
int series_race_count(const std::string& label) { return label.size() >= 6 ? std::atoi(label.substr(label.size() - 4, 2).c_str()) : 0; }

namespace {

// A race record unit's update (0x430A58): a unit of no kind takes the kind and the result as
// best and last; one of the same kind takes the last, and the best when it is better; another
// kind is left.
void unit_result(u32& w, u32 type, u32 result) {
    const u32 have = w & 15;
    result &= 15;
    if (have == 0) {
        w = (w & ~0xFFFu) | type | result << 4 | result << 8;
        return;
    }
    if (have != type || have > 3) return;
    w = (w & ~0xF00u) | result << 8;
    if (result < ((w >> 4) & 15)) w = (w & ~0xF0u) | result << 4;
}
// The unit's best score (0x430A20): kept when higher, capped at 255.
void unit_score(u32& w, int score) {
    const u32 v = u32(std::clamp(score, 0, 255));
    if (((w >> 16) & 0xFF) < v) w = (w & ~(0xFFu << 16)) | v << 16;
}

} // namespace

std::vector<int> championship_grid_places(const std::vector<s32>& kg, const std::vector<s32>& ps) {
    const size_t n = std::min(kg.size(), ps.size());
    std::vector<s32> ratio(n, 0);
    for (size_t i = 0; i < n; ++i) ratio[i] = ps[i] > 0 ? kg[i] / ps[i] : 0;
    std::vector<int> rank(n, 0), places(n, int(n) - 1);
    for (size_t i = 1; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j) {
            if (ratio[i] == ratio[j]) continue;
            ++rank[ratio[j] < ratio[i] ? i : j];
        }
    std::vector<bool> taken(n, false);
    for (size_t k = 1; k < n; ++k) {
        size_t at = size_t(rank[k]);
        while (at < n && taken[at]) ++at;
        if (at >= n) at = n - 1;
        places[k] = int(at), taken[at] = true;
    }
    if (n) places[0] = int(n) - 1;
    return places;
}

std::vector<int> championship_grid_places(Runtime& rt, const std::vector<std::pair<std::string, std::optional<sim::Equipment>>>& entries) {
    const std::shared_ptr<GameNatives> n = natives_of(rt);
    const sim::Showroom* showroom = n ? n->db().showroom() : nullptr;
    if (!showroom) return {};
    std::vector<s32> kg, ps;
    for (const auto& [car, eq] : entries) {
        const std::optional<sim::ShowroomFigures> fig = eq ? showroom->figures(*eq) : n->db().stock_showroom(car);
        kg.push_back(fig ? s32(fig->weight) : 0), ps.push_back(fig ? gt3r::ee::to_int(fig->power) : 0);
    }
    return championship_grid_places(kg, ps);
}

bool resumed_championship_field(Runtime& rt, RaceRequest& q) {
    const std::shared_ptr<GameNatives> n = natives_of(rt);
    const GameState& s = rt.game();
    if (!n || q.sequence != "championship" || s.series.races_run < 1 || q.overwrite_enemy_num > 0 || s.series.entrants.size() < 2) return false;
    Database& d = n->db();
    std::vector<std::pair<std::string, int>> pool;
    for (const std::string& label : db::race_labels(q.race, rt.region()))
        if (pool.empty() && !label.empty()) pool = race_entries(d, label);
    std::vector<bool> taken(pool.size());
    RaceRequest out = q;
    out.entries.assign(1, q.car), out.entry_paints.assign(1, -1), out.entry_enemies.assign(1, std::string());
    for (size_t k = 1; k < s.series.entrants.size(); ++k) {
        const GameState::Series::Entrant& e = s.series.entrants[k];
        if (e.code == ~u64(0) || (e.code >> 32) != kCarTable) continue;
        const std::string car = d.label(e.code);
        if (car.empty()) continue;
        std::string enemy;
        for (size_t i = 0; i < pool.size() && enemy.empty(); ++i) {
            const ByteSpan row = taken[i] ? ByteSpan() : d.row("ENEMY_CARS", pool[i].first);
            if (row.size() >= 4 && d.label(make_code(kCarTable, r32(row, 0))) == car) enemy = pool[i].first, taken[i] = true;
        }
        out.entries.push_back(car), out.entry_paints.push_back(e.paint), out.entry_enemies.push_back(std::move(enemy));
    }
    if (out.entries.size() < 2) return false;
    out.overwrite_enemy_num = s32(out.entries.size() - 1);
    q = std::move(out);
    return true;
}

void start_quick_work(Runtime& rt, const RaceRequest& q) {
    GameState& s = rt.game();
    s.quick_work.reset();
    QuickWork& w = quick_work(s);
    if (q.sequence == "time_trial" || q.sequence == "freerun" || q.sequence == "machinetest") w.set("BestTime", s32(QuickWork::kNoTime)); // 0x112E78, 0x117718, 0x116070
    if (q.sequence == "freerun") w.set("canLoadGhost", 1); // 0x117718
    // The B-spec button (Arcade's race 0x111A40, its time trial 0x112E78, the free run 0x117718: 0x110CB8): on a paved course
    // (its COURSE row's +0x10 0) whose row's byte +0x14 is not 0.
    const bool arcade = q.sequence == "single_race" || q.sequence == "time_trial";
    if (const std::shared_ptr<GameNatives> n = natives_of(rt); n && (arcade || q.sequence == "freerun")) {
        const ByteSpan course = n->db().row("COURSE", q.course);
        const int kind = course.size() > 0x10 ? course[0x10] : -1;
        w.set("IsBSpec", kind == 0 && course.size() > 0x14 && course[0x14] ? 1 : 0);
        if (arcade) { // (0x111B50, 0x112FE8)
            const int tire = kind == 3 ? 12 : q.tire;
            w.set("IsDryCourse", kind == 2 || kind == 3 ? 0 : 1);
            w.set("QuickTunePowerLevel", 0), w.set("QuickTuneWeightLevel", 0);
            w.set("QuickTuneFrontTireType", tire), w.set("QuickTuneRearTireType", tire);
            w.set("QuickTuneTransmission", q.manual ? 1 : 0);
            w.set("QuickTuneDrivingAssist", q.assist_asm ? 2 : q.assist_tcs ? 1 : 0);
            w.set("IsQuickTuned", 0);
        }
    }
    // The player's own start of an event (0x114334, a championship's 0x119A78: the event's license).
    if (const std::shared_ptr<GameNatives> n = natives_of(rt); n && (q.sequence == "solo_event" || q.sequence == "championship")) {
        std::string found = q.race;
        ByteSpan row;
        for (const std::string& label : db::race_labels(q.race, rt.region()))
            if (row.empty() && !label.empty()) {
                row = n->db().row("RACE", label);
                if (!row.empty()) found = label;
            }
        if (q.sequence == "championship" && (!s.suspended || s.series.label != found))
            s.series = {found, 0, series_race_count(found), {}};
        w.set("IsASpec", event_aspec_allowed(n->db(), s, r8(row, 0x45)) ? 1 : 0);
    }
    // The photo drive's fill (0x11B2D0): A-spec and B-spec both offered (+0x490, +0x494 = 1) whatever the course; its page's
    // B-spec button (quick-freerun's Spectator) by it.
    if (q.sequence == "photo_drive") w.set("IsASpec", 1), w.set("IsBSpec", 1);
    if (q.sequence == "machinetest") w.set("DisableLogger", 1); // 0x116124
    // A course visit's one day, put when the sequence ends (GameState::end_race_sequence).
    const int course_kind = q.sequence == "freerun" ? 1 : q.sequence == "practice" ? 3 : q.sequence == "photo_drive" ? 4 : q.sequence == "machinetest" ? 6 : 0;
    if (const std::shared_ptr<GameNatives> n = natives_of(rt); n && course_kind && s.race_session.sequence == q.sequence)
        s.race_session.course_kind = u8(course_kind), s.race_session.course_code = n->db().code(kCourseTable, q.course);
    if (q.sequence == "license_race") w.set("BestTime", s32(QuickWork::kNoTime)), w.set("canLoadGhost", 1); // ❓ (Prologue's constructor is not read: dashes, as before; ✔ its card icon is lit on lessons 1 and 2)
    if (q.sequence == "license") {
        // Tests 5, 10 and 15 of B, A, IB and IA run in 0x114E38 (its fill 0x115310: no ghost to load, no Analyzer), the others
        // in 0x11CB38 (0x11D340: a ghost to load unless the RACE row's byte +0x75 is set; ❓ the Analyzer's two other cases,
        // 0x11D400, are not read).
        const std::shared_ptr<GameNatives> n = natives_of(rt);
        ByteSpan row;
        for (const std::string& label : db::race_labels(q.race, rt.region()))
            if (row.empty() && n && !q.race.empty()) row = n->db().row("RACE", label);
        const int test = q.race.size() >= 7 ? std::atoi(q.race.c_str() + 3) : 0;
        const bool short_one = q.race.compare(0, 3, "l0s") != 0 && q.race.compare(0, 3, "l0c") != 0 && (test == 5 || test == 10 || test == 15);
        if (short_one) w.set("DisableLogger", 1);
        else w.set("canLoadGhost", row.size() > 0x75 && row[0x75] ? 0 : 1);
    }
}

// A ranking entry's pass code (0x10F718 -> 0x44B258; docs/formats/menu.md "After a race"): ten fields packed, the record's kind 17
// (0x44AC20), the car's place among GENERIC_CAR's row ids and the course's among COURSE's (0x4482C0, 0x448398: 0x449190), a flag
// (the free run's and machine test's: the car as sold, 0x445B88), the car's power (PS) and weight (kg) as the showroom gives them
// (0x364E90, 0x364FA8), the run's kind (0 the time trial, 1 the free run, 2 a license test, 3 the 400 m test, 4 the 1000 m, 5 the
// top speed: 0x116268, 0x116440, 0x1165B8), the time (the top speed's: its +0x6CC x 1000, truncated), and two
// more: the front and rear tires' kinds (0x4462E0, 0x446320), or a license test's category (B 0, A 1, IB 2, IA 3, S 4, coffee 5:
// RaceLicense::vf96 0x3BCB38 by the race's label) and its number less one; the first four bits a hash of the real clock's
// seconds (0x44AF40). ✔ The original's codes on the reference cards (a B-1 run, a time trial of the Ka at Tsukuba) decode to
// the fields ours makes of the same runs (test disc_gt4_pass_codes_of_the_original). ❓ The car-as-sold check compares the parts but the tires
// and the wheels and wing with the car as sold (0x445B88 reads a parts row of its own: not followed to its end).
std::string ranking_pass_code(Database& d, const RaceResult& r, int kind, u32 time) {
    const sim::Program& p = d.program;
    if (!p.known() || !d.db || d.db->prologue() || !r.equipment) return "--------";
    std::array<u8, 8> a, b;
    for (u32 i = 0; i < 8; ++i) a[i] = p.b(0x6A7C88 + i), b[i] = p.b(0x6A7C90 + i);
    const menu::PassCoder coder(a, b, menu::PassLayout::gt4());
    const sim::Equipment& eq = *r.equipment;
    std::string car;
    for (const RaceResult::Finisher& f : r.order)
        if (f.entry == 0) car = f.car;
    const s32 car_place = prologue_table_place(d, "GENERIC_CAR", kCarTable, car), course_place = prologue_table_place(d, "COURSE", kCourseTable, r.course);
    u32 ps = 0, kg = 0;
    if (const sim::Showroom* sr = d.showroom())
        if (const std::optional<sim::ShowroomFigures> fig = sr->figures(eq)) ps = u32(gt3r::ee::to_int(fig->power)), kg = u32(s32(fig->weight));
    u32 stock = 0;
    if (kind == 1 || kind == 3) {
        sim::Equipment sold;
        if (sim::stock_car(*d.db, p, car, sold)) {
            stock = 1;
            for (u32 slot = sim::Equipment::Brake; slot <= sim::Equipment::Tcsc; slot += 8)
                if (slot != sim::Equipment::FrontTire && slot != sim::Equipment::RearTire && eq.part(slot) != sold.part(slot)) stock = 0;
        }
    }
    u32 f8 = sim::tire_kind(*d.db, eq, 0), f9 = sim::tire_kind(*d.db, eq, 1);
    if (kind == 2) {
        // (the race's label as the region names it: "usl0b0001")
        std::string label;
        for (const std::string& tried : db::race_labels(r.race, d.rt->region()))
            if (label.empty() && d.code(kRaceTable, tried) != kNoCode) label = tried;
        f8 = 0xFFFFFFFC, f9 = 0xFFFFFFFF; // (none: -4, -1)
        if (label.size() >= 9 && label[2] == 'l') {
            const char c = label[4], i = label[3];
            const int cat = c == 'b' ? (i == 'i' ? 6 : 4) : c == 'a' ? (i == 'i' ? 7 : 5) : c == 's' ? 8 : c == 'c' ? 9 : 0;
            f8 = u32(cat - 4), f9 = u32(std::atoi(label.c_str() + 5) - 1);
        }
    }
    // The hash's word (0x44AF40): the real clock (0x548918 less its base), ❓ taken as the seconds from 2000-01-01, local.
    std::tm base{};
    base.tm_year = 100, base.tm_mday = 1, base.tm_isdst = -1;
    const std::time_t now = std::time(nullptr), from = std::mktime(&base);
    const u32 clock = now > from ? u32(now - from) : 0;
    return coder.encode(std::vector<u32>{17, u32(car_place), u32(course_place), stock, ps, kg, u32(kind), time, f8, f9}, clock);
}

// The program's result routines (docs/formats/menu.md "After a race"). The race's menus' work
// (MQuickWork) gets what the routines write into it: the prize, the rows in finishing order
// (0x114390, 0x11A168, 0x11C1D8), the player's place, and a championship's grand prize and rank.
s64 Runtime::race_finished(const RaceResult& r) {
    const std::shared_ptr<GameNatives> n = natives_of(*this);
    GameState& s = game();
    if (!n) return 0;
    Database& d = n->db();
    auto known = [&d, region = region()](const std::string& label) {
        for (const std::string& tried : db::race_labels(label, region))
            if (!label.empty() && d.code(kRaceTable, tried) != kNoCode) return tried;
        return label;
    };
    const std::string race = known(r.race);
    const u64 race_code = d.code(kRaceTable, race);
    const int unit = d.race_unit(race);
    // A mod event's race (a RACE row of formats/db/mod_events.h, its id 0x40000000 and up) has no unit in the save's array: its
    // record is kept by its label (GameState::mod_race_units).
    const bool mod_race = unit < 0 && race_code != kNoCode && (u32(race_code) & 0x40000000u) != 0;
    const bool recorded = unit >= 0 || mod_race;
    u32 no_record = 0;
    u32& w = unit >= 0 ? s.race_units[size_t(unit)] : mod_race ? s.mod_race_units.emplace(race, 0xFFF0u).first->second : no_record;
    const ByteSpan row = d.row("RACE", race);
    auto prize_of = [&row](int place) { return place >= 0 && place < 6 && row.size() >= 0x2C ? s64(u16(row[0x20 + 2 * size_t(place)] | row[0x21 + 2 * size_t(place)] << 8)) * 100 : 0; };
    static const char* const kNames[16] = {"1", "2", "3", "4", "5", "6", "7", "8", "abandon", "gold", "silver", "bronze", "red", "failed", "view", "NONE"};
    auto result_number = [](const std::string& name) {
        for (u32 i = 0; i < 16; ++i)
            if (name == kNames[i]) return i;
        return 15u;
    };
    // The B-spec driver's record back into its book (0x468AF0 -> 0x468860), and the course's marks.
    // (0x468AF0 is called by the event's sequence 0x113B48, the championship's 0x118EF0, the free run's 0x116E20 and photo
    // drive's 0x11ABE0; not by practice's 0x1181C8 or the machine test's 0x115A90.)
    const bool course_book = r.kind == RaceResult::Kind::Course && (r.course_kind == 1 || r.course_kind == 4);
    if (r.bspec_record && (r.kind == RaceResult::Kind::Event || r.kind == RaceResult::Kind::Championship || course_book)) {
        std::optional<size_t> at = r.bspec_course ? bspec_course_unit(d, s, r.course) : std::nullopt;
        // Doubled (0x468A60): a run whose conductor's vf6 gives 0 (a race; a free run's 0x3F5518 gives 1, photo drive's is a
        // race's, but has one car), of two cars or more (cond + 0xF8A0), that the car finished (+0x5B6) in first place (its
        // place byte +0x5B3 at 1).
        int first = r.place;
        for (size_t i = 0; i < r.order.size(); ++i)
            if (r.order[i].entry == 0) first = int(i);
        const bool doubled = r.bspec_doubled || (r.kind != RaceResult::Kind::Course && r.order.size() >= 2 && r.finished && first == 0);
        const u8* marks = at ? s.course_record.data() + *at + 0x228 : nullptr;
        // Only over the book (and marks) the run started from. And not a doubled change that would go below zero: the
        // program's 16-bit store would wrap there (❓ whether a run can lower its record is not read; a doubled fall that
        // stays at or above zero is written as the program writes it).
        const bool same = r.bspec_start && *r.bspec_start == s.bspec_book && (!marks || std::equal(marks, marks + 8, r.bspec_start_marks.begin()));
        bool below = false;
        const int cls = std::clamp(r.bspec_class, 0, 7);
        for (int t = 0; t < 3 && doubled; ++t)
            for (int c = 0; c < 8; ++c)
                if (!(cls == 0 && c == 7)) {
                    const s32 v = (*r.bspec_record)[size_t(t * 16 + c * 2)] | (*r.bspec_record)[size_t(t * 16 + c * 2 + 1)] << 8;
                    below = below || 2 * v < s32(s.bspec_book[size_t(t * 64 + c * 8 + cls)]);
                }
        for (int m = 0; m < 8 && doubled && marks; ++m) below = below || 2 * s32((*r.bspec_record)[size_t(0x30 + m * 2 + 1)]) < s32(marks[m]);
        if (!same || below) {
            note(same ? "B-spec: a doubled change below zero, the book kept" : "B-spec: the run did not start from the saved book, the book kept");
        } else {
            bspec::write_back(s.bspec_book, cls, *r.bspec_record, doubled, at ? 2 : 0, at ? s.course_record.data() + *at + 0x228 : nullptr);
            // The sequence's next run starts from the book as it is now (0x468710 is called before every run).
            s.race.bspec_book = s.bspec_book;
            if (at) std::copy_n(s.course_record.data() + *at + 0x228, 8, s.race.bspec_course_marks.begin());
        }
    }
    // The player's place in the finishing order (0x110570), or the one given.
    int place = r.place;
    for (size_t i = 0; i < r.order.size(); ++i)
        if (r.order[i].entry == 0) place = int(i);
    // The race's menus' rows: every car in finishing order with its time (0x114390); a race the
    // player did not finish has "-" rows and no times (0x110898; ❓ here empty rows).
    QuickWork& work = quick_work(s);
    auto fill_rows = [&](bool cleared) {
        if (r.order.empty()) return;
        work.rows.assign(r.order.size(), QuickRow{});
        for (size_t i = 0; i < r.order.size(); ++i) {
            QuickRow& q = work.rows[i];
            if (cleared) {
                q.time_ms = QuickWork::kNoTime;
                continue;
            }
            q.car = r.order[i].car, q.paint = r.order[i].paint;
            q.time_ms = r.order[i].finished ? r.order[i].time_ms : QuickWork::kNoTime;
            if (r.order[i].entry == 0) work.set("playerGridNumber", s32(i));
        }
        work.set("numberOfEntries", s32(r.order.size()));
    };
    // The car's condition: the race's block copied back into the garage car (0x10FA58: the car's +0x6DC into the riding
    // car's record, Status + 0x13DD8, by the Gran Turismo mode sequences that call it), so its distances and its dirt are
    // the step's. A run without the block: its distance added (0x35DE20's distances, once for the run).
    if (r.garage_slot >= 0 && size_t(r.garage_slot) < s.garage.size() && s.garage[size_t(r.garage_slot)].record) {
        CarRecord& rec = *s.garage[size_t(r.garage_slot)].record;
        if (r.condition) std::copy(r.condition->begin(), r.condition->end(), rec.bytes.begin() + 0x498);
        else if (r.distance_m > 0) add_distance(d, rec, r.distance_m);
    }
    // The player's totals (0x10FA58, called by the event's sequence 0x113B48, the machine test's 0x115A90, the free run's
    // 0x116E20, practice's 0x1181C8, the championship's 0x118EF0 and photo drive's 0x11ABE0; not by the license tests',
    // the missions' or Arcade's; added at the sequence's end, 0x114058): the meters the B-spec driver drove (the car's
    // +0x7B0) to the B-spec total, the rest (+0x6D4 less those) to the A-spec one, truncated.
    const bool counted = r.kind == RaceResult::Kind::Event || r.kind == RaceResult::Kind::Championship || (r.kind == RaceResult::Kind::Course && r.course_kind != 7);
    if (counted && r.distance_m > 0) s.bspec_distance += s64(r.bspec_distance_m), s.aspec_distance += s64(r.distance_m - r.bspec_distance_m);
    DayEvent day;
    bool sequence_day = false; // the day is the sequence's, put when it ends
    s64 prize = 0;
    switch (r.kind) {
    case RaceResult::Kind::Event: {
        // 0x114498: not finished, no prize, a race counted as such; finished, the place's
        // prize and count, the score of a driven race, and the record when the place is the
        // sequence's best so far.
        day.b2 = 14;
        if (!r.finished) {
            ++s.rank_counts[0];
            day.b1 = 15, day.word = kNoTime;
            fill_rows(true);
        } else {
            const int p = std::clamp(place, 0, 15);
            prize = prize_of(p);
            if (p < 6) ++s.rank_counts[size_t(p) + 1];
            s.total_prize_money += prize;
            if (!r.watched && r.score >= 0) unit_score(w, r.score);
            if (p < s.race_session.best_place) {
                if (recorded) unit_result(w, 2, u32(p));
                s.race_session.best_place = p;
            }
            day.b1 = u8(p), day.word = r.time_ms;
            fill_rows(false);
            work.set("playerGridNumber", s32(p));
        }
        if (race == "family") day.type = 8, day.b3 = 2, day.code = d.code(kCourseTable, r.course.empty() ? s.race.course : r.course);
        else day.type = 3, day.code = race_code;
        work.set("prize", s32(prize));
        break;
    }
    case RaceResult::Kind::Championship: {
        // 0x119CB8 a race of the series, 0x119F28 its last: points by the finishing order
        // (0x3EEFE0; a player who did not finish gets none and the others move up, 0x3EF1E8),
        // the race's prize, its record; on the last race the series is won when no other
        // entrant has as many points as the player (0x3EF298): the series' record and its grand
        // prize (the row's +0x2C x 100); the player's rank among the first six (0x3EF2D8).
        const std::string series = known(r.series);
        if (s.series.label != series) s.series = {series, 0, series_race_count(series), {}};
        auto add_points = [&](bool skip_player) {
            int k = 0;
            for (const RaceResult::Finisher& f : r.order) {
                if (skip_player && f.entry == 0) continue;
                if (f.entry < 0) continue;
                if (size_t(f.entry) >= s.series.entrants.size()) s.series.entrants.resize(size_t(f.entry) + 1);
                GameState::Series::Entrant& e = s.series.entrants[size_t(f.entry)];
                if (e.code == ~u64(0)) e.code = d.code(kCarTable, f.car), e.paint = f.paint;
                e.points += championship_points(d, k, series);
                ++k;
            }
        };
        ++s.series.races_run;
        const bool last = s.series.races_run >= s.series.race_count;
        day.type = 3, day.code = race_code, day.b2 = 14;
        if (!r.finished) {
            fill_rows(true);
            add_points(true);
            ++s.rank_counts[0];
            day.b1 = 15, day.word = kNoTime;
            place = -1;
        } else {
            add_points(false);
            const int p = std::clamp(place, 0, 15);
            prize = prize_of(p);
            if (p < 6) ++s.rank_counts[size_t(p) + 1];
            if (!r.watched && r.score >= 0) unit_score(w, r.score);
            if (!last && recorded) unit_result(w, 2, u32(p)); // (driven or watched: only the score is the driver's)
            day.b1 = u8(p), day.word = r.time_ms;
            fill_rows(false);
            work.set("playerGridNumber", s32(p));
            // 0x11A168: each row (finishing order) the place's points (+0x37C + 4 i, getWeight: the Pts column) and the
            // entrant's points so far (+0x364 + 4 i, getPower: Total).
            for (size_t i = 0; i < work.rows.size() && i < r.order.size(); ++i) {
                const int entry = r.order[i].entry;
                work.rows[i].weight = championship_points(d, int(i), series);
                work.rows[i].power = entry >= 0 && size_t(entry) < s.series.entrants.size() ? s.series.entrants[size_t(entry)].points : 0;
            }
        }
        // The session's race (the series' label with the race's number, as the sequence asked for it): the prize
        // page's "<event> Race <n>" reads its last two digits (race_util's getSeriesRaceIndex).
        if (!r.race.empty()) work.race_label = r.race;
        s64 grand = 0;
        if (last) {
            if (s.series.entrants.empty()) s.series.entrants.resize(1);
            const s32 mine = s.series.entrants[0].points;
            bool won = true;
            int rank = 0;
            for (size_t k = 1; k < 6; ++k) {
                const s32 other = k < s.series.entrants.size() ? s.series.entrants[k].points : 0;
                if (other >= mine) won = false, ++rank;
            }
            const int series_unit = d.race_unit(series);
            if (won) {
                const ByteSpan srow = row;
                grand = srow.size() >= 0x2E ? s64(s16(u16(srow[0x2C] | srow[0x2D] << 8))) * 100 : 0;
                if (series_unit >= 0) unit_result(s.race_units[size_t(series_unit)], 2, 0);
                else if (mod_race && d.code(kRaceTable, series) != kNoCode) unit_result(s.mod_race_units.emplace(series, 0xFFF0u).first->second, 2, 0);
                day.b2 = 0;
            }
            if (recorded) unit_result(w, 2, u32(place < 0 ? 15 : place));
            work.set("GrandPrize", s32(grand));
            work.set("SeriesRank", s32(rank));
        }
        // (The race's prize and the grand prize are paid apart: the scripts pay `prize` and `GrandPrize` each.)
        s.total_prize_money += prize + grand;
        work.set("prize", s32(prize));
        break;
    }
    case RaceResult::Kind::Mission: {
        // A run the player's car did not finish (the pause's Exit, a time-out: its +0x5B6 clear) only goes in the
        // diary (0x11C2E0: the mission's day with place 15, note 15, no time); no prize, record or rows.
        if (!r.finished) {
            day.type = 5, day.b1 = 15, day.b2 = 15, day.word = kNoTime, day.code = race_code;
            break;
        }
        // 0x11C328 (the car finished): the place's prize whatever the place, the record's kind 3 with the place,
        // the score; the diary's mission day (place, note 15, time).
        const int p = std::clamp(place, 0, 15);
        prize = prize_of(p);
        s.total_prize_money += prize;
        if (recorded) unit_result(w, 3, u32(p));
        if (r.score >= 0) unit_score(w, r.score);
        day.type = 5, day.b1 = u8(p), day.b2 = 15, day.word = r.time_ms, day.code = race_code;
        fill_rows(false);
        work.set("playerGridNumber", s32(p));
        work.set("prize", s32(prize));
        break;
    }
    case RaceResult::Kind::License: {
        const u32 result = r.finished ? result_number(r.result) : 15;
        if (!d.db || !d.db->prologue()) {
            // 0x1105A8: only a graded run (the race's grade +0x88: 2 gold, 3 silver, 4 bronze, as results 9, 10, 11) is
            // kept: the test's unit, its ranking (time, result, the real date, the pass code); any other run (failed, not
            // finished, 13) is kept nowhere. The sequence's day takes the graded run whose time beats the sequence's best
            // so far (its result and time, the best then that time); none graded: a day with nothing in it (0x110800).
            if (result < 9 || result > 11) break;
            if (recorded) unit_result(w, 1, result);
            if (r.time_ms < s.race_session.license_best) {
                s.race_session.license_best = r.time_ms;
                day.type = 4, day.b1 = u8(result), day.b2 = 14, day.word = r.time_ms, day.code = race_code;
            }
            const std::string code = r.pass_code.empty() ? ranking_pass_code(d, r, 2, r.time_ms) : r.pass_code;
            const Value args[3] = {Value::integer(s32(r.time_ms)), Value::string(kNames[result]), Value::string(code)};
            const Value record = vm().attribute(vm().lookup("game"), "license_record");
            const Value label[1] = {Value::string(race)};
            const Value u = record.p ? vm().call(vm().attribute(record, "getUnit"), label) : Value{};
            if (u.p) vm().call(vm().attribute(u, "insertEntry"), args);
            break;
        }
        if (recorded) unit_result(w, 1, result);
        { // Prologue's license (prologue_natives.cpp): the medal, points and time into its record.
            const Value lic = vm().attribute(vm().lookup("game"), "license");
            const Value rec = lic.p ? vm().attribute(lic, "recordResult") : Value{};
            if (rec.kind == script::Kind::Function) {
                std::string car; // (the player's car, and the course: their places for the pass code, prologue_license.h)
                for (const RaceResult::Finisher& f : r.order)
                    if (f.entry == 0) car = f.car;
                const Value args[7] = {Value::string(r.race), Value::string(kNames[result]), Value::integer(r.finished ? s32(r.time_ms) : s32(kNoTime)),
                                       Value::integer(r.finished ? prologue_license_points(row, kNames[result], r.time_ms) : 0),
                                       Value::string(r.name), Value::integer(prologue_table_place(d, "GENERIC_CAR", kCarTable, car)),
                                       Value::integer(prologue_table_place(d, "COURSE", kCourseTable, r.course))};
                vm().call(rec, args);
            }
        }
        day.type = 4, day.b1 = u8(result), day.b2 = 14, day.word = r.finished ? r.time_ms : kNoTime, day.code = race_code;
        // The test's ranking (0x4320B8): a finished run with a time.
        if (r.finished && r.time_ms && result != 15) {
            const Value args[3] = {Value::integer(s32(r.time_ms)), Value::string(kNames[result]), Value::string(r.pass_code.empty() ? "--------" : r.pass_code)};
            const Value record = vm().attribute(vm().lookup("game"), "license_record");
            const Value label[1] = {Value::string(race)};
            const Value u = record.p ? vm().call(vm().attribute(record, "getUnit"), label) : Value{};
            if (u.p) vm().call(vm().attribute(u, "insertEntry"), args);
        }
        break;
    }
    case RaceResult::Kind::Course:
        // A course visit's sequence puts its day when it ends (0x1179F8, 0x1184DC, 0x11B0D8, 0x115E90), not by the run.
        sequence_day = s.race_session.course_kind && s.race_session.course_kind == r.course_kind;
        day.type = 8, day.b3 = u8(r.course_kind), day.b1 = u8(r.finished ? 0 : 15), day.b2 = 14, day.word = r.finished ? r.time_ms : kNoTime;
        day.code = d.code(kCourseTable, r.course);
        break;
    }
    // The course rankings (Gran Turismo 4's; Prologue keeps its own). A driven run (mode 0; a B-spec run's sequence inserts
    // nothing) whose best lap beats the sequence's best: the time trial's (0x112620 -> 0x113320) and the free run's (0x116E20
    // -> 0x117898, inside its "the run made a best-lap recording", race information +0x98: ❓ here a lap timed) go into the
    // course's ranking (its unit made when it has none, 0x433C10), and the best is the menus' BestTime. A machine test the car
    // finished (+0x5B6) inserts its best lap every run (0x115A90 -> 0x1161A0): the 400 m test into the machine record's unit
    // 0 (Las Vegas's, mt400_lasvegas, 3), the 1000 m into 1 (0x116268, 0x116440); the top speed test into 2 by its top speed
    // (0x1165B8, 0x433348, below). ❓ The race's kind
    // (+0xD68: 0x10, 0x11, 0x12) taken as the RACE row's +0x10 from the 400 m test's (machine_kind). The pass code: ranking_pass_code.
    // The machine test's kind (0x10 the 400 m, 0x11 the 1000 m, 0x12 the top speed): the RACE row's +0x10, which counts in each
    // release's own numbers (the US disc's 0x16 .. 0x18, Europe's 0x18 .., Japan's 0x22 ..), from the 400 m test's row's.
    const auto machine_kind = [&]() -> int {
        const ByteSpan first = d.row("RACE", "mt400_testcourse");
        if (row.size() <= 0x10 || first.size() <= 0x10) return -1;
        const int k = int(row[0x10]) - int(first[0x10]);
        return k >= 0 && k <= 2 ? 0x10 + k : -1;
    };
    if (r.kind == RaceResult::Kind::Course && d.db && !d.db->prologue() && !r.watched && r.best_lap_ms > 0) {
        std::string car;
        for (const RaceResult::Finisher& f : r.order)
            if (f.entry == 0) car = f.car;
        const s32 have = work.get("BestTime"); // (the sequence's best: none before a run, 0x112E78 / 0x117718)
        if ((r.course_kind == 7 || r.course_kind == 1) && (have <= 0 || r.best_lap_ms < u32(have))) {
            if (const int u = course_record_unit(d, s, r.course, true); u >= 0)
                ranking_insert(d, s.course_record, size_t(u) * kCourseUnit, false, r.best_lap_ms, car, ranking_pass_code(d, r, r.course_kind == 7 ? 0 : 1, r.best_lap_ms));
            work.set("BestTime", s32(r.best_lap_ms));
        } else if (r.course_kind == 6 && r.finished) {
            const int kind = machine_kind();
            const int u = kind == 0x10 ? (race == "mt400_lasvegas" ? 3 : 0) : kind == 0x11 ? 1 : -1;
            if (u >= 0) ranking_insert(d, s.machine_record, size_t(u) * kCourseUnit, false, r.best_lap_ms, car, ranking_pass_code(d, r, kind == 0x10 ? 3 : 4, r.best_lap_ms));
        }
    }
    // The top speed test (kind 0x12): its top speed (car +0x6CC, the float itself) into the machine record's unit 2 by speed
    // (0x1165B8: 0x433C78 with 2, 0x433348).
    if (r.kind == RaceResult::Kind::Course && r.course_kind == 6 && r.finished && !r.watched && r.max_speed > 0 && d.db && !d.db->prologue() &&
        machine_kind() == 0x12) {
        std::string car;
        for (const RaceResult::Finisher& f : r.order)
            if (f.entry == 0) car = f.car;
        u32 bits;
        std::memcpy(&bits, &r.max_speed, 4);
        // (its pass code: the kind 5, the top speed x 1000 truncated as the time, 0x1165B8)
        ranking_insert(d, s.machine_record, 2 * kCourseUnit, true, bits, car, ranking_pass_code(d, r, 5, u32(s32(r.max_speed * 1000.0f))));
    }
    // Arcade's sequences put no day (0x111498 and 0x112620 reach none of the routines that do). A single race the player
    // drove and finished keeps its A-spec points when they are the course's best (0x111E98: the course of the race's row,
    // its record made when it has none, 0x433C10; 0x4336D0: at most 255), shown on the course page.
    if (r.kind == RaceResult::Kind::Course && r.course_kind == 7) {
        if (s.race_session.sequence == "single_race" && r.finished && !r.watched && r.score >= 0) {
            const Value label[1] = {Value::string(r.course)};
            const Value record = vm().attribute(vm().lookup("game"), "course_record");
            const Value course = record.p ? vm().call(vm().attribute(record, "getUnit"), label) : Value{};
            const Value score[1] = {Value::integer(r.score)};
            if (course.p) vm().call(vm().attribute(course, "updateBestScore"), score);
        }
        return prize;
    }
    // A license test's day is the sequence's, put when it ends (0x110800); a run outside a
    // sequence puts it at once. (Gran Turismo 4's: only a graded run's that beat the sequence's best, above.)
    if (r.kind == RaceResult::Kind::License && s.race_session.license_open) {
        if (day.type == 4) s.race_session.license_day = day;
    } else if (!sequence_day && (r.kind != RaceResult::Kind::License || day.type == 4))
        s.put_day(day);
    return prize;
}

} // namespace gt4r::menu
