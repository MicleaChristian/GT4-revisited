#include "gt4r/formats/db/mod_events.h"

#include "gt4r/formats/db/mod_cars.h"

#include "base/file.h"
#include "formats/png_reader.h"
#include "formats/png_writer.h"
#include "game/data/mod_events.h"
#include "vfs/mod_archive.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <set>

namespace gt4r::db {

namespace {

constexpr u32 kCourseTable = 0x22, kEnemyTable = 0x26;
constexpr size_t kMaxGrid = 6;       // the save keeps six drivers for a championship (docs/formats/save.md)
constexpr size_t kMaxSeriesStem = 26; // `suspended_racecode` is 0x20 bytes (`<stem>_CCRR\0` <= 32)

void put16(Bytes& b, size_t o, u32 v) {
    if (o + 2 <= b.size()) b[o] = u8(v), b[o + 1] = u8(v >> 8);
}
void put32(Bytes& b, size_t o, u32 v) {
    if (o + 4 <= b.size())
        for (size_t i = 0; i < 4; ++i) b[o + i] = u8(v >> (8 * i));
}
u32 get32(ByteSpan b, size_t o) { return o + 4 <= b.size() ? u32(b[o] | b[o + 1] << 8 | b[o + 2] << 16 | u32(b[o + 3]) << 24) : 0; }

// The file's entry rules (GT3 Revisited's numbering) in the RACE row's (getNeedDrivetrain: 1 FR, 2 FF, 3 4WD, 4 MR, 5 RR;
// getNeedLicense: 1 B, 2 A, 3 IB, 4 IA, 5 S).
int gt4_drivetrain(int file) {
    static constexpr int kGt4[6] = {0, 2, 1, 3, 4, 5}; // the file's any, FF, FR, 4WD, MR, RR
    return file >= 0 && file < 6 ? kGt4[file] : 0;
}
int gt4_license(int file) { return std::clamp(file, 0, 5); } // the file's R (6): the S license, the highest there is

// A tune's parts (the tune shops' items of GT3 Revisited's files, "sus_semi_racing", "nat_2", "tir_soft") as parts types and
// categories of this game (a part's code is its type << 32 | its row; a type's categories count from 1 in the tune shop's
// order, the tires' from 0: Comfort N1 .. N3, Sports S1 .. S3, Racing R1 .. R5, dirt, snow). Its tires are front and rear.
struct TunePart {
    const char* item;
    int type, category;
};
constexpr TunePart kTuneParts[] = {
    {"bkt_racing", 1, 1}, {"bbl_on", 2, 1}, {"sus_sports", 3, 1}, {"sus_semi_racing", 3, 2}, {"sus_racing", 3, 3},
    {"sms_on", 4, 1}, {"tcs_on", 5, 1}, {"wtr_1", 8, 1}, {"wtr_2", 8, 2}, {"wtr_3", 8, 3}, {"tms_close", 11, 1},
    {"tms_super_close", 11, 2}, {"tms_variable", 11, 3}, {"nat_1", 13, 1}, {"nat_2", 13, 2}, {"nat_3", 13, 3},
    {"tbk_1", 14, 1}, {"tbk_2", 14, 2}, {"tbk_3", 14, 3}, {"tbk_4", 14, 4}, {"ptp_on", 15, 1}, {"egb_on", 16, 1},
    {"dsp_on", 17, 1}, {"cpu_on", 18, 1}, {"icl_sports", 19, 1}, {"icl_racing_big", 19, 2}, {"muf_sports", 20, 1},
    {"muf_semi_racing", 20, 2}, {"muf_racing", 20, 3}, {"clt_high", 21, 1}, {"clt_twin", 21, 2}, {"clt_triple", 21, 3},
    {"fly_light", 22, 1}, {"fly_cr_mo", 22, 2}, {"fly_light_cr_mo", 22, 3}, {"prp_on", 23, 1}, {"lsd_1", 24, 1},
    {"lsd_15", 24, 2}, {"lsd_2", 24, 3}, {"lsd_variable", 24, 4},
    // Tires: GT3 Revisited's names, then this game's grades.
    {"tir_sports", 25, 4}, {"tir_super_hard", 25, 6}, {"tir_hard", 25, 7}, {"tir_medium_hard", 25, 7}, {"tir_medium", 25, 8},
    {"tir_medium_soft", 25, 8}, {"tir_soft", 25, 9}, {"tir_super_soft", 25, 10}, {"tir_dirt", 25, 11}, {"tir_n1", 25, 0},
    {"tir_n2", 25, 1}, {"tir_n3", 25, 2}, {"tir_s1", 25, 3}, {"tir_s2", 25, 4}, {"tir_s3", 25, 5}, {"tir_r1", 25, 6},
    {"tir_r2", 25, 7}, {"tir_r3", 25, 8}, {"tir_r4", 25, 9}, {"tir_r5", 25, 10}, {"tir_snow", 25, 12},
};
const TunePart* tune_part(const std::string& item) {
    for (const TunePart& k : kTuneParts)
        if (item == k.item) return &k;
    return nullptr;
}
// The part of `type` and `category` a car's CARS file lists (u64 count, then {u64 code = type << 32 | row, u8 category} each).
std::optional<u32> fitting_part(const std::optional<Bytes>& fits, int type, int category) {
    if (!fits || fits->size() < 8) return std::nullopt;
    const u32 n = get32(*fits, 0);
    for (size_t i = 0; i < n && 8 + (i + 1) * 16 <= fits->size(); ++i) {
        const size_t o = 8 + i * 16;
        if (int(get32(*fits, o + 4)) == type && (*fits)[o + 8] == category) return get32(*fits, o);
    }
    return std::nullopt;
}
constexpr u32 kDefaultPartsTable = 0x24;
constexpr size_t kMaxPool = 32;

// The first race of the hall's first series: the base of an event that names none (or one this disc lacks).
const char* hall_base(ModEventHall h) {
    return h == ModEventHall::Professional ? "pr_clubman_0001" : h == ModEventHall::Extreme ? "ex_gtallstar_1001" : "am_sunday_0001";
}

std::string slug(std::string s) {
    for (char& c : s) c = std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '_';
    return s;
}

const char* league_prefix(const std::string& league) {
    const ModEventHall h = mod_event_hall(league);
    return h == ModEventHall::Professional ? "pr" : h == ModEventHall::Extreme ? "ex" : "am";
}

const char* league_standin_flyer(const std::string& league) {
    const ModEventHall h = mod_event_hall(league);
    return h == ModEventHall::Professional ? "piece/event_flyer/pr_clubman.img"
           : h == ModEventHall::Extreme    ? "piece/event_flyer/ex_gtallstar.img"
                                           : "piece/event_flyer/am_sunday.img";
}

std::string resolve_mod_asset(const std::string& ini_file, const std::string& rel) {
    if (rel.empty()) return {};
    if (rel[0] == '/' || (rel.size() > 1 && rel[1] == ':')) return rel;
    return mod_folder_of(ini_file, "events") + rel;
}

std::string series_stem(const std::string& league, const std::string& mod, const std::string& id) {
    // Prefix with the league's two-letter code ("am", "pr", "ex") so EventCourseRoot enables FG1 (flyer + title + info).
    std::string s = std::string(league_prefix(league)) + "_x_" + slug(mod) + "_" + slug(id);
    if (s.size() > kMaxSeriesStem) {
        char tail[16];
        std::snprintf(tail, sizeof tail, "_%07x", mod_row_id(s, "SERIES", 0) & 0x0FFFFFFFu);
        s = s.substr(0, kMaxSeriesStem - 8) + tail;
    }
    // Avoid trailing "_e", "_n", "_h" which getEventNameByRaceCodeForTitle strips.
    if (s.size() >= 2 && s[s.size() - 2] == '_' && (s.back() == 'e' || s.back() == 'n' || s.back() == 'h')) s.back() = 'x';
    return s;
}

} // namespace

ModEventHall mod_event_hall(const std::string& league) {
    std::string l = league;
    for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (l.find("extreme") != std::string::npos) return ModEventHall::Extreme;
    if (l.find("pro") != std::string::npos) return ModEventHall::Professional; // "professional", or a GT3 file's "r/pro/pro"
    return ModEventHall::Beginner;
}

ModEvents ModEvents::build(SpecDb& db, std::string_view list) {
    ModEvents out;
    const Labels* races = db.labels("RACE");
    const Labels* courses = db.labels("COURSE");
    const Labels* cars = db.labels("GENERIC_CAR");
    const Labels* enemy_labels = db.labels("ENEMY_CARS");
    const Table* race_table = db.table("RACE");
    const Table* allow_table = db.table("ALLOW_ENTRY");
    const Table* enemies = db.table("ENEMY_CARS");
    const Table* car_table = db.table("GENERIC_CAR");
    const Table* parts_table = db.table("DEFAULT_PARTS");
    if (!races || !courses || !race_table) return out;
    std::set<u32> taken, allow_taken, enemy_taken, parts_taken;
    auto free_id = [](u32 id, std::set<u32>& used, const Table* t) {
        while (used.count(id) || (t && !t->row(id).empty())) id = 0x40000000u | ((id + 1) & 0x3FFFFFFFu);
        used.insert(id);
        return id;
    };

    // The rows the races' driving copies: the Arcade races of each difficulty (a car's ARCADEINFO_NORMAL entries 0 .. 2, Easy,
    // Normal, Hard), and the tire wear of the first race that has it.
    std::array<ByteSpan, 3> skill_rows{};
    if (const Table* arcade = db.table("ARCADEINFO_NORMAL"))
        for (size_t i = 0; i < arcade->size() && skill_rows[0].empty(); ++i) {
            const ByteSpan a = arcade->row_at(i);
            for (size_t e = 0; e < 3; ++e) skill_rows[e] = race_table->row(get32(a, 8 * e));
            if (std::any_of(skill_rows.begin(), skill_rows.end(), [](ByteSpan r) { return r.size() < 0x63; })) skill_rows = {};
        }
    u8 wear_on = 0;
    for (size_t i = 0; i < race_table->size() && !wear_on; ++i)
        if (race_table->row_at(i).size() > 0x4F) wear_on = race_table->row_at(i)[0x4F];

    // The opponents' ENEMY_CARS rows: a car as sold (one a car, shared by the events), a tune (its own parts set).
    std::map<u32, u32> as_sold; // GENERIC_CAR row -> ENEMY_CARS row
    auto car_set = [&](u32 car) -> std::optional<u32> {
        const ByteSpan r = car_table ? car_table->row(car) : ByteSpan();
        if (r.size() < 8 || get32(r, 4) != kDefaultPartsTable) return std::nullopt;
        return get32(r, 0);
    };
    auto add_enemy = [&](const std::string& label, u32 car, u32 set) {
        Bytes row(enemies ? enemies->row_size() : 24, 0xFF);
        put32(row, 0, car), put32(row, 4, 0), put32(row, 8, set), put32(row, 12, kDefaultPartsTable);
        const u32 id = free_id(mod_row_id(label, "ENEMY_CARS", 0), enemy_taken, enemies);
        out.enemy_rows_.emplace_back(id, std::move(row));
        out.enemy_labels_.emplace_back(label, id);
        return id;
    };
    auto sold = [&](u32 car, const std::string& label) -> std::optional<u32> {
        if (const auto it = as_sold.find(car); it != as_sold.end()) return it->second;
        const std::optional<u32> set = car_set(car);
        if (!set) return std::nullopt;
        return as_sold[car] = add_enemy("x_" + label, car, *set);
    };

    for (size_t at = 0; at < list.size();) {
        size_t end = list.find('\n', at);
        if (end == std::string_view::npos) end = list.size();
        const std::string_view line = list.substr(at, end - at);
        at = end + 1;
        const size_t tab = line.find('\t');
        if (tab == std::string_view::npos) continue;
        const std::string mod(line.substr(0, tab)), file(line.substr(tab + 1));
        if (!mod_file_in(file, "events")) continue;
        ModEventStatus st;
        st.mod = mod, st.file = file;
        const size_t slash = mod_file_name_at(file), dot = file.rfind(".ini");
        const std::string id = file.substr(slash, dot == std::string::npos || dot < slash ? std::string::npos : dot - slash);
        auto fail = [&](const std::string& why) {
            st.error = why;
            out.statuses_.push_back(st);
        };
        const std::optional<Bytes> text = gt3r::read_host_file(file);
        if (!text) {
            fail("the file is not read");
            continue;
        }
        std::string error;
        const std::optional<gt3r::data::ModEventDef> def =
            gt3r::data::parse_mod_event(std::string_view(reinterpret_cast<const char*>(text->data()), text->size()), id, &error, &st.warnings);
        if (!def) {
            fail(error);
            continue;
        }
        st.series = series_stem(def->league, mod, id);
        if (def->license > 5) st.warnings.push_back("this game has no R license: the event asks for the S license");
        // The base race: the file's, else the hall's first race.
        std::optional<u32> base = races->id(def->base);
        if (!base) {
            if (!def->base.empty()) st.warnings.push_back("this disc has no race " + def->base + ": the hall's first race is the base");
            base = races->id(hall_base(mod_event_hall(def->league)));
        }
        if (!base) base = races->id("am_sunday_0001");
        const ByteSpan base_row = base ? race_table->row(*base) : ByteSpan();
        if (base_row.size() < 0x6B) {
            fail("this disc has no base race to copy");
            continue;
        }
        if (def->races.empty()) {
            fail("the event has no race");
            continue;
        }
        const size_t entries_before[4] = {out.enemy_rows_.size(), out.enemy_labels_.size(), out.parts_rows_.size(), out.parts_labels_.size()};
        const std::map<u32, u32> sold_before = as_sold;

        // The tunes: each a parts set of its car's own, the named parts in place of the car's.
        std::map<std::string, u32> tunes; // name -> ENEMY_CARS row
        for (const gt3r::data::ModEventTune& t : def->tunes) {
            const std::optional<u32> car = cars ? cars->id(t.car) : std::nullopt;
            const std::optional<u32> set = car ? car_set(*car) : std::nullopt;
            const ByteSpan set_row = set && parts_table ? parts_table->row(*set) : ByteSpan();
            if (set_row.size() < 26 * 8) {
                st.warnings.push_back("tune:" + t.name + ": no car " + t.car);
                continue;
            }
            Bytes row(set_row.begin(), set_row.end());
            const std::optional<Bytes> fits = db.car_file(*car);
            auto fitting = [&](int type, int category) { return fitting_part(fits, type, category); };
            for (const std::string& item : t.parts) {
                const TunePart* p = tune_part(item);
                if (!p) {
                    st.warnings.push_back("tune:" + t.name + ": this game has no part " + item);
                    continue;
                }
                for (int type = p->type; type <= (p->type == 25 ? 26 : p->type); ++type) {
                    const std::optional<u32> part = fitting(type, p->category);
                    if (!part) {
                        st.warnings.push_back("tune:" + t.name + ": " + item + " does not fit " + t.car);
                        break;
                    }
                    put32(row, 8 * size_t(type - 1), *part), put32(row, 8 * size_t(type - 1) + 4, u32(type));
                }
            }
            const std::string label = st.series + "_" + slug(t.name);
            const u32 set_id = free_id(mod_row_id(label, "DEFAULT_PARTS", 0), parts_taken, parts_table);
            out.parts_rows_.emplace_back(set_id, std::move(row));
            out.parts_labels_.emplace_back("df_pt_" + label, set_id);
            tunes[t.name] = add_enemy(label, *car, set_id);
        }

        // A lineup's pool: u32 count, u32 0, then {ENEMY_CARS row, table 38, paint + 1, -1} each; none of its cars: empty.
        auto pool_of = [&](const std::vector<gt3r::data::ModEventCar>& lineup) {
            std::vector<std::pair<u32, u32>> entries; // ENEMY_CARS row, paint + 1
            for (const gt3r::data::ModEventCar& c : lineup) {
                if (entries.size() >= kMaxPool) break;
                std::optional<u32> enemy;
                if (c.label.rfind("tune:", 0) == 0) {
                    if (const auto it = tunes.find(c.label.substr(5)); it != tunes.end()) enemy = it->second;
                } else if (enemy_labels && enemy_labels->id(c.label)) {
                    enemy = enemy_labels->id(c.label);
                } else if (const std::optional<u32> car = cars ? cars->id(c.label) : std::nullopt) {
                    enemy = sold(*car, c.label);
                }
                if (!enemy) {
                    st.warnings.push_back("opponent not found: " + c.label);
                    continue;
                }
                entries.emplace_back(*enemy, c.color == 0xFFFFFFFFu ? 0xFFFFFFFFu : c.color + 1);
            }
            Bytes pool;
            if (entries.empty()) return pool;
            pool.assign(8 + 16 * entries.size(), 0);
            put32(pool, 0, u32(entries.size()));
            for (size_t i = 0; i < entries.size(); ++i) {
                put32(pool, 8 + 16 * i, entries[i].first), put32(pool, 12 + 16 * i, kEnemyTable);
                put32(pool, 16 + 16 * i, entries[i].second), put32(pool, 20 + 16 * i, 0xFFFFFFFFu);
            }
            return pool;
        };
        Bytes base_pool;
        if (const std::optional<Bytes> f = db.race_file(*base)) base_pool = *f;
        const Bytes field_pool = pool_of(def->field);
        if (field_pool.empty() && !def->field.empty()) st.warnings.push_back("none of its [field] cars is found: the base race's opponents race");

        ModEventSeries s;
        s.series = st.series, s.mod = mod, s.title = def->title.empty() ? id : def->title, s.description = def->description;
        s.league = def->league, s.championship = def->championship;
        s.picture = resolve_mod_asset(file, def->picture);
        s.icon = resolve_mod_asset(file, def->icon);
        s.flyer_disc = league_standin_flyer(def->league);
        if (s.championship) s.points = def->points;
        else if (!def->points.empty()) st.warnings.push_back("points: only a championship scores points");
        for (const gt3r::data::ModEventPrize& p : def->prize_cars) {
            if (!cars || !cars->id(p.car)) st.warnings.push_back("prize car not found: " + p.car);
            else s.prize_cars.emplace_back(p.car, p.paint);
        }
        if (s.prize_cars.size() > 1) {
            st.warnings.push_back("this game gives one prize car for an event: " + s.prize_cars.front().first);
            s.prize_cars.resize(1);
        }
        // Optional [entry] allowed = car1, car2, ... -> ALLOW_ENTRY row.
        u32 allow_id = 0xFFFFFFFFu;
        if (!def->allowed.empty() && allow_table && cars) {
            Bytes arow(allow_table->row_size(), 0xFF);
            size_t n = 0;
            for (const std::string& label : def->allowed) {
                if ((n + 1) * 8 > arow.size()) break;
                const std::optional<u32> cid = cars->id(label);
                if (!cid) {
                    st.warnings.push_back("allowed car not found: " + label);
                    continue;
                }
                put32(arow, n * 8, *cid);
                put32(arow, n * 8 + 4, 0);
                ++n;
            }
            if (n > 0) {
                allow_id = free_id(mod_row_id(st.series, "ALLOW_ENTRY", 0), allow_taken, allow_table);
                out.allow_rows_.emplace_back(allow_id, std::move(arow));
            }
        }
        auto make_row = [&](const gt3r::data::ModEventRace& r, std::string* why) -> std::optional<Bytes> {
            const std::optional<u32> course = courses->id(r.course);
            if (!course) {
                *why = "this disc has no course " + r.course;
                return std::nullopt;
            }
            Bytes row(base_row.begin(), base_row.end());
            put32(row, 0x00, *course), put32(row, 0x04, kCourseTable);
            put32(row, 0x08, allow_id), put32(row, 0x0C, allow_id == 0xFFFFFFFFu ? 0xFFFFFFFFu : 0);
            for (size_t k = 0; k < 6; ++k) put16(row, 0x20 + 2 * k, std::min<u32>(def->prizes[k] / 100, 0xFFFF));
            put16(row, 0x2C, s.championship ? std::min<u32>(def->bonus / 100, 0x7FFF) : 0);
            row[0x3E] = u8(std::min<size_t>(kMaxGrid, r.cars > 0 ? size_t(r.cars) + 1 : kMaxGrid));
            row[0x43] = u8(std::clamp(r.laps, 1, 99));
            row[0x45] = u8(gt4_license(def->license));
            row[0x46] = u8(gt4_drivetrain(def->drivetrain));
            row[0x48] = u8(std::clamp(def->aspiration, 0, 2));
            row[0x49] = def->car_class == 3 ? 1 : def->car_class == 1 ? 2 : 0;
            // The drivers' pace (+0x57 .. +0x62: the arcs' speed, braking and throttle percents): the Arcade race's of the
            // difficulty (Professional: Hard's, the highest).
            if (r.skill >= 0 && !skill_rows[0].empty()) {
                const ByteSpan from = skill_rows[size_t(std::min(r.skill, 2))];
                std::copy(from.begin() + 0x57, from.begin() + 0x63, row.begin() + 0x57);
            }
            if (r.wear >= 0) row[0x4F] = r.wear ? wear_on : 0;
            if (r.catch_up == 0) std::fill(row.begin() + 0x65, row.begin() + 0x6B, u8(0));
            return row;
        };
        // What a race asks that the files' fields have no word for here.
        for (size_t k = 0; k < def->races.size(); ++k) {
            const gt3r::data::ModEventRace& r = def->races[k];
            const std::string at = "race " + std::to_string(k + 1) + ": ";
            if (r.cars > int(kMaxGrid) - 1) st.warnings.push_back(at + "a race has at most " + std::to_string(kMaxGrid - 1) + " opponents");
            if (r.skill == 3) st.warnings.push_back(at + "skill 3: this game's hardest drivers are Arcade's Hard");
            if (r.catch_up == 1) st.warnings.push_back(at + "catch_up: no race of this game has catch-up; none");
            if (r.wear == 1 && !wear_on) st.warnings.push_back(at + "tire_wear: this disc has no race with wear");
            if (s.championship && !r.opponents.empty()) st.warnings.push_back(at + "a championship's races all race the [field]");
        }
        std::string why;
        const size_t rows_before = out.rows_.size(), labels_before = out.labels_.size();
        bool ok = true;
        std::vector<Bytes> built;
        std::vector<Bytes> pools;
        for (const gt3r::data::ModEventRace& r : def->races) {
            std::optional<Bytes> row = make_row(r, &why);
            if (!row) {
                ok = false;
                break;
            }
            built.push_back(std::move(*row));
            Bytes own = s.championship || r.opponents.empty() ? Bytes() : pool_of(r.opponents);
            pools.push_back(!own.empty() ? std::move(own) : !field_pool.empty() ? field_pool : base_pool);
        }
        if (!ok) {
            out.rows_.resize(rows_before), out.labels_.resize(labels_before);
            out.enemy_rows_.resize(entries_before[0]), out.enemy_labels_.resize(entries_before[1]);
            out.parts_rows_.resize(entries_before[2]), out.parts_labels_.resize(entries_before[3]);
            as_sold = sold_before;
            fail(why);
            continue;
        }
        auto add = [&](const std::string& code, const Bytes& row, const Bytes& pool, const gt3r::data::ModEventRace& r) {
            const u32 race_id = free_id(mod_row_id(code, "RACE", 0), taken, race_table);
            out.rows_.emplace_back(race_id, row);
            out.labels_.emplace_back(code, race_id);
            if (!pool.empty()) out.pools_[race_id] = pool;
            out.rules_[code] = ModRaceRules{std::clamp(r.start, -1, 1), r.grid ? 1 : 0, r.place == 1 ? 1 : 0};
        };
        char code[96];
        const size_t count = std::min<size_t>(built.size(), 99);
        const size_t prefix = s.championship ? count : 0;
        if (s.championship) {
            std::snprintf(code, sizeof code, "%s_%02zu00", s.series.c_str(), count);
            add(code, built.front(), pools.front(), def->races.front());
            s.item = code;
        }
        for (size_t k = 0; k < count; ++k) {
            std::snprintf(code, sizeof code, "%s_%02zu%02zu", s.series.c_str(), prefix, k + 1);
            add(code, built[k], pools[k], def->races[k]);
            s.races.push_back(code);
        }
        if (!s.championship) {
            std::snprintf(code, sizeof code, "%s_0000", s.series.c_str());
            s.item = count > 1 ? std::string(code) : s.races.front();
        }
        out.series_.push_back(std::move(s));
        out.statuses_.push_back(std::move(st));
    }
    auto by_id = [](const auto& a, const auto& b) { return a.first < b.first; };
    for (auto* rows : {&out.rows_, &out.allow_rows_, &out.enemy_rows_, &out.parts_rows_}) std::sort(rows->begin(), rows->end(), by_id);
    return out;
}

void ModEvents::extend(const std::string& table, Table& t) const {
    const auto* src = table == "RACE"            ? &rows_
                      : table == "ALLOW_ENTRY"   ? &allow_rows_
                      : table == "ENEMY_CARS"    ? &enemy_rows_
                      : table == "DEFAULT_PARTS" ? &parts_rows_
                                                 : nullptr;
    if (!src || src->empty()) return;
    std::vector<std::pair<u32, Bytes>> add;
    for (const auto& [id, row] : *src)
        if (row.size() == t.row_size() && t.row(id).empty()) add.emplace_back(id, row);
    if (!add.empty()) t.add_rows(std::move(add));
}

void ModEvents::extend(const std::string& table, Labels& l) const {
    const auto* src = table == "RACE" ? &labels_ : table == "ENEMY_CARS" ? &enemy_labels_ : table == "DEFAULT_PARTS" ? &parts_labels_ : nullptr;
    if (!src) return;
    for (const auto& [label, id] : *src)
        if (!l.id(label) && !l.label(id)) l.entries.emplace_back(label, id);
}

std::optional<Bytes> ModEvents::race_file(u32 race_row) const {
    const auto it = pools_.find(race_row);
    if (it == pools_.end()) return std::nullopt;
    return it->second;
}

const ModEventSeries* ModEvents::series_of(const std::string& code) const {
    for (const ModEventSeries& s : series_)
        if (code == s.item || std::find(s.races.begin(), s.races.end(), code) != s.races.end() ||
            (code.size() == s.series.size() + 5 && code.compare(0, s.series.size(), s.series) == 0 && code[s.series.size()] == '_'))
            return &s;
    return nullptr;
}

const ModRaceRules* ModEvents::rules(const std::string& race) const {
    const auto it = rules_.find(race);
    return it == rules_.end() ? nullptr : &it->second;
}

std::optional<ModPicture> ModEvents::picture(std::string_view path) const {
    while (!path.empty() && path.front() == '/') path.remove_prefix(1);
    for (const ModEventSeries& s : series_) {
        if (path == "piece/event_flyer/" + s.series + ".img") return ModPicture{s.flyer_disc, s.picture};
        if (!s.icon.empty() && path == "image/gtmode/event/ticket/" + s.series + ".png") return ModPicture{"", s.icon};
    }
    return std::nullopt;
}

const char* mod_event_league(ModEventHall h) {
    return h == ModEventHall::Professional ? "professional" : h == ModEventHall::Extreme ? "extreme" : "r/beginner/beginner";
}

std::string mod_event_id(const std::string& title) {
    std::string id;
    for (char c : title) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x80 && std::isalnum(u)) id += char(std::tolower(u));
        else if (!id.empty() && id.back() != '_') id += '_';
    }
    while (!id.empty() && id.back() == '_') id.pop_back();
    if (id.size() > 32) id.resize(32);
    while (!id.empty() && id.back() == '_') id.pop_back();
    return id.empty() ? "event" : id;
}

