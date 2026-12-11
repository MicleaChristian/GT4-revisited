// main::game and the classes of the game's state as the scripts see them: MGame, MOption,
// MGarage, MCarData, MCourseData, MDatabase, MMemoryCardManager, MSound, MSystem and the
// smaller ones (MCarGarage: game_car.cpp; the calendar and the records: game_records.cpp;
// MRaceData: game_race.cpp). The member names are the program's (its registration tables); the
// values behind them are the runtime's GameState and the disc's car database.
// docs/formats/menu.md ("The game's state") says what each answers and why.

#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/menu/game_internal.h"
#include "gt4r/menu/image_pack.h"
#include "gt4r/formats/db/race_labels.h"
#include "gt4r/menu/earlier_saves.h"
#include "gt4r/menu/game_network.h"
#include "gt4r/menu/game_bspec.h"
#include "gt4r/formats/sound/sound_index.h"
#include "gt4r/menu/game_opponents.h"
#include "gt4r/sim/ai/bspec_skill.h"
#include "gt4r/menu/game_settings.h"
#include "gt4r/save/card_image.h"

#include "gt4r/save/memory_card.h"
#include "disc/core_image.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <ctime>

namespace gt4r::menu {

using script::Args;
using script::Kind;
using script::Value;
using script::Vm;

namespace {

// An attribute of an object that is a field of the state.
void field(Object& o, const std::string& name, std::string* to) {
    o.property(name, [to] { return Value::string(*to); }, [to](const Value& v) { *to = v.is_nil() ? std::string() : v.to_string(); });
}
void field(Object& o, const std::string& name, int* to) {
    o.property(name, [to] { return Value::integer(*to); }, [to](const Value& v) {
        *to = v.kind == Kind::Int ? v.i : v.kind == Kind::Float ? int(v.f) : v.truthy();
    });
}

Value option_value(const OptionValue& v) {
    if (const s32* i = std::get_if<s32>(&v)) return Value::integer(*i);
    if (const float* f = std::get_if<float>(&v)) return Value::number(*f);
    return Value::string(std::get<std::string>(v));
}

u32 r32(ByteSpan r, size_t o) { return r.size() >= o + 4 ? u32(r[o]) | u32(r[o + 1]) << 8 | u32(r[o + 2]) << 16 | u32(r[o + 3]) << 24 : 0; }

} // namespace

// ---- helpers shared by the game natives' files

script::Value fixed_for(const std::string& format, float value) {
    for (size_t at = format.find('%'); at != std::string::npos; at = format.find('%', at + 1)) {
        size_t j = at + 1;
        while (j < format.size() && std::strchr("-+ 0123456789.", format[j])) ++j;
        if (j >= format.size() || format[j] != 't') continue;
        const size_t dot = format.find('.', at);
        const int places = dot < j ? std::atoi(format.c_str() + dot + 1) : 0;
        return script::Value::integer(s32(std::lround(double(value) * std::pow(10.0, places))));
    }
    return script::Value::number(value);
}

script::Value format_with(Vm& vm, const Value& format, std::vector<Value> args) { return vm.call(vm.attribute(format, "format"), args); }

std::shared_ptr<script::Module> make_class(script::Module& into, const std::string& name) {
    auto m = std::make_shared<script::Module>();
    m->name = name, m->is_class = true;
    into.define(name, Value::of(Kind::Module, m));
    return m;
}

void static_fn(script::Module& cls, const std::string& name, Fn fn) { cls.define(name, Vm::native(cls.name + "::" + name, std::move(fn))); }

s64 price_magnification(const std::string& region) { return region == "jp" ? 100 : 1; }

namespace {
// The money text's factor on this runtime's program (Prologue's keeps no money and has no money text: 1).
s64 money_factor(Runtime& r) { return r.is_prologue() ? 1 : price_magnification(r.region()); }
} // namespace

std::string money_text(s64 v, s64 magnification) {
    if (v <= 0) return "--";
    const std::string digits = std::to_string(v * magnification);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return out;
}

std::string time_text(u32 ms) {
    if (ms >= kNoTime) return "--'--.---";
    char b[40];
    const u32 h = ms / 3'600'000, m = ms / 60'000 % 60, s = ms / 1000 % 60, f = ms % 1000;
    if (h) std::snprintf(b, sizeof b, "%u:%02u'%02u.%03u", h, m, s, f);
    else std::snprintf(b, sizeof b, "%u'%02u.%03u", ms / 60'000, s, f);
    return b;
}

namespace {
bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
const int kBefore[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
} // namespace

u32 date_to_day(int y, int m, int d) {
    // A month out of 1 .. 12 carries into the year.
    y += (m - 1) >= 0 ? (m - 1) / 12 : -((12 - m) / 12);
    m = ((m - 1) % 12 + 12) % 12 + 1;
    const s64 p = y - 1;
    s64 days = 1'721'425 + 365 * p + p / 4 - p / 100 + p / 400 + kBefore[m - 1] + (m > 2 && leap(y)) + (d - 1);
    return u32(days);
}

void day_to_date(u32 day, int& y, int& m, int& d) {
    s64 n = s64(day) - 1'721'425; // days since 0001-01-01
    s64 p = n / 146097 * 400;
    n %= 146097;
    s64 c = std::min<s64>(n / 36524, 3);
    p += c * 100, n -= c * 36524;
    p += n / 1461 * 4, n %= 1461;
    s64 q = std::min<s64>(n / 365, 3);
    p += q, n -= q * 365;
    y = int(p + 1);
    m = 12;
    while (m > 1 && n < kBefore[m - 1] + (m > 2 && leap(y))) --m;
    d = int(n - kBefore[m - 1] - (m > 2 && leap(y))) + 1;
}

// next01 (0x578598): the draw made into a float in [0, 1) by hand: exponent 126 - z and the
// bits below the leading one shifted by z + 2 (z: the leading zeros): one more than a plain
// conversion (the bit under the leading one is dropped). Equal to the program's (gt4r_diff picker).
float ProgramRandom::next01() {
    const u32 x = step();
    if (!x) return 0;
    int z = 0;
    while (!(x & (0x80000000u >> z))) ++z;
    const u32 bits = (u32(126 - z) << 23) | ((x << ((z + 2) & 31)) >> 9);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

// ---- Database

// The car database's name tables for a menus' language (CAR_NAME_<language>; Europe's disc has british, french, german,
// italian and spanish; Portuguese has none and takes the British English ones ❓).
static std::string database_language(const std::string& code) {
    if (code == "JP") return "japanese";
    if (code == "GB" || code == "PT") return "british";
    if (code == "FR") return "french";
    if (code == "DE") return "german";
    if (code == "IT") return "italian";
    if (code == "ES") return "spanish";
    if (code == "KR") return "korean";
    if (code == "CN") return "chinese";
    if (code == "TW") return "big5";
    return "american";
}

db::SpecDb* Database::get(const RuntimeConfig& config) {
    const std::string want = database_language(rt ? rt->language() : config.language);
    if (tried && (!db || want == language)) return db.get();
    if (tried) { // (the language changed: the names again, and the showroom over the new database)
        by_label.clear();
        showroom_.reset();
        stock_figures_.clear();
        warm_next_ = 0;
    }
    tried = true;
    if (config.program || config.program_image) {
        try {
            const std::shared_ptr<const gt3r::CoreImage> image = config.image();
            names = ProgramTables::of(image);
            program = sim::Program::from_core(image);
        } catch (const std::exception& e) {
            rt->note(std::string("the program's tables were not read: ") + e.what());
        }
    }
    if (!config.list) return nullptr;
    try {
        // The menus' lister takes a folder with its slash; the database names it without.
        const FolderLister list = config.list;
        // The names in the menus' language: Prologue (Japan) shows its cars' Japanese names
        // (CAR_NAME_japanese: "フェアレディ 240ZG '71"), the US disc the American ones.
        language = want;
        db = std::make_unique<db::SpecDb>(rt->reader(), [list](const std::string& dir) { return list(!dir.empty() && dir.back() == '/' ? dir : dir + "/"); }, language);
        db->set_names(names.makers, names.tuners, names.countries); // (a mod car's maker by its name; the mods' makers numbered after them)
        use_mod_makers(*this);
        cars = db->cars();
        for (size_t i = 0; i < cars.size(); ++i) by_label[cars[i].label] = i;
        courses = db->courses();
    } catch (const std::exception& e) {
        rt->note(std::string("no car database: ") + e.what());
        db.reset();
    }
    return db.get();
}

const db::CarEntry* Database::car(const std::string& label) const {
    const auto it = by_label.find(label);
    return it == by_label.end() ? nullptr : &cars[it->second];
}

ByteSpan Database::row(const std::string& table, const std::string& label) {
    const db::Labels* l = db ? db->labels(table) : nullptr;
    const db::Table* t = db ? db->table(table) : nullptr;
    const std::optional<u32> id = l ? l->id(label) : std::nullopt;
    return t && id ? t->row(*id) : ByteSpan{};
}

const db::Labels* Database::labels_of(u32 table) {
    if (!db) return nullptr;
    switch (table) {
    case kCarTable: return db->labels("GENERIC_CAR");
    case kCourseTable: return db->labels("COURSE");
    case kRaceTable: return db->labels("RACE");
    case kEnemyTable: return db->labels("ENEMY_CARS");
    default: {
        const char* name = db::part_table_name(table);
        return name ? db->labels(name) : nullptr;
    }
    }
}

u64 Database::code(u32 table, const std::string& label) {
    const db::Labels* l = labels_of(table);
    const std::optional<u32> id = l && !label.empty() ? l->id(label) : std::nullopt;
    return id ? make_code(table, *id) : kNoCode;
}

std::string Database::label(u64 c) {
    if (c == kNoCode) return {};
    const db::Labels* l = labels_of(u32(c >> 32));
    const std::string* s = l ? l->label(u32(c)) : nullptr;
    return s ? *s : std::string();
}

int Database::race_unit(const std::string& label) {
    const db::Table* t = db ? db->table("RACE") : nullptr;
    const db::Labels* l = labels_of(kRaceTable);
    if (!t || !l || label.empty()) return -1;
    for (const std::string& tried : db::race_labels(label, rt ? rt->region() : std::string())) {
        const std::optional<u32> id = l->id(tried);
        if (!id) continue;
        const std::vector<u32>& ids = t->ids();
        const auto it = std::lower_bound(ids.begin(), ids.end(), *id);
        if (it == ids.end() || *it != *id || (*id & 0x40000000u) != 0) return -1;
        const int unit = int(it - ids.begin());
        return unit < 768 ? unit : -1;
    }
    return -1;
}

std::string Database::race_unit_label(int unit) {
    const db::Table* t = db ? db->table("RACE") : nullptr;
    const db::Labels* l = labels_of(kRaceTable);
    if (!t || !l || unit < 0 || size_t(unit) >= t->ids().size()) return {};
    const std::string* s = l->label(t->ids()[size_t(unit)]);
    return s ? *s : std::string();
}

const sim::Showroom* Database::showroom() {
    if (!db || !program.known()) return nullptr;
    if (!showroom_) showroom_ = std::make_unique<sim::Showroom>(*db, program);
    return showroom_.get();
}

std::optional<sim::ShowroomFigures> Database::stock_showroom(const std::string& label) {
    if (const auto it = stock_figures_.find(label); it != stock_figures_.end()) return it->second;
    const sim::Showroom* s = showroom();
    std::optional<sim::ShowroomFigures> f = s ? s->stock(label) : std::nullopt;
    stock_figures_[label] = f;
    return f;
}

bool Database::warm_stock_showroom(int budget_us) {
    if (!db || !program.known()) return true; // (nothing to work out, or not read yet: the picker will do it)
    const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(budget_us);
    while (warm_next_ < cars.size()) {
        const std::string& label = cars[warm_next_++].label;
        if (stock_figures_.find(label) == stock_figures_.end()) stock_showroom(label);
        if (std::chrono::steady_clock::now() >= end) break;
    }
    return warm_next_ >= cars.size();
}

const Database::Spec& Database::spec(const std::string& label) {
    const auto it = specs.find(label);
    if (it != specs.end()) return it->second;
    Spec& sp = specs[label];
    if (!db) return sp;
    auto u16at = [](ByteSpan r, size_t at) { return r.size() >= at + 2 ? int(u16(r[at]) | u16(r[at + 1]) << 8) : 0; };
    const db::Strings* units = db->strings("UnistrDB");
    // The car's parts as sold: its row of DEFAULT_PARTS (pairs of a part's row and its table).
    auto part = [&](u32 table_id) -> std::optional<u32> {
        const db::Table* parts = db->table("DEFAULT_PARTS");
        const ByteSpan car = car_row(label);
        if (!parts || car.size() < 4) return std::nullopt;
        const ByteSpan row = parts->row(r32(car, 0));
        for (size_t o = 0; o + 8 <= row.size(); o += 8)
            if (r32(row, o + 4) == table_id && r32(row, o) != 0xFFFFFFFFu) return r32(row, o);
        return std::nullopt;
    };
    // ENGINE: six texts of the unit pool (displacement, layout, valve gear, aspiration, the
    // engine speeds of the power and the torque), +0x1A PS, +0x1C kgf.m x 100.
    if (const std::optional<u32> id = part(12))
        if (const db::Table* engines = db->table("ENGINE"))
            if (const ByteSpan r = engines->row(*id); r.size() >= 0x1E) {
                sp.engine = true;
                sp.ps = u16at(r, 0x1A), sp.torque = float(u16at(r, 0x1C)) / 100.0f;
                if (units) {
                    sp.displacement = units->at(r32(r, 0)), sp.layout = units->at(r32(r, 4)), sp.valves = units->at(r32(r, 8));
                    sp.aspiration = units->at(r32(r, 12)), sp.power_rpm = units->at(r32(r, 16)), sp.torque_rpm = units->at(r32(r, 20));
                }
            }
    // CHASSIS: +0x0C the catalog's weight; +0x08, +0x0A its length and height.
    if (const std::optional<u32> id = part(6))
        if (const db::Table* chassis = db->table("CHASSIS"))
            if (const ByteSpan r = chassis->row(*id); r.size() >= 0x0E) sp.weight = u16at(r, 0x0C), sp.length = u16at(r, 0x08), sp.height = u16at(r, 0x0A);
    if (const std::optional<u32> id = part(10))
        if (const db::Table* trains = db->table("DRIVETRAIN"))
            if (const ByteSpan r = trains->row(*id); r.size() > 0x10) sp.drivetrain = r.size() > 0x0F && r[0x0F] == 1 ? r[0x10] : -1;
    // The paints: the car's rows of VARIATION<language>; paint c is the row whose +0x04 is
    // c + 1 (0x4458D0).
    const db::Labels* cars_ = db->labels("GENERIC_CAR");
    const db::Table* car_paints = db->table("CAR_VARIATION_american");
    const db::Table* paints = db->table("VARIATIONamerican");
    // (Prologue has one table for every language: its names are the unit pool's.)
    const db::Strings* names_ = db->strings(db->prologue() ? "UnistrDB" : "american_StrDB");
    const std::optional<u32> car_id = cars_ ? cars_->id(label) : std::nullopt;
    if (car_id && car_paints && paints)
        if (const ByteSpan row = car_paints->row(*car_id); row.size() >= 4) {
            size_t first = 0;
            const size_t n = paints->rows(r32(row, 0), first);
            sp.paints.resize(n);
            for (size_t i = 0; i < n; ++i) {
                const ByteSpan r = paints->row_at(first + i);
                const u32 at = r32(r, 0x04);
                Paint& paint = sp.paints[at >= 1 && at <= n ? at - 1 : i];
                if (names_) paint.name = names_->at(r32(r, 0x0C));
                if (r.size() >= 0x2C) std::memcpy(paint.flags, r.data() + 0x24, 8);
                if (r.size() >= 0x34) std::memcpy(paint.chip, r.data() + 0x24, 16);
                if (r.size() >= 0x27) paint.rgb[0] = r[0x24], paint.rgb[1] = r[0x25], paint.rgb[2] = r[0x26];
                // (Rows without the words, Prologue's: the one colour.)
                if (!(paint.chip[0] & 0x1000000u)) paint.chip[0] = u32(paint.rgb[0]) | u32(paint.rgb[1]) << 8 | u32(paint.rgb[2]) << 16 | 0x1000000u;
            }
        }
    return sp;
}

CarHandle* car_handle(const script::Value& v) {
    const std::shared_ptr<CarObject> o = std::dynamic_pointer_cast<CarObject>(v.p);
    return o ? o->car.get() : nullptr;
}

// ---- MSound: every call goes to Runtime::sound, the one place a sound player is wired in.
std::shared_ptr<Object> GameNatives::make_music(const std::string& object) {
    auto m = std::make_shared<Object>("MMusic");
    Runtime* r = &rt;
    for (const char* name : {"load", "unload", "play", "pause", "playex"})
        m->method(name, [r, object, name](Vm&, const Value&, Args a) {
            r->sound(object, name, a);
            return Value{};
        });
    // isPlaying (0x2C3700): the stream object's, whether its stream plays (Runtime::stream_playing); the sequences' (midi) 0.
    m->method("isPlaying", [r, object](Vm&, const Value&, Args) { return number(object == "sound.stream" && r->stream_playing && r->stream_playing()); });
    m->set("volume", Value::number(1)), m->set("repeat", number(0)), m->set("number", number(0));
    return m;
}

Value GameNatives::make_sound() {
    if (sound) return object_value(sound);
    sound = std::make_shared<Object>("MSound");
    Runtime* r = &rt;
    for (const char* name : {"load", "unload", "play", "keepMusic", "startMusic", "stopMusic", "fadeOutMusic", "fadeInMusic", "startStream",
                             "startStreamEx", "stopStream", "pauseStream"})
        sound->method(name, [r, name](Vm&, const Value&, Args a) {
            r->sound("sound", name, a);
            return Value{};
        });
    // isPlayingStream (0x23EA18): the stream object's isPlaying (the slide show's and Photo Lab's music player waits on it
    // to start the next track).
    sound->method("isPlayingStream", [r](Vm&, const Value&, Args) { return number(r->stream_playing && r->stream_playing()); });
    sound->set("midi", object_value(make_music("sound.midi")));
    sound->set("stream", object_value(make_music("sound.stream")));
    return object_value(sound);
}

// ---- MOption
// The game's options (MGame.option, 0x161CB0: the game's own block, Status +0x38CB0) and copies of them (MGame.getOption,
// 0x161B88: the block copied into the object, 0x18FEE8). A copy's changes and its apply (0x4365B8 on the copy's block) are
// the copy's alone until MGame.setOption (0x161C38) copies it back into the game's (0x43A970) and applies it.
struct OptionObject : Object {
    std::shared_ptr<GameState> copy; // the copy's options (null: the game's own)
    using Object::Object;
};

Value GameNatives::make_option() {
    if (!option) option = build_option(state(), nullptr);
    return object_value(option);
}

Value GameNatives::copy_option() {
    const GameState& g = state();
    auto copy = std::make_shared<GameState>();
    copy->options = g.options, copy->bgm_playlist = g.bgm_playlist, copy->slide_playlist = g.slide_playlist, copy->monitor_params = g.monitor_params;
    return object_value(build_option(*copy, copy));
}

void GameNatives::commit_option(const Value& from) {
    const auto* o = dynamic_cast<const OptionObject*>(from.p.get());
    if (!o || !o->copy) return; // (the game's own: nothing to copy)
    GameState& g = state();
    g.options = o->copy->options, g.bgm_playlist = o->copy->bgm_playlist, g.slide_playlist = o->copy->slide_playlist;
    apply_monitor(*this);
    rt.save_options();
    rt.options_changed();
}

std::shared_ptr<Object> GameNatives::build_option(GameState& held, std::shared_ptr<GameState> copy) {
    auto option = std::make_shared<OptionObject>("MOption");
    option->copy = copy;
    // (Every accessor holds a copy's options: a member read from `getOption().name` outlives the object.)
    const std::shared_ptr<GameState> s = copy ? copy : std::shared_ptr<GameState>(std::shared_ptr<void>(), &held);
    for (const auto& [name, value] : s->options) {
        const std::string n = name;
        option->property(n, [s, n] { return option_value(s->options[n]); }, [s, n](const Value& v) {
            if (v.kind == Kind::String) s->options[n] = v.as_string();
            else if (v.kind == Kind::Float) s->options[n] = v.f;
            else s->options[n] = v.kind == Kind::Int ? v.i : s32(v.truthy());
        });
    }
    // The volumes as the scripts pass them on: the raw option / 128 (menu_bgm_volume's 0x180AA8 and its six likes 0x180DA0,
    // 0x181098, 0x181390, 0x181688, 0x181980, 0x181B80, the same routine but for the field); written, x 128 truncated.
    for (const char* name : {"menu_bgm_volume", "menu_se_volume", "race_bgm_volume", "race_se_volume", "replay_bgm_volume", "replay_se_volume", "slide_bgm_volume"}) {
        const std::string raw = std::string(name) + "_raw";
        option->property(name, [s, raw] { return Value::number(option_value(s->options[raw]).as_float() / 128.0f); },
                         [s, raw](const Value& v) { s->options[raw] = s32(v.as_float() * 128.0f); });
    }
    // The screen settings: [brightness, contrast, saturation, color balance] as the Picture Quality
    // page reads and writes them (the program's four numbers at Option +0x1184, +0x1194).
    for (const char* name : {"race_color_correction", "replay_color_correction"}) {
        const std::string n = name;
        option->property(n, [s, n] {
            const std::array<int, 4> v = picture_from_text(s->option_text(n), {0, 0, 0, 0});
            return Value::array({number(v[0]), number(v[1]), number(v[2]), number(v[3])});
        }, [s, n](const Value& v) {
            const std::vector<Value>* items = v.items();
            if (!items || items->size() < 4) return;
            std::array<int, 4> p{};
            for (size_t i = 0; i < 4; ++i) p[i] = int((*items)[i].as_float());
            s->options[n] = picture_text(p);
        });
    }
    // Japan's language_for_unit (MOption's accessor 0x17E6F0: by the language's name, 0x4870B8 / 0x487128; ❓ a name that
    // is no language is not kept).
    if (!s->unit_language.empty())
        option->property("language_for_unit", [s] { return text(s->option_text("language_for_unit")); }, [s](const Value& v) {
            if (language_number(v.to_string()) >= 0) s->options["language_for_unit"] = v.to_string();
        });
    Runtime* r = &rt;
    // apply(), save(): the settings take effect (Runtime::on_options) and are kept (under the
    // data folder). A copy's take effect as the copy has them (the option pages' preview) and
    // are not kept: the game's options stay as they were.
    GameNatives* np = this;
    const bool copied = copy != nullptr;
    auto take_effect = [r, np, s, copied] {
        // (Japan's apply 0x42F0E8: the units by language_for_unit, 0x46A868)
        if (!s->unit_language.empty()) s->units_by_language(s->option_text("language_for_unit"));
        if (copied) {
            if (r->on_options) r->on_options(settings_of(*s));
            return;
        }
        apply_monitor(*np);
        r->save_options();
        r->options_changed();
    };
    auto save = [take_effect](Vm&, const Value&, Args) {
        take_effect();
        return number(1);
    };
    option->method("apply", save);
    option->method("save", save);
    option->method("load", [](Vm&, const Value&, Args) { return number(1); });
    option->method("setDefault", [s, r, copied](Vm&, const Value&, Args) {
        const std::string zone = s->option_text("game_zone");
        const std::array<std::string, 2> controllers{s->option_text("controllers_1p"), s->option_text("controllers_2p")};
        s->option_defaults(zone.empty() ? r->region() : zone);
        reset_controllers(*s, controllers);
        if (copied) {
            if (r->on_options) r->on_options(settings_of(*s));
        } else r->options_changed();
        return Value{};
    });
    // setGameZoneDefault (0x435D48): the zone by the program's region.
option->method("setGameZoneDefault", [s, r](Vm&, const Value&, Args) {
    const std::string region = r->region();
    s->options["game_zone"] = game_zone_of(region);
    return Value{};
});
for (const char* nothing : {"applyRaceDisplayMode", "applyMenuDisplayMode"})
        option->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
    install_controllers(s, *option);
    // The music and slide-show play lists (GameState::PlayList): `play_data` is a row a piece of
    // the streamed `racing` group, each [place in the order, played, enabled, the place's copy]
    // ([played, enabled, place] on the Japanese disc, whose scripts write and read rows of three:
    // Runtime::play_row_fields) (the configuration's init_raceplaylist writes them: places for the region's pieces, -1 and
    // disabled for the others). A list not filled yet has the group's count of rows (the disc's
    // bgm/<region>/ads.inf, its third group; ❓ the slide show's list as long, as a saved game
    // has it). ❓ initShuffle is taken as the program's making of the order again: position 0,
    // every enabled row unplayed, "none" when no row is enabled.
    for (const auto& [list_name, list] : {std::pair<const char*, GameState::PlayList*>{"bgm_playlist", &s->bgm_playlist}, {"slide_playlist", &s->slide_playlist}}) {
        auto p = std::make_shared<Object>("MPlayList");
        GameState::PlayList* l = list;
        Runtime* r = &rt;
        auto rows = [s, l, r]() -> u32 {
            if (!l->rows) {
                for (const std::string& path : {"bgm/" + r->region() + "/ads.inf", std::string("bgm/us/ads.inf")}) {
                    const std::optional<Bytes> inf = r->reader()(path);
                    if (!inf || inf->size() < 0x14 + 3 * 8) continue;
                    auto w = [&inf](size_t o) { return u32((*inf)[o]) | u32((*inf)[o + 1]) << 8 | u32((*inf)[o + 2]) << 16 | u32((*inf)[o + 3]) << 24; };
                    if (w(0x0C) >= 3) l->rows = std::min<u32>(w(0x14 + 2 * 8 + 4), 128);
                    break;
                }
            }
            return std::min<u32>(l->rows, 128);
        };
        p->property("play_data", [s, l, rows, r] {
            std::vector<Value> out;
            for (u32 i = 0; i < rows(); ++i) {
                const GameState::PlayList::Row& row = l->row[i];
                if (r->play_row_fields == 3) out.push_back(Value::array({number(row.played), number(row.enabled), number(row.order)}));
                else out.push_back(Value::array({number(row.order), number(row.played), number(row.enabled), number(row.order2)}));
            }
            return Value::array(std::move(out));
        }, [s, l, rows, r](const Value& v) {
            const std::vector<Value>* items = v.items();
            if (!items) return;
            const u32 n = std::min<u32>(rows(), u32(items->size()));
            for (u32 i = 0; i < n; ++i) {
                const std::vector<Value>* d = (*items)[i].items();
                if (!d || d->size() < 3) continue;
                GameState::PlayList::Row& row = l->row[i];
                if (d->size() == 3) {
                    r->play_row_fields = 3;
                    row.played = u8((*d)[0].as_float() != 0), row.enabled = u8((*d)[1].as_float() != 0), row.order = row.order2 = gt3r::s8((*d)[2].as_float());
                } else {
                    r->play_row_fields = 4;
                    row.order = gt3r::s8((*d)[0].as_float()), row.played = u8((*d)[1].as_float() != 0), row.enabled = u8((*d)[2].as_float() != 0), row.order2 = gt3r::s8((*d)[3].as_float());
                }
            }
            // ❓ "none" follows the rows given (a saved game after the configuration's list has 0).
            l->none = 1;
            for (u32 i = 0; i < rows(); ++i)
                if (l->row[i].enabled) l->none = 0;
        });
        p->method("initShuffle", [s, l, rows](Vm&, const Value&, Args) {
            bool any = false;
            for (u32 i = 0; i < rows(); ++i) l->row[i].played = !l->row[i].enabled, any |= l->row[i].enabled != 0;
            l->none = !any, l->position = 0;
            return Value{};
        });
        p->property("shuffle", [s, l] { return number(l->shuffle); }, [s, l](const Value& v) { l->shuffle = v.truthy(); });
        option->set(list_name, object_value(p));
    }
    return option;
}

// ---- The garage (GranTurismo4::GarageScratch; save.md "The garage") of a game's state: the game played's,
// or another card's for trading cars (loadInstance).
std::shared_ptr<Object> GameNatives::make_garage(GameState* s) {
    auto garage = std::make_shared<Object>("MGarage");
    GameNatives* self = this;
    auto valid = [s](s32 i) { return i >= 0 && size_t(i) < s->garage.size() && s->garage[size_t(i)].used; };
    garage->property("count", [s] { return number(s->garage_count()); });
    garage->method("isFull", [s](Vm&, const Value&, Args) { return number(s->garage_count() >= int(GameState::kGarageSize)); });
    garage->method("hasRidingCar", [s, valid](Vm&, const Value&, Args) { return number(valid(s->riding_car)); });
    // The car driven: an object on the garage's own record (a vacant car when there is none).
    garage->property("riding_car", [self, s, valid] {
        if (!valid(s->riding_car)) {
            auto c = std::make_shared<CarHandle>();
            c->state = s;
            return make_car_value(*self, c);
        }
        auto c = car_from_entry(self->db(), *s, s->riding_car, true);
        car_figures(self->db(), c->record(), c->power100, c->torque100, c->weight);
        return make_car_value(*self, c);
    });
    // addCar(car): the car's record at the first free place (0x435780); addNewCar(label,
    // paint): a new car (0x435800, the day it was got); addUsedCar(car): a used car's. The
    // place, -1 when the garage is full.
    auto add = [self, s](bool used) {
        return [self, s, used](Vm& vm, const Value&, Args a) {
            GarageEntry e;
            e.day = s->today;
            if (CarHandle* h = a.empty() ? nullptr : car_handle(a[0])) {
                e.car = h->label, e.record = h->record();
                entry_from_record(self->db(), e);
                if (!used) e.odometer = 0;
            } else {
                e.car = arg_text(a, 0);
                CarRecord r;
                if (!set_car(self->db(), r, e.car, arg_int(a, 1))) {
                    if (e.car.empty()) return number(-1);
                    e.paint = arg_int(a, 1);
                } else {
                    // The entry's car (0x434E38): as sold, with the odometer's condition (0x440F78: a new car's engine
                    // at 0 m, run in), its figures (0x434FD0).
                    make_used_condition(self->db(), r, 0);
                    e.record = r;
                    entry_from_record(self->db(), e);
                    e.record.reset(); // a new car is the car as sold until it is driven
                }
            }
            (void)vm;
            if (e.car.empty()) return number(-1);
            return number(s->add_car(std::move(e)));
        };
    };
    garage->method("addCar", add(false));
    garage->method("addNewCar", add(false));
    garage->method("addUsedCar", add(true));
    // delCar(place): sold; the place stays (undelCar puts it back). 1 when it was the car driven.
    garage->method("delCar", [s, valid](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0, -1);
        if (!valid(i)) return number(0);
        s->garage[size_t(i)].used = false;
        if (s->riding_car != i) return number(0);
        s->riding_car = -1;
        return number(1);
    });
    garage->method("undelCar", [s](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0, -1);
        if (i < 0 || size_t(i) >= s->garage.size()) return Value{};
        s->garage[size_t(i)].used = true;
        if (arg_int(a, 1)) s->riding_car = i;
        return Value{};
    });
    garage->method("delAllCarExceptRidingCar", [s](Vm&, const Value&, Args) {
        for (size_t i = 0; i < s->garage.size(); ++i)
            if (int(i) != s->riding_car) s->garage[i].used = false;
        return Value{};
    });
    // A change of the car driven (0x435388): its record (the car's given, or, from the card,
    // the place's own: one never driven is made as sold, with its odometer, 0x435568, and the
    // change is marked as such), the place has a record, and the order of driving: the place
    // first, every car driven more recently than it one further (0x435690).
    auto ride = [self, s, valid](s32 i, CarHandle* with) {
        if (!valid(i)) return false;
        GarageEntry& e = s->garage[size_t(i)];
        if (with) e.record = with->record();
        else {
            s->riding_fresh = !e.record;
            if (!e.record) e.record = car_from_entry(self->db(), *s, i, false)->own;
        }
        if (const int old = e.ride_rank & 0x3FF; old != 0) {
            for (GarageEntry& o : s->garage)
                if ((o.ride_rank & 0x3FF) < old) o.ride_rank = (o.ride_rank + 1) & 0x3FF;
            e.ride_rank = 0;
        }
        s->riding_car = i;
        return true;
    };
    // setRidingCar(place, car): the car given is driven from that place (0x16E108 -> 0x435388).
    // setRidingCar(place, label, paint): the car driven is that car as sold, from that place,
    // the place's marks and the order left as they are (0x435490).
    garage->method("setRidingCar", [self, s, ride, valid](Vm&, const Value&, Args a) {
        if (a.size() >= 3) {
            const s32 i = arg_int(a, 0, -1);
            if (!valid(i)) return Value{};
            CarRecord r;
            if (set_car(self->db(), r, arg_text(a, 1), arg_int(a, 2))) s->garage[size_t(i)].record = r;
            s->riding_car = i;
            return Value{};
        }
        ride(arg_int(a, 0, -1), a.size() > 1 ? car_handle(a[1]) : nullptr);
        return Value{};
    });
    // cancelRidingCar(place, car): only after a change to a car never driven (0x435418): that
    // car's record is dropped again and the car given is driven from its place.
    garage->method("cancelRidingCar", [s, ride](Vm&, const Value&, Args a) {
        if (!s->riding_fresh) return Value{};
        if (s->riding_car >= 0 && size_t(s->riding_car) < s->garage.size()) s->garage[size_t(s->riding_car)].record.reset();
        ride(arg_int(a, 0, -1), a.size() > 1 ? car_handle(a[1]) : nullptr);
        s->riding_fresh = false;
        return Value{};
    });
    // changeRidingCar(place, manager), pushRidingCar(manager), popGarageCar(place, car,
    // manager): the program writes and reads the car's slot of the garage file here; the
    // cars' records are in the state and go to the card when the game is saved. They answer as
    // a card operation does.
    garage->method("changeRidingCar", [ride](Vm&, const Value&, Args a) { return text(ride(arg_int(a, 0, -1), nullptr) ? "OK" : "INVALID_FILE"); });
    garage->method("pushRidingCar", [](Vm&, const Value&, Args) { return text("OK"); });
    garage->method("popGarageCar", [self, s, valid](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0, -1);
        if (!valid(i)) return text("INVALID_FILE");
        if (CarHandle* into = a.size() > 1 ? car_handle(a[1]) : nullptr) {
            auto c = car_from_entry(self->db(), *s, i, false);
            *into = *c;
            car_figures(self->db(), into->record(), into->power100, into->torque100, into->weight);
        }
        return text("OK");
    });
    // pickup(country, tuner, drivetrain): the garage's cars in place order whose country and
    // tuner (the car's columns, by their names' numbers) and the drivetrain of the sheet in use
    // are the ones named ("all" or a name not known: any), each a car object of its place
    // (0x16EE90 -> 0x170088; the car driven's list columns refreshed first, 0x435630).
    // pickupCountry(), pickupTuner(country): the countries and tuners the garage has cars of,
    // in the order of their numbers (0x170278, 0x1705E0).
    auto of_label = [](Vm& vm, const char* fn, const std::string& label) {
        const Value arg[1] = {text(label)};
        return vm.call(vm.attribute(vm.attribute(vm.lookup("menu"), "MCarData"), fn), arg).to_string();
    };
    auto named = [](Args a, size_t i) { return i < a.size() && a[i].kind == Kind::String && !a[i].as_string().empty() && a[i].as_string() != "all"; };
    garage->method("pickup", [self, s, of_label, named](Vm& vm, const Value&, Args a) {
        if (s->riding_car >= 0 && size_t(s->riding_car) < s->garage.size() && s->garage[size_t(s->riding_car)].record)
            entry_from_record(self->db(), s->garage[size_t(s->riding_car)]);
        std::vector<Value> out;
        for (size_t i = 0; i < s->garage.size(); ++i) {
            const GarageEntry& e = s->garage[i];
            if (!e.used) continue;
            if (named(a, 0) && of_label(vm, "GetCountry", e.car) != a[0].as_string()) continue;
            if (named(a, 1) && of_label(vm, "GetTuner", e.car) != a[1].as_string()) continue;
            auto c = car_from_entry(self->db(), *s, int(i), false);
            const Value car = make_car_value(*self, c);
            if (named(a, 2) && vm.call(vm.attribute(car, "getDTrainType"), {}).to_string() != a[2].as_string()) continue;
            out.push_back(car);
        }
        return Value::array(std::move(out));
    });
    auto distinct = [self, s, of_label, named](const char* fn, bool by_country) {
        return [self, s, of_label, named, fn, by_country](Vm& vm, const Value&, Args a) {
            const std::map<int, std::string>& numbers = by_country ? self->db().names.tuners : self->db().names.countries;
            auto number_of = [&numbers](const std::string& name) {
                for (const auto& [n, v] : numbers)
                    if (v == name) return n;
                return 1 << 30;
            };
            std::vector<std::pair<int, std::string>> seen;
            for (const GarageEntry& e : s->garage) {
                if (!e.used) continue;
                if (by_country && named(a, 0) && of_label(vm, "GetCountry", e.car) != a[0].as_string()) continue;
                const std::string v = of_label(vm, fn, e.car);
                if (std::none_of(seen.begin(), seen.end(), [&v](const auto& x) { return x.second == v; })) seen.emplace_back(number_of(v), v);
            }
            std::stable_sort(seen.begin(), seen.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
            std::vector<Value> out;
            for (const auto& [n, v] : seen) out.push_back(text(v));
            return Value::array(std::move(out));
        };
    };
    garage->method("pickupCountry", distinct("GetCountry", false));
    garage->method("pickupTuner", distinct("GetTuner", true));
    return garage;
}

Value GameNatives::make_game() {
    if (game) return object_value(game);
    game = std::make_shared<Object>("MGame");
    GameState* s = &state();
    Object& g = *game;
    Runtime* r = &rt;
    field(g, "major_menu_project", &s->major_menu_project);
    field(g, "major_menu_page", &s->major_menu_page);
    field(g, "major_menu_widget", &s->major_menu_widget);
    g.property("last_sequence", [s] { return text(s->last_sequence); });
    // Setting a race's sequence is the scripts asking for a race: the sequence starts when the
    // project finishes (Runtime::finish).
    g.property("next_sequence", [s] { return text(s->next_sequence); }, [s](const Value& v) {
        s->next_sequence = v.is_nil() ? std::string() : v.to_string();
        s->sequence_asked = true;
    });
    g.property("last_menu_project", [s] { return text(s->last_menu_project); });
    field(g, "next_menu_project", &s->next_menu_project);
    g.property("last_menu_arg", [s] { return text(s->last_menu_arg); });
    field(g, "next_menu_arg", &s->next_menu_arg);
    field(g, "menu_result", &s->menu_result);
    // The race being set up.
    RaceRequest* q = &s->race;
    field(g, "course_code", &q->course), field(g, "race_code", &q->race), field(g, "game_code", &q->game);
    field(g, "max_entry", &q->max_entry), field(g, "laps", &q->laps), field(g, "difficulty", &q->difficulty);
    // ❓ "NORMAL" to begin with: the scripts expect one of their three names.
    field(g, "enemy_level", &q->enemy_level), field(g, "overwrite_enemy_num", &q->overwrite_enemy_num);
    // An entry's label that is an ENEMY_CARS row's and no car's: the label becomes the row's car's and the row's is given back.
    const auto row_of_entry = [base = &db(), cfg = &config](std::string& car) {
        std::string enemy;
        if (db::SpecDb* sdb = car.empty() ? nullptr : base->get(*cfg)) {
            const db::Labels* cars = sdb->labels("GENERIC_CAR");
            const db::Labels* enemies = sdb->labels("ENEMY_CARS");
            const db::Table* rows = sdb->table("ENEMY_CARS");
            const std::optional<u32> row = (!cars || !cars->id(car)) && enemies ? enemies->id(car) : std::nullopt;
            const ByteSpan r = row && rows ? rows->row(*row) : ByteSpan{};
            const std::string* of = r.size() >= 4 && cars ? cars->label(r32(r, 0)) : nullptr;
            if (of) enemy = car, car = *of;
        }
        return enemy;
    };
    // (car_code: the player's car, entry 0 of the entry table, 0x1605F0 / 0x161A50 at +0xD8; set by a label of either table:
    // Prologue's arcade sets its dirt cars' rows here, "gt4p_md_" + the car)
    g.property("car_code", [q] { return Value::string(q->car); }, [q, row_of_entry](const Value& v) {
        q->car = v.is_nil() ? std::string() : v.to_string(), q->car_enemy = row_of_entry(q->car);
        if (!q->entry_enemies.empty()) q->entry_enemies[0] = q->car_enemy;
    });
    field(g, "car_color", &q->paint), field(g, "assist_type", &q->assist_type);
    field(g, "assist_asm", &q->assist_asm), field(g, "assist_tcs", &q->assist_tcs), field(g, "manual", &q->manual);
    field(g, "vibration", &q->vibration), field(g, "tire_idx", &q->tire);
    field(g, "car_code_2p", &q->car_2p), field(g, "car_color_2p", &q->paint_2p), field(g, "assist_type_2p", &q->assist_type_2p);
    field(g, "assist_asm_2p", &q->assist_asm_2p), field(g, "assist_tcs_2p", &q->assist_tcs_2p), field(g, "manual_2p", &q->manual_2p);
    field(g, "vibration_2p", &q->vibration_2p), field(g, "tire_idx_2p", &q->tire_2p);
    // Prologue's settings to begin with (0x401AD8): the driving assist on, the medium tires.
    field(g, "tire_type", &q->tire_type);
    if (rt.is_prologue()) q->assist_type = 1;
    g.set("selected_course", Value{}), g.set("selected_car", Value{});
    g.set("car_garage", Value{}), g.set("car_garage_2p", Value{});
    g.set("last_record", Value{}), g.set("labo_folder", number(-1)), g.set("labo_list_index", number(-1)); // ❓ none (what the theater's exit leaves)
    // The race's entry table (MGame getEntryCarCode 0x161810 / setEntryCarCode 0x161A50): [car, paint] by the entry's number,
    // 0x68 bytes each from +0xD8 (the code at +0, the paint at +0x48); entry 0 is the player's car (car_code, car_color), the
    // opponents the scripts chose from 1 (arcade's doGame reads and writes 0 .. overwrite_enemy_num alike). A label is a
    // GENERIC_CAR row's or an ENEMY_CARS row's (0x447BB8: the first, else the second); an ENEMY_CARS row's entry is kept as
    // its car with the row beside it (RaceRequest::entry_enemies) and answered by the row's label.
    g.method("getEntryCarCode", [q](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0, -1);
        const std::string* enemy = i >= 0 && size_t(i) < q->entry_enemies.size() && !q->entry_enemies[size_t(i)].empty() ? &q->entry_enemies[size_t(i)] : nullptr;
        if (i == 0) return Value::array({text(enemy ? *enemy : q->car), number(q->paint)});
        if (i < 0 || size_t(i) >= q->entries.size() || q->entries[size_t(i)].empty()) return Value::array({Value{}, number(0)});
        return Value::array({text(enemy ? *enemy : q->entries[size_t(i)]), number(size_t(i) < q->entry_paints.size() ? q->entry_paints[size_t(i)] : 0)});
    });
    g.method("setEntryCarCode", [q, row_of_entry](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0, -1);
        if (i < 0 || i > 64) return Value{};
        if (q->entries.size() <= size_t(i)) q->entries.resize(size_t(i) + 1);
        if (q->entry_paints.size() <= size_t(i)) q->entry_paints.resize(size_t(i) + 1);
        if (q->entry_enemies.size() <= size_t(i)) q->entry_enemies.resize(size_t(i) + 1);
        std::string car = a.size() > 1 && !a[1].is_nil() ? a[1].to_string() : std::string();
        const std::string enemy = row_of_entry(car);
        q->entries[size_t(i)] = car, q->entry_paints[size_t(i)] = arg_int(a, 2), q->entry_enemies[size_t(i)] = enemy;
        if (i == 0 && !car.empty()) q->car = car, q->paint = arg_int(a, 2), q->car_enemy = enemy;
        return Value{};
    });
    // The pages the menus came through: a stack of names (the title page pushes the mode).
    // The menu stack (0x42FD00 on): the names one after another, each ended by a 0, in 0x100
    // bytes; a name that would reach the last byte is not pushed.
    auto stack_bytes = [s] {
        size_t n = 0;
        for (const std::string& name : s->menu_stack) n += name.size() + 1;
        return n;
    };
    g.method("menuPush", [s, stack_bytes](Vm&, const Value&, Args a) {
        const std::string name = a.empty() ? std::string() : a[0].to_string();
        if (stack_bytes() + name.size() < 0xFF) s->menu_stack.push_back(name);
        return Value{};
    });
    g.method("menuPop", [s](Vm&, const Value&, Args) {
        if (s->menu_stack.empty()) return Value{};
        const std::string top = s->menu_stack.back();
        s->menu_stack.pop_back();
        return text(top);
    });
    // menuRef(n): the name n places below the top (0 the top).
g.method("menuRef", [s](Vm&, const Value&, Args a) {
    const s32 n = arg_int(a, 0);
    if (n < 0 || size_t(n) >= s->menu_stack.size()) return Value{};
    return text(s->menu_stack[s->menu_stack.size() - 1 - size_t(n)]);
});
    g.method("menuClearStack", [s](Vm&, const Value&, Args) {
        s->menu_stack.clear();
        return Value{};
    });
    // loadShutterSound(type): the camera whose shutter the "shutter" effect is ("typea" ..): told to the sound player.
    g.method("loadShutterSound", [r = &rt](Vm&, const Value&, Args a) {
        r->sound("sound", "loadShutter", a);
        return Value{};
    });
    // setReturnToLastMenuProject (0x166398 -> 0x42FC50 with the last project's name): the project asked for next is the
    // one the menus came from, and the one asked for until then (the running one when none was) becomes the last.
    g.method("setReturnToLastMenuProject", [s, r = &rt](Vm&, const Value&, Args) {
        const std::string last = s->last_menu_project;
        s->last_menu_project = !s->next_menu_project.empty() ? s->next_menu_project : r->project() ? r->project()->name() : std::string();
        s->next_menu_project = last;
        return Value{};
    });
    g.method("dumpAvailable", [](Vm&, const Value&, Args) { return Value{}; });

