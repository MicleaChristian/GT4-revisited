#include "gt4r/formats/db/mod_events.h"

#include "gt4r/formats/db/mod_cars.h"

#include "base/file.h"
#include "game/data/mod_events.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace gt4r::db {

namespace {

constexpr u32 kCourseTable = 0x22, kEnemyTable = 0x26, kRaceTable = 0x23;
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

std::string slug(std::string s) {
    for (char& c : s) c = std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '_';
    return s;
}

const char* league_prefix(const std::string& league) {
    if (league.find("professional") != std::string::npos) return "pr";
    if (league.find("extreme") != std::string::npos) return "ex";
    return "am";
}

const char* league_standin_flyer(const std::string& league) {
    if (league.find("professional") != std::string::npos) return "piece/event_flyer/pr_clubman.img";
    if (league.find("extreme") != std::string::npos) return "piece/event_flyer/ex_gtallstar.img";
    return "piece/event_flyer/am_sunday.img";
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

ModEvents ModEvents::build(SpecDb& db, std::string_view list) {
    ModEvents out;
    const Labels* races = db.labels("RACE");
    const Labels* courses = db.labels("COURSE");
    const Labels* cars = db.labels("GENERIC_CAR");
    const Table* race_table = db.table("RACE");
    const Table* allow_table = db.table("ALLOW_ENTRY");
    const Table* enemies = db.table("ENEMY_CARS");
    if (!races || !courses || !race_table) return out;
    std::set<u32> taken, allow_taken;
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
        // The base race: the file's, else the Sunday Cup's first.
        std::optional<u32> base = races->id(def->base);
        if (!base) base = races->id("am_sunday_0001");
        const ByteSpan base_row = base ? race_table->row(*base) : ByteSpan();
        if (base_row.empty()) {
            fail("this disc has no base race to copy");
            continue;
        }
        if (def->races.empty()) {
            fail("the event has no race");
            continue;
        }
        // The pool: the [field] cars that have an ENEMY_CARS row, else the base race's.
        Bytes pool;
        {
            std::vector<std::pair<u32, u32>> entries; // ENEMY_CARS row, paint + 1
            std::set<u32> used;
            if (enemies && cars)
                for (const gt3r::data::ModEventCar& c : def->field) {
                    const std::optional<u32> car = cars->id(c.label);
                    if (!car) continue;
                    for (size_t i = 0; i < enemies->size(); ++i)
                        if (get32(enemies->row_at(i), 0) == *car && used.insert(enemies->ids()[i]).second) {
                            entries.emplace_back(enemies->ids()[i], c.color == 0xFFFFFFFFu ? 0xFFFFFFFFu : c.color + 1);
                            break;
                        }
                }
            if (entries.empty()) {
                if (const std::optional<Bytes> f = db.race_file(*base)) pool = *f;
                if (!pool.empty()) st.warnings.push_back("none of its [field] cars has an ENEMY_CARS row: the base race's opponents race");
            } else {
                pool.assign(8 + 16 * entries.size(), 0);
                put32(pool, 0, u32(entries.size()));
                for (size_t i = 0; i < entries.size(); ++i) {
                    put32(pool, 8 + 16 * i, entries[i].first), put32(pool, 12 + 16 * i, kEnemyTable);
                    put32(pool, 16 + 16 * i, entries[i].second), put32(pool, 20 + 16 * i, 0xFFFFFFFFu);
                }
            }
        }
        ModEventSeries s;
        s.series = st.series, s.mod = mod, s.title = def->title.empty() ? id : def->title, s.description = def->description;
        s.league = def->league, s.championship = def->championship;
        s.picture = resolve_mod_asset(file, def->picture);
        s.icon = resolve_mod_asset(file, def->icon);
        s.flyer_disc = league_standin_flyer(def->league);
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
                allow_id = mod_row_id(st.series, "ALLOW_ENTRY", 0);
                while (allow_taken.count(allow_id) || !allow_table->row(allow_id).empty())
                    allow_id = 0x40000000u | ((allow_id + 1) & 0x3FFFFFFFu);
                allow_taken.insert(allow_id);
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
            row[0x45] = u8(std::clamp(def->license, 0, 6));
            row[0x46] = u8(std::clamp(def->drivetrain, 0, 5));
            row[0x48] = u8(std::clamp(def->aspiration, 0, 2));
            row[0x49] = def->car_class == 3 ? 1 : def->car_class == 1 ? 2 : 0;
            return row;
        };
        auto add = [&](const std::string& code, const Bytes& row) -> bool {
            u32 id = mod_row_id(code, "RACE", 0);
            while (taken.count(id) || !race_table->row(id).empty()) id = 0x40000000u | ((id + 1) & 0x3FFFFFFFu);
            taken.insert(id);
            out.rows_.emplace_back(id, row);
            out.labels_.emplace_back(code, id);
            if (!pool.empty()) out.pools_[id] = pool;
            (void)kRaceTable;
            return true;
        };
        std::string why;
        const size_t rows_before = out.rows_.size(), labels_before = out.labels_.size();
        bool ok = true;
        std::vector<Bytes> built;
        for (const gt3r::data::ModEventRace& r : def->races) {
            std::optional<Bytes> row = make_row(r, &why);
            if (!row) {
                ok = false;
                break;
            }
            built.push_back(std::move(*row));
        }
        if (!ok) {
            out.rows_.resize(rows_before), out.labels_.resize(labels_before);
            fail(why);
            continue;
        }
        char code[96];
        const size_t count = std::min<size_t>(built.size(), 99);
        const size_t prefix = s.championship ? count : 0;
        if (s.championship) {
            std::snprintf(code, sizeof code, "%s_%02zu00", s.series.c_str(), count);
            add(code, built.front());
            s.item = code;
        }
        for (size_t k = 0; k < count; ++k) {
            std::snprintf(code, sizeof code, "%s_%02zu%02zu", s.series.c_str(), prefix, k + 1);
            add(code, built[k]);
            s.races.push_back(code);
        }
        if (!s.championship) {
            std::snprintf(code, sizeof code, "%s_0000", s.series.c_str());
            s.item = count > 1 ? std::string(code) : s.races.front();
        }
        st.warnings.push_back("loaded " + std::to_string(s.races.size()) + " race(s)");
        out.series_.push_back(std::move(s));
        out.statuses_.push_back(std::move(st));
    }
    std::sort(out.rows_.begin(), out.rows_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::sort(out.allow_rows_.begin(), out.allow_rows_.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

void ModEvents::extend(const std::string& table, Table& t) const {
    const auto* src = table == "RACE" ? &rows_ : table == "ALLOW_ENTRY" ? &allow_rows_ : nullptr;
    if (!src || src->empty()) return;
    std::vector<std::pair<u32, Bytes>> add;
    for (const auto& [id, row] : *src)
        if (row.size() == t.row_size() && t.row(id).empty()) add.emplace_back(id, row);
    if (!add.empty()) t.add_rows(std::move(add));
}

void ModEvents::extend(const std::string& table, Labels& l) const {
    if (table != "RACE") return;
    for (const auto& [label, id] : labels_)
        if (!l.id(label) && !l.label(id)) l.entries.emplace_back(label, id);
}

std::optional<Bytes> ModEvents::race_file(u32 race_row) const {
    const auto it = pools_.find(race_row);
    if (it == pools_.end()) return std::nullopt;
    return it->second;
}

std::optional<ModPicture> ModEvents::picture(std::string_view path) const {
    while (!path.empty() && path.front() == '/') path.remove_prefix(1);
    for (const ModEventSeries& s : series_) {
        if (path == "piece/event_flyer/" + s.series + ".img") return ModPicture{s.flyer_disc, s.picture};
        if (!s.icon.empty() && path == "image/gtmode/event/ticket/" + s.series + ".png") return ModPicture{"", s.icon};
    }
    return std::nullopt;
}

} // namespace gt4r::db