const std::vector<ModTuneCategory>& mod_tune_categories() {
    static const std::vector<ModTuneCategory> cats = [] {
        // The shops' categories (a part type each; the tires' front and rear as one), in the order the reader's table has them.
        static const std::pair<int, const char*> kNames[] = {
            {1, "Brakes"}, {2, "Brake controller"}, {3, "Suspension"}, {4, "ASM"}, {5, "Traction control"},
            {8, "Weight reduction"}, {11, "Transmission"}, {13, "NA tuning"}, {14, "Turbo kit"}, {15, "Port polishing"},
            {16, "Engine balancing"}, {17, "Displacement"}, {18, "Computer"}, {19, "Intercooler"}, {20, "Muffler"},
            {21, "Clutch"}, {22, "Flywheel"}, {23, "Propeller shaft"}, {24, "Limited slip"}, {25, "Tires"}};
        static const char* const kTires[] = {"Comfort N1", "Comfort N2", "Comfort N3", "Sports S1", "Sports S2", "Sports S3",
                                             "Racing R1", "Racing R2", "Racing R3", "Racing R4", "Racing R5", "Dirt", "Snow"};
        static const std::pair<const char*, const char*> kStages[] = {
            {"on", "Fitted"}, {"racing", "Racing"}, {"sports", "Sports"}, {"semi_racing", "Semi-racing"}, {"close", "Close"},
            {"super_close", "Super close"}, {"variable", "Full custom"}, {"racing_big", "Racing"}, {"high", "Single"},
            {"twin", "Twin"}, {"triple", "Triple"}, {"light", "Lightweight"}, {"cr_mo", "Cr-Mo"}, {"light_cr_mo", "Lightweight Cr-Mo"},
            {"1", "1-way"}, {"15", "1.5-way"}, {"2", "2-way"}};
        std::vector<ModTuneCategory> out;
        for (const auto& [type, name] : kNames) {
            ModTuneCategory c{name, {}};
            for (const TunePart& p : kTuneParts) {
                if (p.type != type) continue;
                const std::string item = p.item, rest = item.substr(item.find('_') + 1);
                std::string stage;
                if (type == 25) {
                    if (rest.size() != 2 && rest != "snow" && rest != "dirt") continue; // (GT3 Revisited's grade names: read, not offered)
                    stage = kTires[p.category];
                } else if (type == 8 || type == 13 || type == 14) {
                    stage = "Stage " + rest;
                } else {
                    for (const auto& [k, v] : kStages)
                        if (rest == k) stage = v;
                    if (type == 24 && rest != "variable") stage = rest == "15" ? "1.5-way" : rest + "-way";
                }
                c.items.emplace_back(item, stage.empty() ? rest : stage);
            }
            if (type == 25) // (the grades in order: Comfort N1 .. Racing R5, dirt, snow)
                std::stable_sort(c.items.begin(), c.items.end(), [](const auto& a, const auto& b) {
                    const auto at = [](const std::string& s) { return size_t(std::find(std::begin(kTires), std::end(kTires), s) - std::begin(kTires)); };
                    return at(a.second) < at(b.second);
                });
            out.push_back(std::move(c));
        }
        return out;
    }();
    return cats;
}