    // The menus' place kept in the save (Context: the major project and page, the stack).
    // saveMenuStack keeps a copy of the stack and its length in bytes (0x42FE88); loadMenuStack
    // puts it back and answers 1, or 0 when none was kept (the length -1, a new game's;
    // 0x42FF48).
    g.method("saveMenuStack", [s, stack_bytes](Vm&, const Value&, Args) {
        Bytes stack(0x100, 0);
        size_t at = 0;
        for (const std::string& name : s->menu_stack) std::memcpy(stack.data() + at, name.data(), name.size()), at += name.size() + 1;
        s->saved_menu_depth = int(stack_bytes());
        s->saved_menu_stack = stack;
        return Value{};
    });
    g.method("loadMenuStack", [s](Vm&, const Value&, Args) {
        if (s->saved_menu_depth < 0) return number(0);
        s->menu_stack.clear();
        const size_t end = std::min<size_t>(size_t(s->saved_menu_depth), s->saved_menu_stack.size());
        for (size_t at = 0; at < end;) {
            const char* p = reinterpret_cast<const char*>(s->saved_menu_stack.data() + at);
            const std::string name(p, strnlen(p, end - at));
            s->menu_stack.push_back(name), at += name.size() + 1;
        }
        return number(1);
    });
    // Credits: kept as a number, given to the scripts as the money text ("10,000"; "--" for
    // none, 0x42E6B8; Japan's: 100 times, "1,000,000"). No cap: the scripts keep their own.
    g.property("money", [s, r] { return text(money_text(s->money, money_factor(*r))); }, [s](const Value& v) { s->money = v.kind == Kind::Int ? s64(v.i) : s64(v.as_float()); });
    g.method("incMoney", [s](Vm&, const Value&, Args a) {
        s->money += a.empty() ? 0 : a[0].kind == Kind::Int ? s64(a[0].i) : s64(a[0].as_float());
        return Value{};
    });
    g.method("setMoneyZero", [s](Vm&, const Value&, Args) {
        s->money = 0;
        return Value{};
    });
    g.method("isEnoughMoney", [s](Vm&, const Value&, Args a) { return number(s->money >= s64(arg_number(a, 0))); });
    g.method("getTotalPrizeMoney", [s, r](Vm&, const Value&, Args) { return text(money_text(s->total_prize_money, money_factor(*r))); });
    g.method("incTotalPrizeMoney", [s](Vm&, const Value&, Args a) {
        s->total_prize_money += s64(arg_number(a, 0));
        return Value{};
    });
    // The score with a comma every three digits.
    g.method("getScore", [s](Vm&, const Value&, Args) { return text(s->score > 0 ? money_text(s->score) : std::string("0")); });
    g.method("incScore", [s](Vm&, const Value&, Args a) {
        s->score += arg_int(a, 0);
        return Value{};
    });
    g.method("getTotalPrizeCars", [s](Vm&, const Value&, Args) { return number(s32(s->total_prize_cars)); });
    g.method("incTotalPrizeCars", [s](Vm&, const Value&, Args a) {
        s->total_prize_cars += u32(arg_int(a, 0, 1));
        return Value{};
    });
    g.method("getTotalRankCount", [s](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0);
        return number(i >= 0 && i < 7 ? s32(s->rank_counts[size_t(i)]) : 0);
    });
    g.method("incTotalRankCount", [s](Vm&, const Value&, Args a) {
        const s32 i = arg_int(a, 0);
        if (i >= 0 && i < 7) ++s->rank_counts[size_t(i)];
        return Value{};
    });
    g.method("getTotalRaceCount", [s](Vm&, const Value&, Args) {
        u32 n = 0;
        for (u32 c : s->rank_counts) n += c;
        return number(s32(n));
    });
    // The distances driven (meters ❓), in the player's unit with commas and the unit's name after them.
    auto distance = [s](const s64* m) {
        return [s, m](Vm&, const Value&, Args) {
            const bool miles = s->option_text("unit_velocity") == "MPH";
            const s64 v = s64(double(*m) * (miles ? 0.00062139 : 0.001));
            return text((v > 0 ? money_text(v) : std::string("0")) + (miles ? "miles" : "km")); // "31miles", as the original's Status page
        };
    };
    g.method("getAspecDistance", distance(&s->aspec_distance));
    g.method("getBspecDistance", distance(&s->bspec_distance));
    // The B-spec driver's experience from its book (0x468B58; game_bspec.h): the total 0 .. 10000, the car's, the
    // courses' and the battles' 0 .. 100, weighed by the program's table 0x623E40.
    {
        GameNatives* self = this;
        auto figure = [s, self](int (*fn)(const bspec::Book&, const bspec::Weights&)) {
            return [s, self, fn](Vm&, const Value&, Args) {
                const sim::ai::BSpecTables t = sim::ai::BSpecTables::load(self->db().program);
                return number(fn(s->bspec_book, t.weight));
            };
        };
        g.method("getBspecTotalExperience", figure(&bspec::total_experience));
        g.method("getBspecCarExperience", figure(&bspec::car_experience));
        g.method("getBspecCourseExperience", figure(&bspec::course_experience));
        g.method("getBspecBattleExperience", figure(&bspec::battle_experience));
    }
    field(g, "username", &s->username), field(g, "password", &s->password), field(g, "last_entry_name", &s->last_entry_name);
    g.property("withdrawn", [s] { return number(s->withdrawn); }, [s](const Value& v) { s->withdrawn = v.truthy(); });
    g.property("withdrawnGT4p", [s] { return number(s->withdrawn_gt4p); }, [s](const Value& v) { s->withdrawn_gt4p = v.truthy(); });
    // Gran Turismo 4 Spec II (GT4 Online's program): a GT4 game taken over, as the GT3 and Prologue ones (never here).
    g.property("withdrawnGT4", [s] { return number(s->options.count("spec2_withdrawn_gt4") ? 1 : 0); },
               [s](const Value& v) { if (v.truthy()) s->options["spec2_withdrawn_gt4"] = s32(1); else s->options.erase("spec2_withdrawn_gt4"); });
    // Spec II's plugin settings (its SpecIISettingRoot and boot): kept with the options ("spec2_*"), read by the race.
    // toggle*Cam(1) turns a view on, toggle*Cam() off; toggleGaugeMode(mode), setTransmissionVolume(volume),
    // toggleTriggerSensitivity(value).
    for (const auto& [native, key] : {std::pair{"toggleBonnetCam", "spec2_cam_bonnet"}, {"toggleInteriorCam", "spec2_cam_interior"},
                                      {"toggleGT3Cam", "spec2_cam_gt3"}, {"toggleRoofCam", "spec2_cam_roof"}}) {
        const std::string k = key;
        g.method(native, [s, k](Vm&, const Value&, Args a) {
            s->options[k] = s32(!a.empty() && a[0].truthy() ? 1 : 0);
            return Value{};
        });
    }
    for (const auto& [native, key] : {std::pair{"toggleGaugeMode", "spec2_gauge_mode"}, {"setTransmissionVolume", "spec2_transmission_volume"},
                                      {"toggleTriggerSensitivity", "spec2_trigger_sensitivity"}}) {
        const std::string k = key;
        g.method(native, [s, k](Vm&, const Value&, Args a) {
            s->options[k] = s32(a.empty() ? 0 : value_int(a[0]));
            return Value{};
        });
    }
    field(g, "met_type", &s->met_type);
    // A championship left in the middle.
    g.method("isSuspended", [s, self = this](Vm&, const Value&, Args) {
        if (s->suspended != 0 && self->database) {
            std::string sub = s->suspended_racecode;
            if (sub.size() >= 2) {
                char n[8];
                std::snprintf(n, sizeof n, "%02d", std::clamp(s->suspended_session + 1, 1, 99));
                sub.replace(sub.size() - 2, 2, n);
            }
            if (self->database->code(kRaceTable, s->suspended_racecode) == kNoCode || self->database->code(kRaceTable, sub) == kNoCode)
                s->suspend_series(false);
        }
        return number(s->suspended != 0);
    });
    field(g, "suspended_racecode", &s->suspended_racecode);
    g.property("suspended_session", [s] { return number(s->suspended_session); }, [s](const Value& v) { s->suspended_session = v.kind == Kind::Int ? v.i : int(v.as_float()); });
    g.method("abandonRace", [s](Vm&, const Value&, Args) {
        s->suspend_series(false);
        return Value{};
    });
    // What arcade mode has unlocked: a car or a course by its label.
    // (A mod car always is: formats/db/mod_cars.h.)
    g.method("isCarAvailable", [s, self = this](Vm&, const Value&, Args a) {
        const std::string label = arg_text(a, 0);
        const bool mod = self->database->db && self->database->db->mod_cars().def(label);
        return number(s->all_available || s->available_cars.count(label) > 0 || mod);
    });
    g.method("setCarAvailable", [s](Vm&, const Value&, Args a) {
        if (arg_int(a, 1, 1)) s->available_cars.insert(arg_text(a, 0));
        else s->available_cars.erase(arg_text(a, 0));
        return Value{};
    });
    g.method("isCourseAvailable", [s](Vm&, const Value&, Args a) { return number(s->all_available || s->available_courses.count(arg_text(a, 0)) > 0); });
    g.method("setCourseAvailable", [s](Vm&, const Value&, Args a) {
        if (arg_int(a, 1, 1)) s->available_courses.insert(arg_text(a, 0));
        else s->available_courses.erase(arg_text(a, 0));
        return Value{};
    });
    g.method("setAllAvailable", [s](Vm&, const Value&, Args a) {
        s->all_available = a.empty() || a[0].truthy();
        return Value{};
    });
    // isNeedSave answers whether something changed and clears it (0x43AC68); setNeedSave sets it
    // (0x43ACA8, no argument).
    g.method("isNeedSave", [s](Vm&, const Value&, Args) {
        const bool need = s->need_save;
        s->need_save = false;
        return number(need);
    });
    g.method("setNeedSave", [s](Vm&, const Value&, Args) {
        s->need_save = true;
        return Value{};
    });
    g.method("isDuringQuickMenu", [s](Vm&, const Value&, Args) { return number(s->during_quick_menu); });
    g.method("setDuringQuickMenu", [s](Vm&, const Value&, Args a) {
        s->during_quick_menu = a.empty() || a[0].truthy();
        return Value{};
    });
    // getAllMusicList() (0x165798): the streamed "racing" pieces, [title, artist, genre, number] each.
    g.method("getAllMusicList", [r](Vm&, const Value&, Args) {
        std::vector<Value> out;
        for (const std::string& path : {"bgm/" + r->region() + "/ads.inf", std::string("bgm/us/ads.inf")}) {
            const std::optional<Bytes> inf = r->reader()(path);
            if (!inf || inf->size() < 0x14) continue;
            try {
                const sound::MusicIndex index = sound::MusicIndex::parse(*inf);
                const int racing = sound::stream_group("racing");
                if (racing < 0 || size_t(racing) >= index.groups.size()) continue;
                for (const sound::MusicRecord& m : index.groups[size_t(racing)])
                    out.push_back(Value::array({Value::string(m.title), Value::string(m.artist), Value::string(m.genre), number(s32(out.size()))}));
            } catch (const std::exception&) {
                continue;
            }
            break;
        }
        return Value::array(std::move(out));
    });
    // The LAN battle's settings (0x161F28, 0x162018: the words as a list, where the program gives its blob).
    g.method("getBattleSettingRace", [s](Vm&, const Value&, Args) {
        const net::RaceRules r = rules_from_options(*s);
        return Value::array({number(r.laps), number(r.handicap), number(r.boost), number(r.tire_wear), number(r.heavy), number(r.penalty)});
    });
    g.method("getBattleSettingEntry", [s](Vm&, const Value&, Args) {
        const RaceRequest& q = s->race;
        const GameSettings o = settings_of(*s);
        return Value::array({number(q.manual == 0), number(q.assist_asm), number(q.assist_tcs), number(q.vibration), number(o.active_steering), number(q.tire),
                             number(o.view == "BONNET" ? 1 : o.view == "OVERLOOK" ? 2 : 0), number(o.display.map ? 1 : 0)});
    });
    g.property("option", [this] { return make_option(); });
    g.method("getOption", [this](Vm&, const Value&, Args) { return copy_option(); });
    g.method("setOption", [this](Vm&, const Value&, Args a) {
        if (!a.empty()) commit_option(a[0]);
        return Value{};
    });

    g.set("garage", object_value(make_garage(s)));

    // The demonstrations the title page falls back to (game_demo.cpp).
    install_demonstration(*this, g);

    // The calendar, the records, the favorites, the presents, the used cars (game_records.cpp).
    install_records(*this, g, *rt.vm().lookup("menu").as<script::Module>());
    install_prologue_license(g, &config);
    (void)r;
    return object_value(game);
}