bool mod_tune_item_fits(SpecDb& db, const std::string& car, const std::string& item) {
    const TunePart* p = tune_part(item);
    const Labels* cars = db.labels("GENERIC_CAR");
    const std::optional<u32> id = cars ? cars->id(car) : std::nullopt;
    if (!p || !id) return false;
    const std::optional<Bytes> fits = db.car_file(*id);
    for (int type = p->type; type <= (p->type == 25 ? 26 : p->type); ++type)
        if (!fitting_part(fits, type, p->category)) return false;
    return true;
}

std::optional<Bytes> mod_event_picture(ByteSpan png, int w, int h, std::string* error) {
    gt3r::PngImage src;
    try {
        src = gt3r::decode_png(png, 8192);
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return std::nullopt;
    }
    if (src.width < 16 || src.height < 16) {
        if (error) *error = "too small";
        return std::nullopt;
    }
    std::vector<u32> out(size_t(w) * size_t(h));
    const double sa = double(src.width) / double(src.height), da = double(w) / double(h);
    double cw = src.width, ch = src.height;
    if (sa > da) cw = ch * da;
    else ch = cw / da;
    const double x0 = (src.width - cw) * 0.5, y0 = (src.height - ch) * 0.5, sx = cw / w, sy = ch / h;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) { // (box filtered)
            const int ax = int(x0 + x * sx), bx = std::max(ax + 1, int(x0 + (x + 1) * sx));
            const int ay = int(y0 + y * sy), by = std::max(ay + 1, int(y0 + (y + 1) * sy));
            u32 sum[4] = {0, 0, 0, 0}, n = 0;
            for (int yy = ay; yy < by && yy < int(src.height); ++yy)
                for (int xx = ax; xx < bx && xx < int(src.width); ++xx) {
                    const u32 px = src.rgba[size_t(yy) * src.width + size_t(xx)];
                    for (int c = 0; c < 4; ++c) sum[c] += (px >> (8 * c)) & 0xFF;
                    ++n;
                }
            u32 px = 0;
            for (int c = 0; c < 4; ++c) px |= (n ? sum[c] / n : 0) << (8 * c);
            out[size_t(y) * size_t(w) + size_t(x)] = px;
        }
    return gt3r::encode_png(u32(w), u32(h), out);
}