// ---- MMemoryCardManager(mode[, slot]): the card in slot 1 as the game's own files under the
// data folder (save/memory_card.h); without a data folder, a stand-in (GameState::card) that
// answers as a console whose card has a game or none.
namespace {

// Gran Turismo 4 Prologue's save (save/prologue_data.h): the license record's units and the profile's name
// (the license object's default name, the profile's +0x1133C) into the state before a save, and back after a load.
bool prologue_game(GameNatives& n) {
    Database& d = n.db();
    return d.db && d.db->prologue() && n.game;
}
void prologue_into_state(GameNatives& n) {
    if (!prologue_game(n)) return;
    GameState& s = n.state();
    s.prologue_license = prologue_license_units(*n.game);
    Vm& vm = n.rt.vm();
    const Value license = vm.attribute(object_value(n.game), "license");
    const Value get = license.p ? vm.attribute(license, "getDefaultName") : Value{};
    if (get.kind == script::Kind::Function) s.username = vm.call(get, {}).to_string();
}
void prologue_from_state(GameNatives& n) {
    if (!prologue_game(n)) return;
    GameState& s = n.state();
    if (!s.prologue_license.empty()) prologue_license_load(*n.game, ByteSpan(s.prologue_license.data(), s.prologue_license.size()));
    Vm& vm = n.rt.vm();
    const Value license = vm.attribute(object_value(n.game), "license");
    const Value set = license.p ? vm.attribute(license, "setDefaultName") : Value{};
    const Value name[1] = {Value::string(s.username)};
    if (set.kind == script::Kind::Function) vm.call(set, name);
}

} // namespace

save::Codes GameNatives::codes() {
    GameNatives* self = this;
    return {[self](u32 table, const std::string& label) { return self->db().code(table, label); }, [self](u64 code) { return self->db().label(code); }};
}

// Prologue's folder is its own product's, "BI" and "SCPS-15055" (its 0x19BCB0), so its saves stand apart from Gran Turismo 4's
// under the same data folder.
save::SaveLibrary GameNatives::library() {
    Database& base = db();
    base.get(config);
    if (!config.product.empty()) return save::SaveLibrary(config.data_dir, config.product);
    return save::SaveLibrary(config.data_dir, base.db && base.db->prologue() ? "BISCPS-15055" : "BASCUS-97328");
}

save::GameSave& GameNatives::card() {
    if (!card_save) {
        const save::SaveLibrary games = library();
        const std::string first = config.data_dir.empty() ? std::string() : config.data_dir + "/memorycard";
        // A card image in the card's folder stands for the card when the folder has no game.
        if (const save::CardImageResult taken = save::import_dropped_card(first, games.product()); taken.ok) rt.note("memory card: " + taken.message);
        const std::string dir = rt.config().console_card || first.empty() ? first : !rt.config().new_card.empty() ? rt.config().new_card : games.current();
        card_save = std::make_shared<save::GameSave>(games.open(dir, codes(), rt.reader()));
    }
    return *card_save;
}

void GameNatives::collect() {
    apply_monitor(*this);
    prologue_into_state(*this);
}

save::Result GameNatives::write_game(const std::string& title) {
    GameState& s = state();
    collect();
    save::SaveLibrary games = library();
    save::Result r = save::Result::DifferentMemoryCard;
    if (card().exists() == 0 && !unreadable) {
        r = card().save(s);
    } else if (card().exists() != 0) {
        r = card().save_new(s, title);
    }
    // Files that cannot be read, or that another part wrote since: they stay as they are, and the game goes into a folder of its own.
    if (r == save::Result::DifferentMemoryCard || r == save::Result::InvalidFile) {
        *card_save = games.open(games.new_card(), codes(), rt.reader());
        r = card().save_new(s, title);
    }
    if (r == save::Result::Ok) {
        games.set_current(card().card());
        s.card.has_game_data = true, s.need_save = false, unreadable = false;
    }
    return r;
}

void restore_saved_page(GameState& s) {
    // Gran Turismo mode's onLoad opens the page major_menu_page names (the map when there is none). The game's own saves name
    // the map (TopRoot's checkAutoSave) or home (HomeRoot's Save), as saveAuto sets the page before saving. Every other page
    // there is one the menus come back to from another project (a course's page before its Free Run or Practice, an event's,
    // a dealer's) and reads where the menus came from (menuRef) when it opens: after a load the menu stack is empty, and
    // CourseEntryRoot, EventCourseRoot and others stop on it. The app's own saves are made on any page and keep whichever page
    // the scripts named last, so a game loaded from one opens on the map. (A championship left unfinished is offered again
    // there.)
    if (s.major_menu_project == "gtmode" && s.major_menu_page != "TopRoot" && s.major_menu_page != "HomeRoot") s.major_menu_page.clear();
}

// The menus' language is the game's (MSystem's language is the game data's, Option +0x0C): a game loaded brings its own when
// the disc's menus have it. The European disc's boot loads the game and asks for a language only when there is none.
static void language_from_game(Runtime& rt, const GameState& s) {
    if (!rt.lister()) return;
    const std::string saved = s.option_text("language");
    const std::vector<std::string> have = project_languages(rt.lister(), "boot");
    if (std::find(have.begin(), have.end(), saved) != have.end()) rt.set_language(saved);
}

save::Result GameNatives::load_game() {
    GameState& s = state();
    const save::Result r = card().load(s);
    if (r == save::Result::Ok) {
        restore_saved_page(s);
        s.card.has_game_data = true, s.valid_game_data = true, saved_print = 0, prologue_from_state(*this), rt.options_changed();
        language_from_game(rt, s);
    } else unreadable = true;
    return r;
}

save::GameSave& GameNatives::card2() {
    if (!card2_save) {
        std::string dir = config.data_dir.empty() ? std::string() : config.data_dir + "/memorycard2";
        std::error_code ec;
        if (!dir.empty() && !std::filesystem::is_directory(dir, ec)) dir.clear();
        card().connected(); // (the first card's set-up: the product)
        const save::SaveLibrary games = library();
        // Without a console's card: another saved game, the one saved last.
        if (!rt.config().console_card && dir.empty())
            for (const std::string& other : games.cards())
                if (other != card().card()) {
                    dir = other;
                    break;
                }
        card2_save = std::make_shared<save::GameSave>(games.open(dir, codes(), rt.reader()));
    }
    return *card2_save;
}