Bytes mod_event_zip(gt3r::data::ModEventDef def, const std::string& id, const std::optional<Bytes>& picture,
                    const std::optional<Bytes>& icon) {
    std::vector<std::pair<std::string, Bytes>> files;
    const auto text = [](const std::string& s) { return Bytes(s.begin(), s.end()); };
    def.id = id;
    def.picture = picture ? "pictures/" + id + ".png" : std::string();
    def.icon = icon ? "pictures/" + id + "_icon.png" : std::string();
    if (picture) files.emplace_back(id + "/" + def.picture, *picture);
    if (icon) files.emplace_back(id + "/" + def.icon, *icon);
    std::string mod = "[mod]\nname = " + (def.title.empty() ? id : def.title) + "\n";
    if (!def.description.empty()) mod += "description = " + def.description + "\n";
    files.emplace_back(id + "/mod.ini", text(mod));
    files.emplace_back(id + "/events/" + id + ".ini", text(gt3r::data::format_mod_event(def)));
    return gt3r::write_zip(files);
}

std::vector<gt3r::data::ModEventDef> read_mod_event_folder(const std::string& dir, std::vector<std::string>* failed) {
    std::vector<gt3r::data::ModEventDef> out;
    for (const gt3r::HostDirEntry& e : gt3r::host_dir_entries(dir + "/events")) {
        const std::string& name = e.name;
        if (e.dir || name.size() < 5) continue;
        std::string ext = name.substr(name.size() - 4);
        for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".ini") continue;
        const std::optional<Bytes> b = gt3r::read_host_file(dir + "/events/" + name);
        if (!b) continue;
        std::string error;
        std::optional<gt3r::data::ModEventDef> def = gt3r::data::parse_mod_event(
            std::string_view(reinterpret_cast<const char*>(b->data()), b->size()), name.substr(0, name.size() - 4), &error);
        if (def) out.push_back(std::move(*def));
        else if (failed) failed->push_back(name + ": " + error);
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.title < b.title; });
    return out;
}

} // namespace gt4r::db