Value GameNatives::make_card_manager(Args a) {
    auto m = std::make_shared<Object>("MMemoryCardManager");
    GameState* s = &state();
    GameNatives* self = this;
    const std::string mode = arg_text(a, 0);
    m->set("mode", text(mode));
    // The photos of a card (game_photos.cpp).
    if (install_photo_manager(*this, *m, mode, arg_int(a, 1))) return object_value(m);
    // MMemoryCardManager(mode, 1): the card in slot 2, read for trading cars: its game is loaded beside the one played
    // (loadInstance: [result, a game object with that game's garage]).
    const bool console = rt.config().console_card;
    if (arg_int(a, 1) == 1 && (console || mode == "MODE_LOAD_GAME")) {
        if (!console) card2_save.reset(); // (the games there are now)
        save::GameSave& card = card2();
        auto file = std::make_shared<Object>("MMemoryCardFile");
        file->method("isExist", [&card](Vm&, const Value&, Args) { return number(!card.connected() ? -1 : card.exists() == 0 ? 0 : 1); });
        file->method("loadInstance", [self, &card](Vm&, const Value&, Args) {
            if (!card.connected()) return Value::array({text("DEVICE_ERROR"), Value{}});
            if (card.exists() != 0) return Value::array({text("FILE_NOT_FOUND"), Value{}});
            auto other = std::make_shared<GameState>();
            const save::Result r = card.load(*other);
            if (r != save::Result::Ok) return Value::array({text(save::result_name(r)), Value{}});
            self->other_games.push_back(other);
            auto game = std::make_shared<Object>("MGame");
            game->set("garage", object_value(self->make_garage(other.get())));
            return Value::array({text("OK"), object_value(game)});
        });
        for (const char* nothing : {"dump", "setNewFile"}) file->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
        const Value file_value = object_value(file);
        m->method("getNewFile", [file_value](Vm&, const Value&, Args) { return file_value; });
        m->method("getFile", [file_value](Vm&, const Value&, Args) { return file_value; });
        m->method("isConnect", [&card](Vm&, const Value&, Args) { return number(card.connected()); });
        m->method("isFormat", [&card](Vm&, const Value&, Args) { return number(card.connected()); });
        m->method("isChanged", [](Vm&, const Value&, Args) { return number(0); });
        m->method("isNoFile", [&card](Vm&, const Value&, Args) { return number(card.exists() != 0); });
        for (const char* nothing : {"clearAutoSaveDisabled", "requestPause", "waitPause", "start", "restart", "clear"})
            m->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
        auto progress = std::make_shared<Object>("MProgress");
        progress->set("value", Value::number(0));
        m->set("progress", object_value(progress));
        return object_value(m);
    }
    auto file = std::make_shared<Object>("MMemoryCardFile");
    // A real card: a data folder; and the stand-in's card "connected".
    auto real = [self, s] { return s->card.connected && self->card().connected(); };
    auto there = [self, s, real] { return real() && self->card().exists() == 0; };
    // isExist(manager): 0 the game's data is on the card, 1 it is not, -1 no card (0x1765C8).
    file->method("isExist", [self, s, there, console](Vm&, const Value&, Args) {
        if (!console) return number((there() && !self->unreadable) || (s->card.has_game_data && !self->card().connected()) ? 0 : 1);
        return number(!s->card.connected ? -1 : there() || s->card.has_game_data ? 0 : 1);
    });
    // load(manager): "OK", "DEVICE_ERROR", "INVALID_FILE"; any other result "" (0x1756A0).
    file->method("load", [self, s, there, console](Vm&, const Value&, Args) {
        if (!s->card.connected) return text("DEVICE_ERROR");
        if (!there()) return text(s->card.has_game_data ? "OK" : "FILE_NOT_FOUND");
        const save::Result r = self->card().load(*s);
        if (r == save::Result::Ok) {
            restore_saved_page(*s);
            s->card.has_game_data = true, self->saved_print = 0, prologue_from_state(*self), self->rt.options_changed();
            language_from_game(self->rt, *s);
        } else if (!console) self->unreadable = true;
        return text(r == save::Result::Ok || r == save::Result::DeviceError || r == save::Result::InvalidFile ? save::result_name(r) : "");
    });
    // loadInstance(manager): [result, game] of the card's game beside the one played, a game object with its garage (Arcade's
    // garages of the 2 Player Battle and the Multi-LAN Race).
    file->method("loadInstance", [self, s, there, console](Vm&, const Value&, Args) {
        if (!console && there()) { // (Arcade's garage of the game being played)
            auto other = std::make_shared<GameState>();
            const save::Result r = self->library().open(self->card().card(), self->codes()).load(*other);
            if (r != save::Result::Ok) return Value::array({text(save::result_name(r)), Value{}});
            self->other_games.push_back(other);
            auto game = std::make_shared<Object>("MGame");
            game->set("garage", object_value(self->make_garage(other.get())));
            return Value::array({text("OK"), object_value(game)});
        }
        if (!there()) return Value::array({text(s->card.has_game_data ? "OK" : "FILE_NOT_FOUND"), Value{}});
        auto other = std::make_shared<GameState>();
        const save::Result r = self->card().load_instance(*other);
        if (r != save::Result::Ok) return Value::array({text(save::result_name(r)), Value{}});
        self->other_games.push_back(other);
        auto game = std::make_shared<Object>("MGame");
        game->set("garage", object_value(self->make_garage(other.get())));
        return Value::array({text("OK"), object_value(game)});
    });
    // saveNew(manager, title): the save made anew; save(manager): written over.
    file->method("saveNew", [self, s, real, there, console](Vm&, const Value&, Args a) {
        if (!s->card.connected) return text("DEVICE_ERROR");
        if (!console && real()) { // (a new game beside the one there)
            if (there()) *self->card_save = self->library().open(self->library().new_card(), self->codes(), self->rt.reader());
            const bool ok = self->write_game(a.size() > 1 ? a[1].to_string() : std::string("Game Data")) == save::Result::Ok;
            self->saved_print = 0;
            return text(ok ? "OK" : "DEVICE_ERROR");
        }
        apply_monitor(*self);
        prologue_into_state(*self);
        if (real()) {
            const save::Result r = self->card().save_new(*s, a.size() > 1 ? a[1].to_string() : std::string("Game Data"));
            if (r != save::Result::Ok) return text(r == save::Result::DifferentMemoryCard ? "DIFFERENT_MEMORYCARD" : "DEVICE_ERROR");
        }
        s->card.has_game_data = true, s->need_save = false;
        return text("OK");
    });
    file->method("save", [self, s, real, there, console](Vm&, const Value&, Args a) {
        if (!s->card.connected) return text("DEVICE_ERROR");
        if (!console && real()) {
            const bool ok = self->write_game(a.size() > 1 ? a[1].to_string() : std::string("Game Data")) == save::Result::Ok;
            if (ok) self->save_failure_told = false, self->saved_print = 0;
            return text(ok ? "OK" : "DEVICE_ERROR");
        }
        apply_monitor(*self);
        prologue_into_state(*self);
        if (real()) {
            const save::Result r = there() ? self->card().save(*s) : self->card().save_new(*s, a.size() > 1 ? a[1].to_string() : std::string("Game Data"));
            if (r != save::Result::Ok) return text(save::result_name(r));
        }
        s->card.has_game_data = true, s->need_save = false;
        return text("OK");
    });
    file->method("remove", [self, s, real, console](Vm&, const Value&, Args) {
        if (!console) return text("OK"); // (a game goes only from the saved games' page)
        if (real()) self->card().remove();
        s->card.has_game_data = false;
        return text("OK");
    });
    for (const char* ok : {"format", "unformat", "saveDnas", "writeInfo"}) file->method(ok, [](Vm&, const Value&, Args) { return text("OK"); });
    for (const char* nothing : {"dump", "setNewFile"}) file->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
    file->method("readSize", [self, real](Vm&, const Value&, Args) { return number(real() ? self->card().used_kb() : 0); });
    for (const char* zero : {"dataFileSize", "isInfoValid", "isIconValid"}) file->method(zero, [](Vm&, const Value&, Args) { return number(0); });
    file->method("getIconTexture", [](Vm&, const Value&, Args) { return Value{}; });
    file->property("size", [self] { return number(self->card().needed_kb()); });
    file->set("objectName", text("Game Data")), file->set("title", text("")), file->set("carName", text(""));
    file->set("courseName", text("")), file->set("time", number(0)), file->set("date", number(0)), file->set("portrait", number(0));
    file->set("spectatorMode", number(0)), file->set("racemode", number(0)), file->set("racesubmode", number(0)), file->set("dispstep", number(0));
    file->set("list", Value::array({}));
    const Value file_value = object_value(file);
    m->method("getNewFile", [file_value](Vm&, const Value&, Args) { return file_value; });
    m->method("getFile", [file_value](Vm&, const Value&, Args) { return file_value; });
    m->method("isConnect", [s, console](Vm&, const Value&, Args) { return number(!console || s->card.connected); });
    m->method("isFormat", [s, console](Vm&, const Value&, Args) { return number(!console || (s->card.connected && s->card.formatted)); });
    m->method("isChanged", [](Vm&, const Value&, Args) { return number(0); });
    m->method("isUseNewFile", [](Vm&, const Value&, Args) { return number(1); });
    m->method("isNoFile", [s, there](Vm&, const Value&, Args) { return number(!there() && !s->card.has_game_data); });
    m->method("isAutoSaveDisabled", [](Vm&, const Value&, Args) { return number(0); });
    for (const char* nothing : {"clearAutoSaveDisabled", "requestPause", "waitPause", "start", "restart", "clear"})
        m->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
    for (const char* ok : {"test", "save"}) m->method(ok, [](Vm&, const Value&, Args) { return text("OK"); });
    // The earlier games' saves (the Status page's transfer): earlier_saves.h.
    install_earlier_saves(*this, *m, mode, arg_int(a, 1), a.size() > 1);
    // The card's free KB. The scripts take 8,000 for an unformatted card; the data folder's card
    // is formatted: 8,000 less a KB for its directory, the game's save and Gran Turismo 4's own replays on it (❓ the
    // program's count of a real card's clusters is not followed). The replays the race keeps are in the data folder's
    // replays/, not on the card: as many as the player likes.
    auto free_kb = [self, s, real, console]() -> s32 {
        if (!console) return 7999; // (8,000 is the scripts' unformatted card)
        if (!real()) return s->card.free_kb;
        s32 used = 1 + std::max(0, self->card().used_kb());
        std::error_code ec;
        for (const std::string& f : saved_replays(self->rt.data_dir()))
            if (!f.ends_with(".gt4rrep")) used += s32((std::filesystem::file_size(f, ec) + 1023) / 1024);
        used += photos_kb(self->rt);
        return std::max(0, 8000 - used);
    };
    m->property("free", [free_kb] { return number(free_kb()); });
    m->property("realFree", [free_kb] { return number(free_kb()); });
    auto progress = std::make_shared<Object>("MProgress");
    progress->set("value", Value::number(0));
    m->set("count", number(0)), m->set("cursorPos", number(0)), m->set("progress", object_value(progress)), m->set("list", Value::array({}));
    m->set("autoloadPlayList", Value{}), m->set("autoloadPlayListResult", Value{});
    // The Replay Theater's replays (game_replays.cpp).
    if (mode == "MODE_LOAD_REPLAY" || mode == "MODE_SAVE_FULL_REPLAY" || mode == "MODE_SAVE_BESTLAP_REPLAY" || mode == "MODE_LOAD_BESTLAP_REPLAY" ||
        mode == "MODE_REPLAY_PLAYLIST")
        install_replay_list(*this, *m, mode);
    if (mode == "MODE_DEMONSTRATION") install_demo_list(*this, *m, false);
    if (mode == "MODE_DEMONSTRATION_SUB") install_demo_list(*this, *m, true);
    return object_value(m);
}

namespace {
std::weak_ptr<GameNatives> g_natives_of(Runtime& rt, std::shared_ptr<GameNatives> set = nullptr) {
    static std::map<Runtime*, std::weak_ptr<GameNatives>> all;
    if (set) all[&rt] = set;
    for (auto it = all.begin(); it != all.end();) it = it->second.expired() ? all.erase(it) : std::next(it);
    const auto it = all.find(&rt);
    return it == all.end() ? std::weak_ptr<GameNatives>() : it->second;
}
} // namespace

std::shared_ptr<GameNatives> natives_of(Runtime& rt) { return g_natives_of(rt).lock(); }

bool warm_while_idle(Runtime& rt) {
    const std::shared_ptr<GameNatives> n = natives_of(rt);
    if (!n || !n->database) return true;
    if (!n->database->tried) return false; // (the database is read when a script first asks, never here: look again next frame)
    try {
        return n->database->warm_stock_showroom(1500);
    } catch (const std::exception&) {
        return true; // (the picker meets the same error where it asks)
    }
}

// MOption's monitor_size setter (0x436D60) copies the screen's figures (Option +0x24, 0x2C bytes)
// from one of three tables of the program: "subaru" 0x6A61E8, else 16:9 (wide_mode) 0x6A61B8,
// else 0x6A6188. A saved game made by the original has them; the 3D view reads them.
void apply_monitor(GameNatives& n) {
    Database& d = n.db();
    if (!d.program.known()) return;
    GameState& s = n.state();
    const u32 table = s.option_text("monitor_size") == "subaru" ? 0x6A61E8 : s.option_int("wide_mode") ? 0x6A61B8 : 0x6A6188;
    s.monitor_params.resize(0x2C);
    for (u32 i = 0; i < 0x2C; ++i) s.monitor_params[i] = d.program.b(table + i);
}

Value make_car_object(Runtime& rt, const std::string& label, int paint) {
    const std::shared_ptr<GameNatives> n = g_natives_of(rt).lock();
    if (!n) return Value{};
    auto c = std::make_shared<CarHandle>();
    c->state = &n->state(), c->label = label;
    set_car(n->db(), c->own, label, paint);
    return make_car_value(*n, c);
}

// The place of a course's record in the game's course records (0x433C10 on the label as 0x468690 gives it).
std::optional<size_t> bspec_course_unit(Database& d, const GameState& s, std::string label) {
    if (label.size() >= 2 && label.compare(label.size() - 2, 2, "24") == 0) label.resize(label.size() - 2);
    const u64 code = d.code(kCourseTable, label);
    if (code == kNoCode || s.course_record.size() < kCourseUnit * kCourseUnits) return std::nullopt;
    for (size_t i = 0; i < kCourseUnits; ++i)
        if (r32(s.course_record, i * kCourseUnit) == u32(code) && r32(s.course_record, i * kCourseUnit + 4) == u32(code >> 32)) return i * kCourseUnit;
    return std::nullopt;
}

std::string course_attribute(Database& d, const std::string& course) {
    const ByteSpan r = d.row("COURSE", course);
    db::SpecDb* db = d.db.get();
    const db::Strings* units = db ? db->strings("UnistrDB") : nullptr;
    if (r.size() < 0x0C || !units) return {};
    return units->at(u32(r[8]) | u32(r[9]) << 8 | u32(r[10]) << 16 | u32(r[11]) << 24);
}

int laps_without_request(const GameState& g, const std::string& sequence, bool prologue, int row_laps) {
    if (!prologue && sequence == "single_race") return std::clamp(g.option_int("race_laps", 2), 1, 99);
    if (row_laps > 0) return row_laps;
    return sequence == "license" || sequence == "license_race" || sequence == "mission" ? 1 : 0;
}

std::string chosen_course(Runtime& rt) {
    const std::shared_ptr<GameNatives> n = g_natives_of(rt).lock();
    const LiveWidget* page = rt.current_page();
    if (!n || !page || !rt.project()) return {};
    // Arcade's course page moves current_crs with its cursor; the pages after it keep it, the course page's Cancel clears it.
    if (rt.project()->name() == "arcade") return page->name == "CourseRoot" ? std::string() : rt.vm().lookup("ArcadeProject::CourseRoot::current_crs").as_string();
    if (rt.project()->name() != "gtmode") return {};
    if (page->name == "CourseEntryRoot") return rt.game().race.course; // (set as a course is opened)
    if (page->name != "EventCourseRoot") return {};
    // An event's race as its Entry and Preview buttons open: the course of its row.
    const std::string race = rt.vm().lookup("GTmodeProject::EventCourseRoot::last_select_race").as_string();
    if (race.empty()) return {};
    Database& d = n->db();
    for (const std::string& tried : db::race_labels(race, rt.region()))
        if (d.code(kRaceTable, tried) != kNoCode) {
            const ByteSpan row = d.row("RACE", tried);
            return row.size() >= 8 ? d.label(u64(r32(row, 0)) | u64(r32(row, 4)) << 32) : std::string();
        }
    return {};
}

void complete_race_request(Runtime& rt, RaceRequest& r) {
    const std::shared_ptr<GameNatives> n = g_natives_of(rt).lock();
    if (!n) return;
    GameState& s = rt.game();
    Database& d = n->db();
    // The race's own label: as given, or with the region's prefix (the license tests and
    // missions are "usl0b0001", the scripts say "l0b0001"; 0x430D20 tries "us" then "jp").
    if (r.sequence == "replay") r.replay_file = s.replay_file;
    std::string race = r.race;
    for (const std::string& tried : db::race_labels(r.race, rt.region()))
        if (!r.race.empty() && d.code(kRaceTable, tried) != kNoCode) {
            race = tried;
            break;
        }
    std::string session_race = race;
    if (r.sequence == "championship" && race.size() >= 2) {
        if (s.suspended && s.series.label == race && s.series.races_run > 0) {
            char sub[8];
            std::snprintf(sub, sizeof sub, "%02d", std::clamp(s.series.races_run + 1, 1, 99));
            session_race = race.substr(0, race.size() - 2) + sub;
        } else if (race.compare(race.size() - 2, 2, "00") == 0) {
            const std::string first = race.substr(0, race.size() - 2) + "01";
            if (d.code(kRaceTable, first) != kNoCode) session_race = first;
        }
    }
    const ByteSpan row = session_race.empty() ? ByteSpan{} : d.row("RACE", session_race);
    const bool test = r.sequence.find("license") != std::string::npos || r.sequence.find("mission") != std::string::npos;
    // The course the scripts set (Arcade's, the free run's, practice's, photo drive's, and an event's when they set one:
    // 0x447C78, 0x4471E0); a license test's, a mission's, the machine test's and a championship's is always their event's
    // (0x1151F0, 0x11D0F8, 0x11BEC0, 0x115F58, 0x1197B8, 0x119AE8), whatever another mode left.
    if ((r.course.empty() || test || r.sequence == "machinetest" || r.sequence == "championship") && row.size() >= 8)
        r.course = d.label(u64(r32(row, 0)) | u64(r32(row, 4)) << 32);
    // Prologue's arcade races are their events': the grid (RACE +0x3E, 1 on "gt4p_dirt", the run
    // without opponents) and the laps (+0x43, 2), which its scripts do not set.
    // docs/formats/prologue.md "The menus".
    const bool prologue = d.db && d.db->prologue();
    if (prologue && row.size() > 0x43) {
        if (row[0x3E]) r.max_entry = std::min(r.max_entry > 0 ? r.max_entry : 99, int(row[0x3E]));
        if (r.laps <= 0 && row[0x43]) r.laps = row[0x43];
    }
    // Gran Turismo 4's Arcade single race runs the Options' Race laps (race_laps), not its row's laps (sample_entry_6: 2);
    // its scripts do not set the laps. docs/formats/menu.md "Options".
    if (!prologue && r.sequence == "single_race" && r.laps <= 0) r.laps = laps_without_request(s, r.sequence, false, 0);
    // The B-spec driver's book and the course's marks (0x468690: a label ending in "24" is looked up without it;
    // 0x433C10 finds the course's record, none: no marks).
    // The race's course flag (cond + 0xCBE7, 0x468A40; set by 0x34C7E0 from the course's attribute text, 0x447F08: its
    // second character's value, '0' none): the marks are read and written back only when it is set ("1ff0" Tsukuba,
    // "0000" Grand Canyon).
    r.bspec_book = s.bspec_book;
    r.bspec_course_known = false;
    r.garage_slot = -1; // (only a garage car's request has one, below: not the request before's)
    const std::string attribute = course_attribute(d, r.course);
    if (const std::optional<size_t> at = attribute.size() > 1 && attribute[1] != '0' ? bspec_course_unit(d, s, r.course) : std::nullopt) {
        std::copy_n(s.course_record.data() + *at + 0x228, 8, r.bspec_course_marks.begin());
        r.bspec_course_known = true;
    }
    // Whose car: the garage's driven car in Gran Turismo mode's sequences (0x10F948: the event's 0x113B48, the championship's
    // 0x118EF0, the free run's 0x116E20, practice's 0x1181C8, the machine test's 0x115A90, photo drive's 0x11ABE0), the event's
    // own in a license test and a mission (0x10F880, 0x10F8E0), the scripts' car_code in Arcade's (0x10F7D8): a code left by
    // another mode is not taken. ❓ The photo shoot's and Preview's are not read: the scripts' car when they set one (the photo
    // shoot's the driven car when they name it, below).
    static const std::set<std::string> garage_sequences = {"solo_event", "championship", "freerun", "practice", "machinetest", "photo_drive"};
    if (test || garage_sequences.count(r.sequence)) r.car.clear();
    // Photo Travel's scripts name the driven car: the photo shoot takes that garage car, its parts (a fitted wheel) and paint.
    const bool riding = s.riding_car >= 0 && size_t(s.riding_car) < s.garage.size() && s.garage[size_t(s.riding_car)].used;
    if (r.sequence == "photo_shoot" && riding && r.car == s.garage[size_t(s.riding_car)].car) r.car.clear();
    if (!r.car.empty()) return;
    if (test) {
        // A test's grid is its event's (RACE +0x3E: 1 on the license tests).
        if (row.size() > 0x3E && row[0x3E]) r.max_entry = row[0x3E];
        // A test's car is the first of its pool (an ENEMY_CARS row: +0x00 the car).
        const auto entries = race_entries(d, race);
        if (!entries.empty()) {
            const ByteSpan enemy = d.row("ENEMY_CARS", entries[0].first);
            if (enemy.size() >= 4) r.car = d.label(make_code(kCarTable, r32(enemy, 0))), r.paint = std::max(entries[0].second, 0);
        }
        return;
    }
    if (riding) {
        GarageEntry& e = s.garage[size_t(s.riding_car)];
        // The riding car always has its record (0x435388 makes one for a car never driven: as sold, with its odometer), so
        // the race starts from its condition block and gives it back.
        if (!e.record) e.record = car_from_entry(d, s, s.riding_car, false)->own;
        r.car = e.car, r.garage_slot = s.riding_car;
        r.paint = e.record ? s8(e.record->active()[0x18]) : e.paint;
    }
}

void install_fallback_world(Runtime& rt) {
    Vm& vm = rt.vm();
    // The program's module, as the main script would have asked for it.
    if (vm.lookup("menu").kind != Kind::Module) {
        auto module = std::make_shared<script::Module>();
        module->name = "menu", module->parent = vm.root();
        vm.root()->define("menu", Value::of(Kind::Module, module));
        vm.require("menu", module);
    }
    const Value menu = vm.lookup("menu");
    for (const char* name : {"sound", "game", "network", "shell"}) {
        if (vm.lookup(name).as<Object>()) continue;
        const std::string cls = name == std::string("sound") ? "MSound" : name == std::string("game") ? "MGame" : name == std::string("network") ? "MNetwork" : "MShell";
        const Value maker = vm.attribute(menu, cls);
        try {
            if (maker.p && maker.p->callable()) vm.root()->define(name, vm.call(maker, {}));
        } catch (const script::ScriptError&) {
        }
    }
}

namespace {

// The tune shop's wait after a part is bought or fitted (GTmodeProject::TuningApplyRoot::ScrollBox::SelectBox::dummyProgress(context, time)):
// the disc's script fills the "now working" progress dialog in random steps every half second, then waits a second more
// (about 2.5 s for a part bought and fitted, 6.5 s for one fitted or a service done). Ours fills the same dialog in
// kTuneFill frames and closes it at kTuneShown: one second in all.
constexpr u64 kTuneFill = 36, kTuneShown = 60;

void shorten_tune_shop_wait(Runtime& rt, Vm& vm) {
    // (Widgets: their script's names are their members. The routine is the page's select box's.)
    const Value page = vm.lookup("GTmodeProject::TuningApplyRoot"), box = vm.lookup("GTmodeProject::TuningApplyRoot::ScrollBox::SelectBox");
    const std::shared_ptr<script::Reference> slot =
        page.p && box.p && vm.lookup("GTmodeProject::TuningApplyRoot::ScrollBox::SelectBox::dummyProgress").p ? vm.member(box, "dummyProgress") : nullptr;
    const std::shared_ptr<script::Function> was = slot ? slot->get(vm).as<script::Function>() : nullptr;
    if (!was || was->native) return; // (not loaded yet, or ours already)
    slot->set(vm, Vm::native("dummyProgress", [&rt, page](Vm& v, const Value&, Args a) {
        const Value context = a.empty() ? Value{} : a[0];
        const Value open = v.lookup("GTmodeProject::openProgressDialog"), set = v.lookup("GTmodeProject::setProgress"),
                    close = v.lookup("GTmodeProject::closeProgressDialog"), maker = v.lookup("main::menu::MProgress");
        if (!open.p || !set.p || !close.p || !maker.p) return Value{};
        const Value progress = v.call(maker, {});
        const std::shared_ptr<Object> bar = progress.as<Object>();
        if (bar) bar->set("value", Value::number(0));
        const Value set_args[2] = {context, progress};
        v.call(set, set_args);
        const Value words[2] = {page, Value::string("now working")};
        const Value open_args[2] = {context, v.call(v.attribute(context, "translate"), words)};
        v.call(open, open_args);
        if (!v.can_wait()) {
            if (bar) bar->set("value", Value::number(1));
            v.call(close, std::span(&context, 1));
            return Value{};
        }
        const u64 from = rt.frame();
        v.wait(
            [&rt, bar, from] {
                const u64 gone = rt.frame() - from;
                if (bar) bar->set("value", Value::number(std::min(1.0f, float(gone) / float(kTuneFill))));
                return gone >= kTuneShown;
            },
            [close, context](Vm& w) { w.then_call(close, {context}); });
        return Value{};
    }));
}

} // namespace

void install_game_natives(Runtime& rt, script::Module& menu) {
    auto n = std::make_shared<GameNatives>(GameNatives{rt, rt.config(), std::make_shared<Database>(), nullptr, nullptr, nullptr, nullptr});
    n->database->rt = &rt;
    g_natives_of(rt, n);
    rt.keep_alive(n);
    Runtime* r = &rt;
    GameState* s = &rt.game();
    // A mod car's pictures by its label: the body car's of the disc stand in (their sizes place the faces; mod_cars.h).
    rt.reader() = [read = rt.reader(), g = n.get()](const std::string& path) -> std::optional<Bytes> {
        std::optional<Bytes> file = read(path);
        if (file || path.find("piece/") == std::string::npos || !g->database->db) return file;
        if (const std::optional<db::ModPicture> p = g->database->db->mod_picture(path); p && !p->disc.empty()) return read(p->disc);
        return file;
    };
    // The dealers' lists with the mods' cars, the wheel shop's with the mods' wheels, as the file is read (mod_car_lists.cpp,
    // mod_wheel_lists.cpp).
    rt.vm().after_load = [g = n.get(), r](Vm& vm, const std::string& name, const std::shared_ptr<script::Module>& into) {
        if (name.size() >= 8 && name.compare(name.size() - 8, 8, "_carlist") == 0) add_mod_cars_to_lists(*g, into);
        add_mod_wheels_to_lists(*g, into);
        add_mod_events_to_lists(*g, into);
        add_mod_makers_to_menus(*g); // (once Gran Turismo mode's script made its NationData)
        shorten_tune_shop_wait(*r, vm);
    };
    // Japan's program keeps the units by a language (GameState::unit_language): a new game's the console's language.
    if (const Database& d = n->db(); d.program.known() && d.program.release() == sim::Release::Japan) {
        // (the console's language: the menus')
        s->unit_language = language_number(rt.language()) >= 0 ? rt.language() : std::string("JP");
        // A new game's language (Option +0x0C) is the program's language as well (0x42EEC0); a game loaded brings its own.
        s->options["language"] = s->unit_language;
        if (language_number(s->option_text("language_for_unit")) < 0) s->options["language_for_unit"] = s->unit_language;
        s->units_by_language(s->option_text("language_for_unit"));
    }

    // The objects the main script makes.
    {
        auto cls = make_class(menu, "MGame");
        cls->construct = [n](Vm&, Args) { return n->make_game(); };
        // The configuration script the main script requires. The program names it (the US
        // game's "config-main" is a text of its own, at 0x6A62C8); here it is the retail one
        // the disc has: config-main, or Prologue's config-prologue.
        static_fn(*cls, "getConfigScriptFile", [r](Vm&, const Value&, Args) {
            for (const char* name : {"config-main", "config-prologue"})
                if (r->reader()(std::string("config/") + name + ".adc")) return text(name);
            return text("config-main");
        });
        // Prologue's options ask the build (the show builds' "subaru" and "subaru-tms" have the network's pages; "prologue"
        // Screen, Game, Sound, Pad and Default). Prologue's program answers "prologue" (SCPS-15055 v1.01: 0x113FB8, registered
        // by 0x126860).
        static_fn(*cls, "getVersionBranch", [](Vm&, const Value&, Args) { return text("prologue"); });
    }
    make_class(menu, "MSound")->construct = [n](Vm&, Args) { return n->make_sound(); };
    make_class(menu, "MOption")->construct = [n](Vm&, Args) { return n->make_option(); };
    make_class(menu, "MShell")->construct = [](Vm&, Args) {
        auto shell = std::make_shared<Object>("MShell");
        for (const char* nothing : {"putMessage", "execute", "getCandidates"}) shell->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
        shell->set("pipe", Value{});
        return object_value(shell);
    };
    // The network (game_network.h).
    make_class(menu, "MNetwork")->construct = [r](Vm&, Args) { return make_network(*r); };

    // ---- MGamePort: a controller port's device by name (mGamePort; the programs' device tables): "USB port1" a wheel's
    // ("COUGAR", "JAGUAR", "CHEETAH") or "DISCONNECT". ❓ No wheel is told here.
    {
        auto cls = make_class(menu, "MGamePort");
        cls->construct = [](Vm&, Args) {
            auto port = std::make_shared<Object>("MGamePort");
            port->set("port_name", text("PS2 slot1"));
            port->method("update", [](Vm&, const Value&, Args) { return Value{}; });
            std::weak_ptr<Object> weak = port;
            port->property("data", [weak] {
                auto data = std::make_shared<Object>("GamePortData");
                const std::shared_ptr<Object> p = weak.lock();
                const std::string name = p ? p->get("port_name").to_string() : std::string();
                data->set("name", text(name == "PS2 slot1" || name.empty() ? "DUALSHOCK 2" : "DISCONNECT"));
                return object_value(data);
            });
            return object_value(port);
        };
    }

    // ---- MSystem
    {
        auto cls = make_class(menu, "MSystem");
        static_fn(*cls, "GetRegionCode", [r](Vm&, const Value&, Args) { return text(r->region()); });
        // GT4 Online's (Gran Turismo 4 Spec II's boot: PAL by "SCES"): the disc's serial, "SCUS-97436", from the card product.
        static_fn(*cls, "GetProductCode", [r](Vm&, const Value&, Args) {
            const std::string p = r->config().product;
            return text(p.size() > 2 ? p.substr(2) : std::string("SCUS-97328"));
        });
        static_fn(*cls, "CanSave", [](Vm&, const Value&, Args) { return Value::integer(1); });
        // The Simplified Chinese program only (0x1AC5D8 in SCCS-60002): the music's region, a text of its own that is "cn" too.
        static_fn(*cls, "GetMusicRegionCode", [r](Vm&, const Value&, Args) { return text(r->region()); });
        static_fn(*cls, "GetLanguage", [r](Vm&, const Value&, Args) { return text(r->language()); });
        static_fn(*cls, "GetStaticLanguage", [r](Vm&, const Value&, Args) { return text(r->language()); });
        // SetLanguage (0x436170): the language by its code (the program's table 0x6AE404: JP, US, GB, FR, DE, IT, ES, PT, KR,
        // CN, TW, DB), kept in the game's options.
        static_fn(*cls, "SetLanguage", [r](Vm&, const Value&, Args a) {
            const std::string l = arg_text(a, 0);
            r->note("language: " + l);
            // (Japan's language setter 0x42ECC8 / 0x42EC28: another language sets the units by it too, until the options'
            // next apply sets them by language_for_unit again)
            if (!r->game().unit_language.empty() && r->game().option_text("language") != l) r->game().units_by_language(l);
            r->set_language(l);
            r->game().options["language"] = l;
            return Value{};
        });
        // SyncUnitWithLanguage (0x4361D0 -> 0x472528): the units by the language's locale (0x472408): mph with HP and ft.lb in
        // US English, mph with BHP and kgf.m in British English, km/h and kgf.m elsewhere with CH in French, CV in Italian,
        // Spanish and Portuguese, PS in German, Japanese, Korean and Chinese.
        static_fn(*cls, "SyncUnitWithLanguage", [r](Vm&, const Value&, Args) {
            const std::string l = r->language();
            auto& o = r->game().options;
            o["unit_velocity"] = std::string(l == "US" || l == "GB" ? "MPH" : "KMPH");
            o["unit_power"] = std::string(l == "US" ? "HP" : l == "GB" ? "BHP" : l == "FR" ? "CH" : l == "IT" || l == "ES" || l == "PT" ? "CV" : "PS");
            o["unit_torque"] = std::string(l == "US" ? "FTLB" : "KGFM");
            return Value{};
        });
        static_fn(*cls, "GetVideoSystem", [r](Vm&, const Value&, Args) { return text(r->region() == "uk" ? "PAL" : "NTSC"); });
        static_fn(*cls, "GetVersionString", [](Vm&, const Value&, Args) { return text(""); });
        static_fn(*cls, "GetVersionBranch", [](Vm&, const Value&, Args) { return text("gt4"); });
        static_fn(*cls, "GetBuildNumber", [](Vm&, const Value&, Args) { return number(0); });
        static_fn(*cls, "GetStaticWideMode", [](Vm&, const Value&, Args) { return number(0); });
        static_fn(*cls, "GetDnasCode", [](Vm&, const Value&, Args) { return number(0); });
        static_fn(*cls, "GetMaxMemorySize", [](Vm&, const Value&, Args) { return number(32 * 1024 * 1024); });
        static_fn(*cls, "IsOEM", [](Vm&, const Value&, Args) { return number(0); });
        static_fn(*cls, "IsDrawPerfMeter", [](Vm&, const Value&, Args) { return number(0); });
        static_fn(*cls, "SetLoadingMode", [r](Vm&, const Value&, Args a) {
            r->game().loading_mode = arg_text(a, 0);
            return Value{};
        });
        for (const char* nothing : {"SetDrawPerfMeter", "DumpMemoryBlock", "Reboot"})
            static_fn(*cls, nothing, [](Vm&, const Value&, Args) { return Value{}; });
        auto now = [] {
            const std::time_t t = std::time(nullptr);
            return *std::localtime(&t);
        };
        static_fn(*cls, "GetCurrentDateTime", [](Vm&, const Value&, Args) { return number(s32(std::time(nullptr) & 0x7FFFFFFF)); });
        auto stamp = [now](Vm&, const Value&, Args) {
            const std::tm t = now();
            char b[40];
            std::snprintf(b, sizeof b, "%04d/%02d/%02d %02d:%02d:%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
            return text(b);
        };
        static_fn(*cls, "GetCurrentDateTimeString", stamp);
        static_fn(*cls, "GetGMTDateTimeString", stamp);
    }
    {
        auto cls = make_class(menu, "MLocale");
        static_fn(*cls, "get", [r](Vm&, const Value&, Args) { return text(r->language()); });
        static_fn(*cls, "set", [](Vm&, const Value&, Args) { return Value{}; });
        static_fn(*cls, "isPal", [r](Vm&, const Value&, Args) { return number(r->region() == "uk"); });
    }

    // ---- MUnit, MUtility: numbers as text in the player's units.
    {
        auto cls = make_class(menu, "MUnit");
        auto miles = [s] { return s->option_text("unit_velocity") == "MPH"; };
        static_fn(*cls, "GetUnitOfVelocity", [s](Vm&, const Value&, Args) { return text(s->velocity_unit().name); });
        static_fn(*cls, "GetVelocityForDisplay", [s](Vm&, const Value&, Args a) { return Value::number(arg_number(a, 0) * s->velocity_unit().factor); });
        static_fn(*cls, "GetVelocityString", [s](Vm&, const Value&, Args a) {
            char b[32];
            std::snprintf(b, sizeof b, "%d", int(std::lround(arg_number(a, 0) * s->velocity_unit().factor)));
            return text(b);
        });
        static_fn(*cls, "GetUnitOfPower", [s](Vm&, const Value&, Args) { return text(s->power_unit().name); });
        static_fn(*cls, "GetPowerForDisplay", [s](Vm&, const Value&, Args a) { return number(s32(std::lround(arg_number(a, 0) * s->power_unit().factor))); });
        static_fn(*cls, "GetUnitOfTorque", [s](Vm&, const Value&, Args) { return text(s->torque_unit().name); });
        static_fn(*cls, "GetTorqueForDisplay", [s](Vm&, const Value&, Args a) { return Value::number(arg_number(a, 0) * s->torque_unit().factor); });
        static_fn(*cls, "GetUnitOfMass", [miles](Vm&, const Value&, Args) { return text(miles() ? "lbs" : "kg"); });
        static_fn(*cls, "GetCourseLengthString", [miles](Vm&, const Value&, Args a) {
            char b[32];
            const float m = arg_number(a, 0);
            // 0x1AEE18: hundredths of the unit rounded, "%.2t%s" with "miles" or "km".
            const int v = int(m * (miles() ? 0.000621371f : 0.001f) * 100.0f + 0.5f);
            std::snprintf(b, sizeof b, "%d.%02d%s", v / 100, v % 100, miles() ? "miles" : "km");
            return text(b);
        });
        static_fn(*cls, "GetCourseHeightString", [miles](Vm&, const Value&, Args a) {
            char b[32];
            const float m = arg_number(a, 0);
            // 0x1AEFC0: tenths of the unit rounded, "%.1t%s" with "ft" or "m".
            const int v = int(m * (miles() ? 3.28084f : 1.0f) * 10.0f + 0.5f);
            std::snprintf(b, sizeof b, "%d.%d%s", v / 10, v % 10, miles() ? "ft" : "m");
            return text(b);
        });
        static_fn(*cls, "SetUnitSystemByLanguage", [](Vm&, const Value&, Args) { return Value{}; });
        // By the language (0x48EE00): the year first for Japanese, Korean and Taiwanese, and for Simplified Chinese (0x48E6A0 in
        // SCCS-60002, the one program with that language).
        static_fn(*cls, "IsCalendarTypeDayFirst", [r](Vm&, const Value&, Args) {
            const std::string l = r->language();
            return number(!(l == "JP" || l == "KR" || l == "TW" || l == "CN"));
        });
    }
    {
        auto cls = make_class(menu, "MUtility");
        // The money: "--" for nothing, else with commas (0x42E6B8); a time in ms (0x42E478).
        static_fn(*cls, "GetMoneyString", [r](Vm&, const Value&, Args a) {
            return text(money_text(a.empty() ? 0 : a[0].kind == Kind::Int ? s64(a[0].i) : s64(a[0].as_float()), money_factor(*r)));
        });
        static_fn(*cls, "GetTimeString", [](Vm&, const Value&, Args a) { return text(time_text(u32(arg_int(a, 0, s32(kNoTime))))); });
        static_fn(*cls, "GetFormatString", [](Vm& vm, const Value&, Args a) {
            if (a.empty()) return text("");
            return vm.call(vm.attribute(a[0], "format"), a.subspan(1));
        });
        static_fn(*cls, "GetPriceMagnification", [r](Vm&, const Value&, Args) { return number(s32(money_factor(*r))); });
    }
    {
        // MRandom (0x2CB888): GetValue(lo, hi) from the program's generator (its state starts at
        // 0x12345678): a draw x (float)(hi - lo) (0x579398) + (float)lo, truncated; GetValue(lo, hi,
        // seed) one draw of a generator seeded so: ((float)hi - (float)lo) x the draw + (float)lo
        // (0x5792E8, 0x5792F0). In the EE's arithmetic.
        auto cls = make_class(menu, "MRandom");
        GameNatives* global = n.get();
        auto roll = [global](Vm&, const Value&, Args a) {
            if (a.size() < 2) return Value{};
            using gt3r::ee::int_to_f;
            const s32 lo = arg_int(a, 0), hi = arg_int(a, 1);
            if (a.size() > 2) {
                ProgramRandom own{u32(arg_int(a, 2))};
                const sim::F d(own.next01());
                return number(gt3r::ee::to_int((int_to_f(hi) - int_to_f(lo)) * d + int_to_f(lo)));
            }
            const sim::F d(global->random.next01());
            return number(gt3r::ee::to_int(d * int_to_f(hi - lo) + int_to_f(lo)));
        };
        static_fn(*cls, "GetValue", roll);
        cls->construct = [roll](Vm&, Args) {
            auto o = std::make_shared<Object>("MRandom");
            o->method("getValue", roll);
            return object_value(o);
        };
    }
    // ---- MMemoryCardManager
    {
        auto cls = make_class(menu, "MMemoryCardManager");
        cls->construct = [n](Vm&, Args a) { return n->make_card_manager(a); };
        static_fn(*cls, "setExistValidGameData", [s](Vm&, const Value&, Args a) {
            s->valid_game_data = a.empty() || a[0].truthy();
            return Value{};
        });
        static_fn(*cls, "getExistValidGameData", [s](Vm&, const Value&, Args) { return number(s->valid_game_data); });
        install_photo_lists(*n, menu);
        static_fn(*cls, "getPrintList", [n](Vm&, const Value&, Args) { return n->photo_print_list; });
        static_fn(*cls, "setAction", [s](Vm&, const Value&, Args a) {
            s->card_action = arg_int(a, 0);
            return Value{};
        });
        static_fn(*cls, "getAction", [s](Vm&, const Value&, Args) { return number(s->card_action); });
    }

    // ---- The car database: MCarData, MCourseData, MDatabase, MCarGarage
    {
        auto cls = make_class(menu, "MCarData");
        std::shared_ptr<Database> d = n->database;
        Runtime::Config cfg = n->config;
        auto car = [d, n](const std::string& label) {
            d->get(n->config);
            return d->car(label);
        };
        static_fn(*cls, "IsExist", [car](Vm&, const Value&, Args a) { return number(car(arg_text(a, 0)) != nullptr); });
        static_fn(*cls, "GetCarLabel", [](Vm&, const Value&, Args a) { return a.empty() ? text("") : text(a[0].to_string()); });
        static_fn(*cls, "GetCarLabelCount", [d, n](Vm&, const Value&, Args) {
            d->get(n->config);
            return number(s32(d->cars.size()));
        });
        static_fn(*cls, "GetCarLabelByIndex", [d, n](Vm&, const Value&, Args a) {
            d->get(n->config);
            const s32 i = arg_int(a, 0, -1);
            return text(i >= 0 && size_t(i) < d->cars.size() ? d->cars[size_t(i)].label : std::string());
        });
        auto name = [car](Vm&, const Value&, Args a) {
            const db::CarEntry* e = car(arg_text(a, 0));
            return text(e ? e->name : arg_text(a, 0));
        };
        static_fn(*cls, "GetCarName", name);
        static_fn(*cls, "GetShortCarName", name);
        (void)cfg;
        // The car table's columns as the program's own accessors read them (0x448868 on):
        // +0x08 u32 price, +0x0C s16 model year, +0x0E country, +0x0F maker, +0x10 tuner,
        // +0x11 category (0 to 99; from 100 a car not shown in the lists), +0x12 flags (bit 0
        // not for sale, bit 2 not in races, bit 5 a test car), +0x14 the open-top kind.
        auto row = [d, n](Args a) {
            d->get(n->config);
            return d->car_row(arg_text(a, 0));
        };
        auto byte_at = [row](size_t at) { return [row, at](Vm&, const Value&, Args a) {
            const ByteSpan r = row(a);
            return number(r.size() > at ? r[at] : 0);
        }; };
        auto flag = [row](int bit) { return [row, bit](Vm&, const Value&, Args a) {
            const ByteSpan r = row(a);
            return number(r.size() > 0x12 ? (r[0x12] >> bit) & 1 : 0);
        }; };
        auto named = [row, d](size_t at, std::map<int, std::string> ProgramTables::*list, const char* none, int modulo) {
            return [row, d, at, list, none, modulo](Vm&, const Value&, Args a) {
                const ByteSpan r = row(a);
                if (r.size() <= at) return text(none);
                const std::map<int, std::string>& names = d->names.*list;
                const auto it = names.find(modulo ? r[at] % modulo : r[at]);
                return text(it == names.end() ? none : it->second);
            };
        };
        static_fn(*cls, "GetPrice", [row](Vm&, const Value&, Args a) {
            const ByteSpan r = row(a);
            return number(r.size() >= 0x0C ? s32(u32(r[8]) | u32(r[9]) << 8 | u32(r[10]) << 16 | u32(r[11]) << 24) : 0);
        });
        static_fn(*cls, "GetModelYear", [row](Vm&, const Value&, Args a) {
            const ByteSpan r = row(a);
            return number(r.size() >= 0x0E ? s16(u16(r[0x0C]) | u16(r[0x0D]) << 8) : 0);
        });
        static_fn(*cls, "GetMaker", named(0x0F, &ProgramTables::makers, "none", 0));
        static_fn(*cls, "GetTuner", named(0x10, &ProgramTables::tuners, "none", 0));
        static_fn(*cls, "GetCountry", named(0x0E, &ProgramTables::countries, "none", 0));
        static_fn(*cls, "GetCategory", named(0x11, &ProgramTables::categories, "no categorised", 100));
        static_fn(*cls, "GetCarLogoName", named(0x10, &ProgramTables::tuners, "none", 0));
        static_fn(*cls, "IsStrange", [row](Vm&, const Value&, Args a) {
            const ByteSpan r = row(a);
            return number(r.size() > 0x11 && r[0x11] >= 100);
        });
        static_fn(*cls, "GetOpenModelType", byte_at(0x14));
        static_fn(*cls, "NotForSell", flag(0));
        static_fn(*cls, "RaceForbidden", flag(2));
        static_fn(*cls, "IsTestCar", flag(5));
        // The car's row of ARCADEINFO_NORMAL: eight entries of {u32 row, u32 table} and a byte. The three
        // natives read it through 0x448AD0 (the car's label as a GENERIC_CAR or ENEMY_CARS row, 0x447BB8, its
        // row copied with the byte +0x40 moved ahead of entries 6 and 7, 0x448B48); a car without a row answers
        // 0 (IsTireNormal, IsDirtRunnable) or nothing (GetRaceCode).
        // GetRaceCode(car, kind, level) (0x12E150): entry `level` on a dry course (kind 0), 3 + `level` on any
        // other; the level 0 when not given, 2 when 3 or more; a race through RACE's label (0x4470E8, 0x447280).
        // IsTireNormal (0x12E388): the byte +0x40 not 0. IsDirtRunnable (0x12E498): entry 6 (the dirt race's
        // ENEMY_CARS row) not all 0xFF.
        auto arcade = [d, n](Args a) -> ByteSpan {
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("ARCADEINFO_NORMAL") : nullptr;
            const db::Table* table = db ? db->table("ARCADEINFO_NORMAL") : nullptr;
            const std::optional<u32> id = labels && !a.empty() ? labels->id(arg_text(a, 0)) : std::nullopt;
            return table && id ? table->row(*id) : ByteSpan{};
        };
        auto entry = [](ByteSpan r, size_t i) -> s32 {
            return r.size() >= i * 8 + 4 ? s32(u32(r[i * 8]) | u32(r[i * 8 + 1]) << 8 | u32(r[i * 8 + 2]) << 16 | u32(r[i * 8 + 3]) << 24) : -1;
        };
        static_fn(*cls, "IsTireNormal", [arcade](Vm&, const Value&, Args a) {
            const ByteSpan r = arcade(a);
            return number(r.size() > 0x40 && r[0x40] != 0);
        });
        static_fn(*cls, "IsDirtRunnable", [arcade, entry](Vm&, const Value&, Args a) {
            const ByteSpan r = arcade(a);
            return number(r.size() >= 0x38 && !std::all_of(r.begin() + 0x30, r.begin() + 0x38, [](u8 b) { return b == 0xFF; }));
        });
        static_fn(*cls, "GetRaceCode", [arcade, entry, d](Vm&, const Value&, Args a) {
            if (a.size() < 2) return Value{};
            const ByteSpan r = arcade(a);
            const s32 type = arg_int(a, 1);
            s32 level = a.size() > 2 ? (a[2].kind == Kind::String ? s32(std::strtol(a[2].as_string().c_str(), nullptr, 0)) : arg_int(a, 2)) : 0;
            level = std::clamp(level, 0, 2); // ❓ below 0 the program reads before the row's entries; no script passes one
            const s32 id = entry(r, size_t(type == 0 ? level : 3 + level));
            const db::Labels* races = d->db && id != -1 ? d->db->labels("RACE") : nullptr;
            const std::string* label = races ? races->label(u32(id)) : nullptr;
            return label ? text(*label) : Value{};
        });
        static_fn(*cls, "GetCarNumericCode", [d, n](Vm&, const Value&, Args a) {
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("GENERIC_CAR") : nullptr;
            const std::optional<u32> id = labels ? labels->id(arg_text(a, 0)) : std::nullopt;
            return number(id ? s32(*id) : -1);
        });
        static_fn(*cls, "GetCarNameByNumericCode", [d, n](Vm&, const Value&, Args a) {
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("GENERIC_CAR") : nullptr;
            const std::string* label = labels ? labels->label(u32(arg_int(a, 0, -1))) : nullptr;
            return text(label ? *label : std::string());
        });
        static_fn(*cls, "GetSellPrice", [row](Vm&, const Value&, Args a) {
            const ByteSpan r = row(a);
            return number(r.size() >= 0x0C ? s32((u32(r[8]) | u32(r[9]) << 8 | u32(r[10]) << 16 | u32(r[11]) << 24) / 4) : 0);
        });
        // The car's dirt and snow versions: the label of its ARCADEINFO_NORMAL row's entry 6 (GetDirtCarCode 0x12F8B8) or 7
        // (GetSnowCarCode 0x12FBB0), ENEMY_CARS rows (0x447CA0); the car itself without a row or a label. ShiftCarCode(car,
        // course) (0x12F3E0): on a course of surface 2 (dirt) the first, 3 (snow) the second, else the car (COURSE +0x10,
        // 0x447F48; a course without a row as 0). On the US disc the rows differ from the cars' own parts in the tires (all
        // 1,112), the race's own (sim/race_tires.h) on those courses, and three cars in one more part each (mtr_gmv_04 the
        // steering, trd_celica_sportm_00 the muffler, pikespeak_quattro_03 the TCS); none names settings.
        auto version = [arcade, d](Args a, size_t which) -> Value {
            if (a.empty()) return Value{};
            const std::string car = a[0].to_string();
            const ByteSpan r = arcade(a);
            const db::Labels* enemies = d->db ? d->db->labels("ENEMY_CARS") : nullptr;
            const u32 id = r.size() >= which * 8 + 4 ? r32(r, which * 8) : 0xFFFFFFFFu;
            const std::string* label = enemies && id != 0xFFFFFFFFu ? enemies->label(id) : nullptr;
            return text(label ? *label : car);
        };
        static_fn(*cls, "GetDirtCarCode", [version](Vm&, const Value&, Args a) { return version(a, 6); });
        static_fn(*cls, "GetSnowCarCode", [version](Vm&, const Value&, Args a) { return version(a, 7); });
        static_fn(*cls, "ShiftCarCode", [version, d, n](Vm&, const Value&, Args a) {
            if (a.size() < 2) return Value{};
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("COURSE") : nullptr;
            const db::Table* table = db ? db->table("COURSE") : nullptr;
            const std::optional<u32> id = labels ? labels->id(arg_text(a, 1)) : std::nullopt;
            const ByteSpan row = table && id ? table->row(*id) : ByteSpan{};
            const u8 surface = row.size() > 0x10 ? row[0x10] : 0;
            return surface == 2 || surface == 3 ? version(a, surface == 2 ? 6 : 7) : text(a[0].to_string());
        });
        // GetDescriptionID(car) (0x12FEA8): the number of the car's description, its name row's last word (CAR_NAME_<language>
        // +0x0C: the same in every language's table; 0 for a car with none); 0 for a car the database does not have.
        static_fn(*cls, "GetDescriptionID", [d, n](Vm&, const Value&, Args a) {
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("GENERIC_CAR") : nullptr;
            const db::Table* names = db ? db->table("CAR_NAME_" + d->language) : nullptr;
            const std::optional<u32> id = labels && names ? labels->id(arg_text(a, 0)) : std::nullopt;
            const ByteSpan row = id ? names->row(*id) : ByteSpan{};
            return number(row.size() >= 16 ? s32(r32(row, 12)) : 0);
        });
        // PickUpEnemyCars(car, list, offset, range, count, dirt) (0x1308C8; game_opponents.h): [[car, paint], ...].
        GameNatives* np = n.get();
        static_fn(*cls, "PickUpEnemyCars", [d, np](Vm&, const Value&, Args a) {
            if (a.size() < 2) return Value{};
            CarHandle* player = car_handle(a[0]);
            if (!d->get(np->config) || !player) return Value::array({});
            opponents::PickInput in;
            in.player_label = player->label;
            const ByteSpan row = d->car_row(player->label);
            in.player_category = row.size() > 0x11 ? row[0x11] : 0;
            sim::Equipment eq;
            std::memcpy(eq.bytes.data(), player->record().active(), sim::Equipment::kSize);
            const sim::Showroom* sr = d->showroom();
            const std::optional<sim::ShowroomFigures> own = sr ? sr->figures(eq) : std::nullopt;
            in.player_score = own ? own->evaluation : opponents::F::raw(0);
            if (const std::vector<Value>* items = a[1].items())
                for (const Value& v : *items) in.list.push_back(v.to_string());
            in.offset = opponents::F(arg_number(a, 2, 0.0f));
            in.range = a.size() > 3 ? opponents::F(arg_number(a, 3)) : opponents::F::raw(0x3B03126E); // 0.002
            in.count = a.size() > 4 ? arg_int(a, 4) : 5;
            in.dirt = a.size() > 5 && arg_int(a, 5) != 0;
            in.category = [d](const std::string& label, int& c) {
                const ByteSpan r = d->car_row(label);
                if (r.size() <= 0x11) return false;
                c = r[0x11];
                return true;
            };
            in.score = [d](const std::string& label) {
                const std::optional<sim::ShowroomFigures> f = d->stock_showroom(label);
                return f ? f->evaluation : opponents::F::raw(0);
            };
            // The car's ARCADEINFO_NORMAL row by its GENERIC_CAR id (0x448AD0 -> 0x448B48): entry 6, the dirt race.
            in.dirt_race = [d](const std::string& label) {
                const db::Labels* labels = d->db->labels("GENERIC_CAR");
                const db::Table* table = d->db->table("ARCADEINFO_NORMAL");
                const std::optional<u32> id = labels ? labels->id(label) : std::nullopt;
                const ByteSpan r = table && id ? table->row(*id) : ByteSpan{};
                if (r.size() < 0x38) return -1;
                for (size_t i = 0x30; i < 0x38; ++i)
                    if (r[i] != 0xFF) return 1;
                return 0;
            };
            // getColorNum (0x445828): the paints, less the last when the car's row hides it.
            in.paints = [d](const std::string& label) {
                const ByteSpan r = d->car_row(label);
                return int(d->spec(label).paints.size()) - (r.size() > 0x12 && (r[0x12] & 2) ? 1 : 0);
            };
            std::vector<Value> out;
            for (const opponents::Pick& p : opponents::pick(in, np->random)) out.push_back(Value::array({text(p.car), number(p.paint)}));
            return Value::array(std::move(out));
        });
    }
    // MCourseData: a course's row of the COURSE table by its label. The program reads the same
    // row (0x1B2F10, 0x1B3030): +0x10 the surface (0 dry, 1 wet, 2 dirt, 3 snow), +0x11 the most
    // cars it takes.
    {
        auto cls = make_class(menu, "MCourseData");
        std::shared_ptr<Database> d = n->database;
        auto row = [d, n](const std::string& label) -> ByteSpan {
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("COURSE") : nullptr;
            const db::Table* table = db ? db->table("COURSE") : nullptr;
            const std::optional<u32> id = labels ? labels->id(label) : std::nullopt;
            return table && id ? table->row(*id) : ByteSpan{};
        };
        static_fn(*cls, "GetMaxCarNum", [row](Vm&, const Value&, Args a) {
            const ByteSpan r = row(arg_text(a, 0));
            return number(r.size() > 0x11 ? r[0x11] : 0);
        });
        static_fn(*cls, "GetType", [row](Vm&, const Value&, Args a) {
            const ByteSpan r = row(arg_text(a, 0));
            static const char* const kinds[] = {"dry", "wet", "dirt", "snow"};
            return text(r.size() > 0x10 && r[0x10] < 4 ? kinds[r[0x10]] : "unknown");
        });
        // GetAttrString (0x1B3320): the course's attribute text, a string of UnistrDB by the row's +0x08
        // (0x447F08); its first character '1' a rolling start (Arcade's script reads it): "1ff0" Tsukuba, "0000"
        // Grand Canyon.
        static_fn(*cls, "GetAttrString", [row, d, n](Vm&, const Value&, Args a) {
            const ByteSpan r = row(arg_text(a, 0));
            db::SpecDb* db = d->get(n->config);
            const db::Strings* units = db ? db->strings("UnistrDB") : nullptr;
            if (r.size() < 0x0C || !units) return text("");
            return text(units->at(u32(r[8]) | u32(r[9]) << 8 | u32(r[10]) << 16 | u32(r[11]) << 24));
        });
        static_fn(*cls, "GetID", [d, n](Vm&, const Value&, Args a) {
            db::SpecDb* db = d->get(n->config);
            const db::Labels* labels = db ? db->labels("COURSE") : nullptr;
            const std::optional<u32> id = labels ? labels->id(arg_text(a, 0)) : std::nullopt;
            return number(id ? s32(*id) : -1);
        });
    }
    install_car_class(*n, menu);
    {
        auto cls = make_class(menu, "MDatabase");
        std::shared_ptr<Database> d = n->database;
        static_fn(*cls, "getCarLabelCount", [d, n](Vm&, const Value&, Args) {
            d->get(n->config);
            return number(s32(d->cars.size()));
        });
        static_fn(*cls, "getCarLabelByIndex", [d, n](Vm&, const Value&, Args a) {
            d->get(n->config);
            const s32 i = arg_int(a, 0, -1);
            return text(i >= 0 && size_t(i) < d->cars.size() ? d->cars[size_t(i)].label : std::string());
        });
        static_fn(*cls, "getCourseLabelCount", [d, n](Vm&, const Value&, Args) {
            d->get(n->config);
            return number(s32(d->courses.size()));
        });
        static_fn(*cls, "getCourseLabelByIndex", [d, n](Vm&, const Value&, Args a) {
            d->get(n->config);
            const s32 i = arg_int(a, 0, -1);
            return text(i >= 0 && size_t(i) < d->courses.size() ? d->courses[size_t(i)].label : std::string());
        });
    }

    install_race_classes(*n, menu);

    // Array(n): an array of n empty places.
    rt.vm().root()->define("Array", Vm::native("Array", [](Vm&, const Value&, Args a) {
        return Value::array(std::vector<Value>(size_t(std::clamp(arg_int(a, 0), 0, 1 << 20))));
    }));
    // What the configuration sets and the program's memory tools read.
    for (const char* name : {"MemoryDebug_address", "MemoryDebug_size", "MemoryDebug_count"})
        if (!rt.vm().root()->find(name)) rt.vm().root()->define(name, number(0));
    menu.define("Version", number(0));

    // ---- small ones
    {
        auto cls = make_class(menu, "MColorObject");
        cls->construct = [](Vm&, Args a) {
            auto c = std::make_shared<Object>("MColorObject");
            c->set("r", a.size() > 0 ? a[0] : Value::number(1)), c->set("g", a.size() > 1 ? a[1] : Value::number(1));
            c->set("b", a.size() > 2 ? a[2] : Value::number(1)), c->set("a", a.size() > 3 ? a[3] : Value::number(1));
            return object_value(c);
        };
        // interpolate(a, b, t) (0x2039E0): a x t + b x (1 - t), each part.
        static_fn(*cls, "interpolate", [](Vm& vm, const Value&, Args a) {
            if (a.size() < 3) return Value{};
            const float t = arg_number(a, 2);
            auto c = std::make_shared<Object>("MColorObject");
            for (const char* part : {"r", "g", "b", "a"})
                c->set(part, Value::number(vm.attribute(a[0], part).as_float() * t + vm.attribute(a[1], part).as_float() * (1 - t)));
            return object_value(c);
        });
    }
    make_class(menu, "MProgress")->construct = [](Vm&, Args) {
        auto p = std::make_shared<Object>("MProgress");
        p->set("value", Value::number(0));
        return object_value(p);
    };
    // The USB camera (EyeToy). Gran Turismo mode's USA dealers page asks it whether it is `connected` and offers the Nike
    // dealer when it is (NationRoot's onInitialize); the dealer's check_camera asks the same, then opens the T-shirt page,
    // EyetoyRoot, which gives the Nike One 2022 once its recognizer sees the GT T-shirt (step_eyetoy_face). The camera here
    // is always connected and sees the shirt, so the car is there for every player through the game's own pages.
    make_class(menu, "MEyetoy")->construct = [](Vm&, Args) { return object_value(make_camera()); };
    // The T-shirt recognizer (EyetoyRoot's `gtshirt`, the camera face's `processor`): the page sets its thresholds and turns
    // `recognizing` on once the page is up.
    make_class(menu, "MGTShirt")->construct = [](Vm&, Args) {
        auto p = std::make_shared<Object>("MGTShirt");
        p->set("recognizing", Value::integer(0));
        p->set("threshold", Value::integer(0));
        p->set("threshold_pattern_base", Value::number(0));
        return object_value(p);
    };
    // A pack of texts (MGpb, 0x29DBA8): MGpb(path) and load(path) read description/<language>/<language>_description.gpb
    // (Gran Turismo mode's onLoad), unload() lets it go, get(name) is an entry's text ("%08d" of the car's description
    // number) or nil when there is none or it is empty (0x29D9D0).
    make_class(menu, "MGpb")->construct = [r = &rt](Vm&, Args a) {
        struct Pack {
            Bytes file;
            std::optional<ImagePack> pack;
        };
        auto pack = std::make_shared<Pack>();
        auto load = [r, pack](const std::string& path) {
            pack->pack.reset();
            pack->file.clear();
            std::optional<Bytes> f = path.empty() ? std::nullopt : r->reader()(path);
            if (!f || !ImagePack::is_pack(*f)) return;
            pack->file = std::move(*f);
            try {
                pack->pack = ImagePack::parse(pack->file);
            } catch (const FormatError&) {
                pack->file.clear();
            }
        };
        if (!a.empty()) load(a[0].to_string());
        auto p = std::make_shared<Object>("MGpb");
        p->method("load", [load](Vm&, const Value&, Args a) { return load(arg_text(a, 0)), Value{}; });
        p->method("unload", [pack](Vm&, const Value&, Args) { return pack->pack.reset(), pack->file.clear(), Value{}; });
        p->method("get", [pack](Vm&, const Value&, Args a) {
            const ImagePack::Entry* e = pack->pack ? pack->pack->find(arg_text(a, 0)) : nullptr;
            std::string s;
            try {
                if (e) s = pack->pack->text(*e);
            } catch (const FormatError&) {
            }
            return s.empty() ? Value{} : text(s);
        });
        return object_value(p);
    };
}

std::shared_ptr<Object> make_camera() {
    auto p = std::make_shared<Object>("MEyetoy");
    p->set("connected", Value::integer(1));
    for (const char* attribute : {"mirror", "led_on", "led_off"}) p->set(attribute, Value::integer(0));
    for (const char* nothing : {"initialize", "start_camera", "update_camera", "stop_camera", "finalize"})
        p->method(nothing, [](Vm&, const Value&, Args) { return Value{}; });
    return p;
}

void step_eyetoy_face(Runtime& rt, LiveWidget& face) {
    const Value processor = rt.vm().attribute(widget_value(face.self()), "processor");
    const std::shared_ptr<Object> shirt = processor.as<Object>();
    if (!shirt || shirt->label != "MGTShirt" || !shirt->get("recognizing").truthy()) return;
    rt.call_now(face, "onGTShirtRecognized", {rt.context(), face.get("x"), face.get("y"), face.get("w"), face.get("h")});
}

} // namespace gt4r::menu
