// The saved game: the scrambling of its files, the game data's blocks written and read back, a
// card folder saved, loaded and checked (save/).

#include "test_framework.h"

#include "gt4r/menu/game_settings.h"
#include "gt4r/save/card_image.h"
#include "gt4r/save/codec.h"
#include "gt4r/save/game_data.h"
#include "gt4r/save/memory_card.h"
#include "gt4r/save/prologue_data.h"
#include "gt4r/save/save_edit.h"

#include "formats/ps2/memcard.h"

#include <cstring>
#include <filesystem>
#include <fstream>

using namespace gt4r;

namespace {

// Made-up codes: a label "car7" is row 7 of table 0, "course3" row 3 of table 0x22.
save::Codes made_up_codes() {
    return {[](u32 table, const std::string& label) -> u64 {
                const size_t digits = label.find_first_of("0123456789");
                if (digits == std::string::npos) return ~u64(0);
                const std::string kind = label.substr(0, digits);
                if ((table == 0 && kind == "car") || (table == 0x22 && kind == "course") || (table == 29 && kind == "wheel"))
                    return u64(table) << 32 | u64(std::stoul(label.substr(digits)));
                return ~u64(0);
            },
            [](u64 code) -> std::string {
                const u32 table = u32(code >> 32);
                if (code == ~u64(0)) return {};
                return (table == 0 ? "car" : table == 0x22 ? "course" : table == 29 ? "wheel" : "x") + std::to_string(u32(code));
            }};
}

menu::GameState a_game() {
    menu::GameState s;
    s.username = "Driver", s.money = 1'234'567, s.score = 42, s.total_prize_money = 98'000, s.total_prize_cars = 3;
    s.rank_counts = {1, 5, 4, 3, 2, 1, 0};
    for (int i = 0; i < 9; ++i) {
        menu::DayEvent e;
        e.type = u8(i % 9), e.b1 = u8(i), e.word = u32(60'000 + i), e.code = u64(0x23) << 32 | u32(100 + i);
        s.put_day(e);
    }
    menu::GarageEntry a, b;
    a.car = "car12", a.paint = 3, a.power = 28'000, a.weight = 1'180, a.day = s.today, a.odometer = 15'000, a.ride_rank = 0;
    a.record.emplace();
    a.record->set_odometer(123'456), a.record->set_active_sheet(1), a.record->set_owned(17, true), a.record->sheet(2)[0x12F] = 7;
    b.car = "car40", b.paint = 1, b.day = s.today - 3, b.ride_rank = 0x3FF;
    s.add_car(a), s.add_car(b);
    s.garage[1].used = false; // sold: the place keeps its car
    s.riding_car = 0, s.garage_key = 0xC0FFEE11, s.garage_serial = 5;
    s.race_units[10] = 0x00051231;
    s.available_cars = {"car12", "car3"}, s.available_courses = {"course9"};
    s.favorite_cars = {"car40", "car12"};
    s.presents[3] = 0x80000001;
    s.suspended_racecode = "pr_gtworld_1000", s.suspended = 1, s.suspended_session = 2;
    s.options["race_laps"] = s32(5), s.options["game_zone"] = std::string("US");
    s.license_record[0x2C * 2] = 0x12;
    return s;
}

} // namespace

// The pieces of the scrambling: the standard CRC-32 and Mersenne Twister, the generator's
// floats, the round trips.
TEST(save_codec_pieces) {
    const char* digits = "123456789";
    CHECK(save::crc32(ByteSpan(reinterpret_cast<const u8*>(digits), 9)) == 0xCBF43926u);
    save::Mt19937 mt(5489);
    CHECK(mt.next() == 3499211612u && mt.next() == 581869302u);
    // below(n): the draw's top 24 significant bits as a fraction of 2^32, times n.
    save::Mt19937 a(1), b(1);
    for (int i = 0; i < 100; ++i) {
        const u32 v = a.next();
        int bits = 32;
        while (bits && !(v >> (bits - 1))) --bits;
        const u64 top = bits > 24 ? (u64(v) >> (bits - 24)) << (bits - 24) : v;
        CHECK(b.below(1000) == u32(top * 1000 >> 32));
    }
    // ... on the EE's multiplier: a product just above a whole number can come out one below it (the program's j of the bit
    // shuffle, read from the program run in the interpreter, for the seed `key + slot` of a garage slot and the draw for bit i).
    struct Draw {
        u32 seed, i, j;
    };
    for (const Draw& d : {Draw{0xE9E064EBu + 422, 7158, 4280}, Draw{0xBFA8DE34u + 173, 5364, 4206}, Draw{0x0FA3A624u + 201, 6308, 3256}}) {
        save::Mt19937 m(d.seed);
        u32 j = 0;
        for (u32 i = 0x500 * 8 - 1; i >= d.i; --i) j = m.below(i + 1);
        CHECK(j == d.j);
    }
    // A slot shuffled on the exact product (as an emulator without the EE's multiplier writes it) still reads, the other way.
    {
        Bytes record(0x4B8);
        for (size_t i = 0; i < record.size(); ++i) record[i] = u8(i * 13 + 1);
        const u32 key = 0xE9E064EB, slot = 422;
        Bytes coded = save::encode_slot(ByteSpan(record.data(), record.size()), key, slot, 0x751C9383);
        Bytes other = coded;
        save::unshuffle_bits(other.data(), other.size(), key + slot);
        save::shuffle_bits(other.data(), other.size(), key + slot, save::Product::Exact);
        CHECK(other != coded);
        for (const Bytes* b : {&coded, &other}) {
            const std::optional<Bytes> back = save::decode_slot(ByteSpan(b->data(), b->size()), key, slot);
            CHECK(back && std::memcmp(back->data(), record.data(), record.size()) == 0);
        }
    }
    save::Lcg lcg(0);
    CHECK(lcg.next() == (17u ^ (17u << 16)));
    // A file of a payload and back; one bit changed fails the CRC.
    Bytes payload(1000);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = u8(i * 7 + 3);
    const Bytes file = save::scramble(payload, 0, 0x12345678);
    CHECK(file.size() == 0x400 && std::memcmp(file.data() + 8, payload.data(), 16) != 0);
    const std::optional<Bytes> back = save::unscramble(file, 0);
    CHECK(back && back->size() == 0x3F8 && std::memcmp(back->data(), payload.data(), payload.size()) == 0);
    Bytes broken = file;
    broken[100] ^= 1;
    CHECK(!save::unscramble(broken, 0));
    CHECK(!save::unscramble(file, 1)); // another key
    // The garage file's header and a slot.
    u8 h[0x40] = {};
    for (int i = 0; i < 0x40; ++i) h[i] = u8(i * 3);
    u8 plain[0x40];
    std::memcpy(plain, h, 0x40);
    save::encode_header(h, 0xABCD1234);
    CHECK(std::memcmp(h, plain, 0x40) != 0);
    save::decode_header(h, 0xABCD1234);
    CHECK(std::memcmp(h, plain, 0x40) == 0);
    Bytes record(0x4B8);
    for (size_t i = 0; i < record.size(); ++i) record[i] = u8(i);
    const Bytes slot = save::encode_slot(record, 0xABCD1234, 7, 0x55AA);
    const std::optional<Bytes> rec = save::decode_slot(slot, 0xABCD1234, 7);
    CHECK(slot.size() == 0x500 && rec && std::memcmp(rec->data(), record.data(), record.size()) == 0);
    CHECK(!save::decode_slot(slot, 0xABCD1234, 8)); // another slot's shuffle
}

// The game data: a new game's payload is valid; a game written and read back is the same game.
TEST(save_game_data_round_trip) {
    const save::Codes codes = made_up_codes();
    const Bytes fresh = save::write_game(menu::GameState(), codes);
    CHECK(fresh.size() == save::kPayloadSize && save::valid_game(fresh));
    // The new game's blocks: today 2005-04-02, no car, the rankings empty.
    CHECK(fresh[0xB8D4] == 0xD6 && fresh[0xB8D5] == 0x6F && fresh[0xB8D6] == 0x25);
    CHECK(fresh[0xB8E0] == 0xFF && fresh[0xB8F8] == 0xFF && fresh[0xB8F9] == 0x03);
    CHECK(fresh[0x26BA8] == 15 && fresh[0x26BA9] == '-');
    const menu::GameState s = a_game();
    const Bytes payload = save::write_game(s, codes);
    CHECK(save::valid_game(payload));
    menu::GameState t;
    std::vector<int> wanted;
    CHECK(save::read_game(payload, t, codes, &wanted));
    CHECK(t.username == "Driver" && t.score == 42 && t.total_prize_money == 98'000 && t.total_prize_cars == 3 && t.rank_counts == s.rank_counts);
    CHECK(t.today == s.today && t.diary.size() == 9 && t.diary[4].b1 == 4 && t.diary[8].code == s.diary[8].code && t.diary[3].word == 60'003);
    CHECK(t.garage.size() == 2 && t.garage[0].car == "car12" && t.garage[0].paint == 3 && t.garage[0].power == 28'000 && t.garage[0].weight == 1'180);
    CHECK(t.garage[0].day == s.today && t.garage[0].odometer == 15'000 && t.garage[0].ride_rank == 0 && t.garage[0].used);
    CHECK(!t.garage[1].used && t.garage[1].car == "car40" && t.garage[1].day == s.today - 3 && !t.garage[1].record && wanted.empty());
    // The car driven's record is in the game data.
    CHECK(t.riding_car == 0 && t.garage[0].record && t.garage[0].record->odometer() == 123'456 && t.garage[0].record->active_sheet() == 1);
    CHECK(t.garage[0].record->owned(17) && !t.garage[0].record->owned(18) && t.garage[0].record->sheet(2)[0x12F] == 7);
    CHECK(t.garage_key == 0xC0FFEE11 && t.garage_serial == 5 && t.race_units[10] == 0x00051231 && t.race_units[11] == 0xFFF0);
    CHECK(t.available_cars == s.available_cars && t.available_courses == s.available_courses && t.favorite_cars == s.favorite_cars);
    CHECK(t.presents[3] == 0x80000001 && t.suspended_racecode == "pr_gtworld_1000" && t.suspended == 1 && t.suspended_session == 2);
    CHECK(t.option_int("race_laps") == 5 && t.option_text("game_zone") == "US" && t.license_record[0x58] == 0x12);
    // Written again it is the same bytes.
    CHECK(save::write_game(t, codes) == payload);
    // A championship left after two of its five races: its entrants and their points come back.
    menu::GameState c = s;
    c.series = {"jp_mazda_roadster_0500", 2, 5, {}};
    for (int k = 0; k < 6; ++k) c.series.entrants.push_back({(u64(0) << 32) | u64(100 + k), k, 20 - 3 * k});
    c.suspend_series(true);
    menu::GameState back;
    CHECK(save::read_game(save::write_game(c, codes), back, codes));
    CHECK(back.suspended == 1 && back.suspended_racecode == "jp_mazda_roadster_0500" && back.suspended_session == 2);
    CHECK(back.series.label == "jp_mazda_roadster_0500" && back.series.races_run == 2 && back.series.race_count == 5 && back.series.entrants.size() == 6);
    if (back.series.entrants.size() == 6) CHECK(back.series.entrants[5].code == 105 && back.series.entrants[5].paint == 5 && back.series.entrants[5].points == 5);
    c.suspend_series(false);
    CHECK(save::read_game(save::write_game(c, codes), back, codes) && back.suspended == 0 && back.series.entrants.empty());
    // A championship left before any of its races counted has no label: it is closed, not kept.
    menu::GameState unnamed = s;
    unnamed.suspended = 0, unnamed.suspended_racecode.clear(), unnamed.series = {};
    unnamed.suspend_series(true);
    CHECK(unnamed.suspended == 0 && unnamed.suspended_racecode.empty());
    // A save that keeps a championship without a race code reads as closed.
    unnamed.suspended = 1, unnamed.suspended_session = 1;
    CHECK(save::read_game(save::write_game(unnamed, codes), back, codes) && back.suspended == 0 && back.series.label.empty());
    // Not a game: another length or a broken CRC.
    Bytes bad = payload;
    bad[0x5000] ^= 0x40;
    CHECK(!save::valid_game(bad) && !save::read_game(bad, t, codes));
}

// A card's folder: a new save, saved over, loaded into another game; the garage's cars come
// back from their slots and the credits from the garage file's header; a garage file of another
// save is refused.
TEST(save_card_folder) {
    const std::string dir = (std::filesystem::temp_directory_path() / "gt4r-save-test-card").string();
    std::filesystem::remove_all(dir);
    save::GameSave card(dir, made_up_codes());
    CHECK(card.connected() && card.exists() == 1);
    menu::GameState s = a_game();
    s.garage[1].used = true, s.garage[1].record.emplace(), s.garage[1].record->set_odometer(777);
    CHECK(card.save_new(s, "Game Data") == save::Result::Ok);
    CHECK(card.exists() == 0 && s.garage_serial == 2);
    CHECK(std::filesystem::file_size(card.folder() + "BASCUS-97328GAMEDATA") == 0x3A0C0 && std::filesystem::file_size(card.folder() + "garage") == 0x40 + 1000 * 0x500);
    s.money = 5'000;
    CHECK(card.save(s) == save::Result::Ok && s.garage_serial == 3);
    save::GameSave other(dir, made_up_codes());
    menu::GameState t;
    CHECK(other.load(t) == save::Result::Ok);
    CHECK(t.money == 5'000 && t.username == "Driver" && t.garage_count() == 2 && t.garage[1].record && t.garage[1].record->odometer() == 777);
    CHECK(t.garage[0].record && t.garage[0].record->odometer() == 123'456 && t.garage_serial == 2 && t.garage_key == s.garage_key);
    // Saved again from the loaded game: still one save.
    t.money = 6'000;
    CHECK(other.save(t) == save::Result::Ok);
    menu::GameState u;
    CHECK(save::GameSave(dir, made_up_codes()).load(u) == save::Result::Ok && u.money == 6'000);
    // A game data file of another save beside this garage file.
    menu::GameState stranger = a_game();
    stranger.garage_key = 0x1111;
    std::filesystem::remove_all(dir + "/x");
    save::GameSave elsewhere(dir + "/x", made_up_codes());
    CHECK(elsewhere.save_new(stranger, "Game Data") == save::Result::Ok);
    std::filesystem::copy_file(elsewhere.folder() + "BASCUS-97328GAMEDATA", card.folder() + "BASCUS-97328GAMEDATA", std::filesystem::copy_options::overwrite_existing);
    menu::GameState v;
    CHECK(save::GameSave(dir, made_up_codes()).load(v) == save::Result::DifferentMemoryCard && v.username.empty());
    std::filesystem::remove_all(dir);
}

// A memory card image: a saved game put into a new card image and into another card's image
// (that card's own save kept), read back from it file for file and loaded; an image dropped in
// the card's folder stands for the card when the folder has no game.
TEST(save_card_image) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "gt4r-save-test-image";
    fs::remove_all(dir);
    save::GameSave card((dir / "a").string(), made_up_codes());
    menu::GameState s = a_game();
    s.money = 77'000;
    CHECK(card.save_new(s, "Game Data") == save::Result::Ok);
    std::string why;
    const Bytes image = save::export_card((dir / "a").string(), std::nullopt, &why);
    CHECK(save::is_card_image(image) && why.empty());
    // Another card with a save of another game: both on the card made from it.
    gt3r::ps2::McDir other;
    other.name = "BASCUS-97102GAMEDATA";
    other.files.push_back({"BASCUS-97102GAMEDATA", Bytes(5000, 0x5A)});
    const Bytes base = gt3r::ps2::make_card({other});
    const Bytes both = save::export_card((dir / "a").string(), ByteSpan(base), &why);
    const std::vector<gt3r::ps2::McDir> dirs = gt3r::ps2::read_card(both);
    CHECK(dirs.size() == 2 && dirs[0].name == "BASCUS-97102GAMEDATA" && dirs[1].name == "BASCUS-97328GAMEDATA");
    // The game's files in the order the game writes them.
    CHECK(dirs[1].files.size() >= 2 && dirs[1].files[0].name == "garage" && dirs[1].files[1].name == "BASCUS-97328GAMEDATA");
    // The same card as a 16 MB card (the superblock's cluster count gives the size) and as a
    // 32 MB one without its spare bytes, as emulators make them.
    auto larger = [&image](u32 clusters, bool spare) {
        Bytes big = image;
        big.resize(size_t(clusters) * 2 * 528, 0xFF);
        std::memcpy(&big[0x30], &clusters, 4);
        if (spare) return big;
        Bytes plain;
        for (size_t p = 0; p < big.size(); p += 528) plain.insert(plain.end(), big.begin() + std::ptrdiff_t(p), big.begin() + std::ptrdiff_t(p + 512));
        return plain;
    };
    const Bytes big = larger(16384, true), big_plain = larger(32768, false);
    CHECK(save::is_card_image(big) && big.size() == 0x1080000 && save::is_card_image(big_plain) && big_plain.size() == 0x2000000);
    for (const Bytes* from : {&image, &both, &big, &big_plain}) {
        fs::remove_all(dir / "b");
        const save::CardImageResult r = save::import_card(*from, (dir / "b").string());
        CHECK(r.ok);
        for (const char* f : {"BASCUS-97328GAMEDATA", "garage"}) {
            std::ifstream x(dir / "a" / "BASCUS-97328GAMEDATA" / f, std::ios::binary), y(dir / "b" / "BASCUS-97328GAMEDATA" / f, std::ios::binary);
            CHECK(Bytes((std::istreambuf_iterator<char>(x)), {}) == Bytes((std::istreambuf_iterator<char>(y)), {}));
        }
        menu::GameState t;
        CHECK(save::GameSave((dir / "b").string(), made_up_codes()).load(t) == save::Result::Ok && t.money == 77'000 && t.username == "Driver");
    }
    // Not a card, a card without the game.
    CHECK(!save::import_card(Bytes(100, 0), (dir / "c").string()).ok && !save::import_card(base, (dir / "c").string()).ok);
    // A card image dropped in an empty card folder.
    fs::create_directories(dir / "d");
    {
        std::ofstream out(dir / "d" / "Mcd001.ps2", std::ios::binary);
        out.write(reinterpret_cast<const char*>(both.data()), std::streamsize(both.size()));
    }
    CHECK(save::import_dropped_card((dir / "d").string()).ok && save::GameSave((dir / "d").string(), made_up_codes()).exists() == 0);
    CHECK(!save::import_dropped_card((dir / "d").string()).ok); // the folder has its game now
    fs::remove_all(dir);
}

// The options a game keeps beside the numbers: the race display's parts as bits of one word (a new
// game's 0x3FA, as the original's saved game has it), 16:9, the two screen settings of four
// numbers; and what the rest of the game reads of them (menu/game_settings.h).
TEST(save_options_display_picture) {
    const save::Codes codes = made_up_codes();
    menu::GameState fresh;
    fresh.option_defaults("us");
    const Bytes p = save::write_game(fresh, codes);
    auto word = [&p](size_t at) { return u32(p[at]) | u32(p[at + 1]) << 8 | u32(p[at + 2]) << 16 | u32(p[at + 3]) << 24; };
    CHECK(word(0x38928 + 0x1140) == 0x3FA && word(0x38928 + 0x1184) == 3 && word(0x38928 + 0x1194) == 0);
    menu::GameSettings d = menu::settings_of(fresh);
    CHECK(d.display.map && !d.display.steering && d.display.g_meter && !d.replay_display && d.race_picture[0] == 3 && d.velocity.factor < 1);
    CHECK(!d.display.config); // (bit 10: the lap's line without "L1/3" in a new game)
    CHECK(d.menu.music > 0.89f && d.menu.music < 0.9f && d.automatic && d.demo_after_s == 20);
    menu::GameState s = fresh;
    s.options["race_display_map"] = 0, s.options["race_display_steering"] = 1, s.options["wide_mode"] = 1, s.options["race_display_config"] = 1;
    s.options["race_color_correction"] = std::string("-2 1 4 -5"), s.options["menu_bgm"] = 0, s.options["race_se_volume_raw"] = 64;
    const Bytes q = save::write_game(s, codes);
    menu::GameState t;
    CHECK(save::read_game(q, t, codes));
    const menu::GameSettings e = menu::settings_of(t);
    CHECK(!e.display.map && e.display.steering && e.display.config && e.wide && e.race_picture == (std::array<int, 4>{-2, 1, 4, -5}) && e.replay_picture[0] == 0);
    CHECK(e.menu.music == 0 && e.race.effects == 0.5f);
    CHECK(save::write_game(t, codes) == q);
}

// Japan's game data (save/game_data.h Layout): the screen settings and the slide show's transition time where its options
// block keeps them, the blocks after it 0x20 later, the header for its length; and back. A Japanese card's folder is Gran
// Turismo 4's game data, not Prologue's.
TEST(save_japan_layout) {
    const save::Codes codes = made_up_codes();
    menu::GameState s;
    s.option_defaults("jp");
    s.username = "Driver";
    s.options["race_color_correction"] = std::string("-2 1 4 -5"), s.options["replay_color_correction"] = std::string("1 2 3 4");
    s.options["album_slide_transition_time"] = 7;
    s.major_menu_project = "gtmode";
    const Bytes us = save::write_game(s, codes);
    const Bytes jp = save::to_layout(us, save::Layout::Japan);
    auto word = [](const Bytes& p, size_t at) { return u32(p[at]) | u32(p[at + 1]) << 8 | u32(p[at + 2]) << 16 | u32(p[at + 3]) << 24; };
    constexpr size_t kOption = 0x38928;
    CHECK(jp.size() == 0x3A0A0 && word(jp, 4) == u32(-s32(0x3A0A0 - 0x10)) && word(jp, kOption + 8) == 0x11D8 && word(us, kOption + 8) == 0x11C0);
    CHECK(s32(word(jp, kOption + 0x1180)) == -2 && s32(word(jp, kOption + 0x118C)) == -5 && word(jp, kOption + 0x1190) == 1 && word(jp, kOption + 0x11A0) == 7);
    CHECK(s32(word(us, kOption + 0x1184)) == -2 && word(us, kOption + 0x1194) == 1 && word(us, kOption + 0x1180) == 7);
    CHECK(std::memcmp(jp.data() + 0x39AF0 + 0x20, us.data() + 0x39AF0, us.size() - 0x39AF0) == 0); // (the context's menu last)
    const std::optional<Bytes> back = save::from_layout(jp, save::Layout::Japan);
    CHECK(back && *back == us && !save::from_layout(us, save::Layout::Japan) && !save::from_layout(jp, save::Layout::Us));
    CHECK(save::layout_of_product("BISCPS-17001") == save::Layout::Japan && save::layout_of_product("BISCAJ-30007") == save::Layout::Japan && save::layout_of_product("BASCUS-97328") == save::Layout::Us);
    CHECK(save::is_prologue_product("BISCPS-15055") && !save::is_prologue_product("BISCPS-17001") && !save::is_prologue_product("BASCUS-97328"));
    // A Japanese card's save and load.
    const std::string dir = (std::filesystem::temp_directory_path() / "gt4r-save-test-japan").string();
    std::filesystem::remove_all(dir);
    save::GameSave card(dir, codes, {}, "BISCPS-17001");
    CHECK(card.save_new(s, "Game Data") == save::Result::Ok);
    CHECK(std::filesystem::file_size(card.folder() + "BISCPS-17001GAMEDATA") == 0x3A0C0 && std::filesystem::exists(card.folder() + "garage"));
    menu::GameState t;
    CHECK(save::GameSave(dir, codes, {}, "BISCPS-17001").load(t) == save::Result::Ok);
    CHECK(t.username == "Driver" && t.major_menu_project == "gtmode" && menu::settings_of(t).race_picture == (std::array<int, 4>{-2, 1, 4, -5}));
    CHECK(save::GameSave(dir, codes, {}, "BISCPS-17001").load(t) == save::Result::Ok);
    std::filesystem::remove_all(dir);
}

// Japan's language_for_unit (Option +0x10, a u32 language; the US and European programs keep three unit bytes there): the
// units by it as Japan's cases give them (British English km/h with BHP), carried at this layout's +0x13 and written as
// Japan's word; read back, the language and the units by it. The US layout of a US game keeps its three units.
TEST(save_japan_language_for_unit) {
    const save::Codes codes = made_up_codes();
    CHECK(menu::japan_units(0) == (std::array<u8, 3>{0, 0, 0}) && menu::japan_units(1) == (std::array<u8, 3>{1, 1, 1}));
    CHECK(menu::japan_units(2) == (std::array<u8, 3>{0, 2, 0}) && menu::japan_units(3) == (std::array<u8, 3>{0, 3, 0}));
    CHECK(menu::japan_units(5) == (std::array<u8, 3>{0, 5, 0}) && menu::japan_units(7) == (std::array<u8, 3>{0, 5, 0}));
    CHECK(menu::japan_units(8) == (std::array<u8, 3>{0, 0, 0}) && menu::japan_units(11) == (std::array<u8, 3>{0, 0, 0}));
    menu::GameState s;
    s.unit_language = "JP";
    s.option_defaults("jp");
    CHECK(s.option_text("language_for_unit") == "JP" && s.option_text("unit_velocity") == "KMPH");
    s.options["language_for_unit"] = std::string("GB");
    s.units_by_language("GB");
    CHECK(s.option_text("unit_velocity") == "KMPH" && s.option_text("unit_power") == "BHP" && s.option_text("unit_torque") == "KGFM");
    const Bytes us = save::write_game(s, codes);
    const Bytes jp = save::to_layout(us, save::Layout::Japan);
    constexpr size_t kOption = 0x38928;
    auto word = [](const Bytes& p, size_t at) { return u32(p[at]) | u32(p[at + 1]) << 8 | u32(p[at + 2]) << 16 | u32(p[at + 3]) << 24; };
    CHECK(word(jp, kOption + 0x10) == 2 && us[kOption + 0x13] == 2);
    const std::optional<Bytes> back = save::from_layout(jp, save::Layout::Japan);
    CHECK(back && *back == us);
    menu::GameState t;
    t.unit_language = "JP";
    t.option_defaults("jp");
    CHECK(back && save::read_game(*back, t, codes));
    CHECK(t.option_text("language_for_unit") == "GB" && t.option_text("unit_power") == "BHP" && t.option_text("unit_velocity") == "KMPH");
    // Japan's file with US English for the units: mph, HP, ft.lb.
    menu::GameState u = s;
    u.options["language_for_unit"] = std::string("US");
    const std::optional<Bytes> us_back = save::from_layout(save::to_layout(save::write_game(u, codes), save::Layout::Japan), save::Layout::Japan);
    menu::GameState v;
    v.unit_language = "JP";
    v.option_defaults("jp");
    CHECK(us_back && save::read_game(*us_back, v, codes) && v.option_text("unit_velocity") == "MPH" && v.option_text("unit_power") == "HP" &&
          v.option_text("unit_torque") == "FTLB");
    // A US game: no language_for_unit, its own units, +0x13 left as it was.
    menu::GameState w;
    w.option_defaults("uk");
    const Bytes uk = save::write_game(w, codes);
    CHECK(uk[kOption + 0x10] == 1 && uk[kOption + 0x11] == 2 && uk[kOption + 0x12] == 1 && uk[kOption + 0x13] == 0 && !w.options.count("language_for_unit"));
}

// A Japanese card's save that builds before the release's own layout wrote in Prologue's format (the profile's name, no
// garage file): read as the game with that name, and the next save writes the release's files in its place, under the title
// its icon.sys gave. The save editor says what to do with it.
TEST(save_japan_earlier_format) {
    const save::Codes codes = made_up_codes();
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "gt4r-save-test-japan-earlier";
    std::filesystem::remove_all(dir);
    const std::filesystem::path folder = dir / "BISCPS-17001GAMEDATA";
    std::filesystem::create_directories(folder);
    menu::GameState old;
    old.username = "Earlier";
    auto put = [](const std::filesystem::path& p, const Bytes& b) {
        std::ofstream out(p, std::ios::binary);
        out.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()));
    };
    put(folder / "BISCPS-17001GAMEDATA", save::write_prologue(old));
    Bytes sys(0x3C4, 0); // (the earlier save's icon.sys: its title at +0xC0 in full-width letters)
    const u8 title[] = {0x82, 0x66, 0x82, 0x81, 0x82, 0x8D, 0x82, 0x85, 0x81, 0x40, 0x82, 0x63, 0x82, 0x81, 0x82, 0x94, 0x82, 0x81}; // "Game Data"
    std::memcpy(sys.data() + 0xC0, title, sizeof title);
    put(folder / "icon.sys", sys);
    CHECK(save::is_earlier_japan_save("BISCPS-17001", save::write_prologue(old)) && !save::is_earlier_japan_save("BISCPS-15055", save::write_prologue(old)));

    save::GameSave card(dir.string(), codes, {}, "BISCPS-17001");
    CHECK(card.exists() == 0);
    menu::GameState s;
    s.option_defaults("jp");
    s.money = 10'000;
    CHECK(card.load(s) == save::Result::Ok);
    CHECK(s.username == "Earlier" && s.money == 10'000);
    menu::GameState other;
    CHECK(card.load_instance(other) == save::Result::Ok && other.username == "Earlier");
    std::string why;
    const auto place = save::edit_place(dir.string(), "BISCPS-17001", &why);
    CHECK(place && !save::read_files(*place, "BISCPS-17001", &why) && why.find("earlier build") != std::string::npos);

    // The next save: the release's game data and garage file in the same folder.
    s.money = 54'321;
    CHECK(card.save(s) == save::Result::Ok);
    CHECK(std::filesystem::exists(folder / "garage") && std::filesystem::file_size(folder / "BISCPS-17001GAMEDATA") == 0x3A0C0);
    menu::GameState t;
    t.option_defaults("jp");
    CHECK(save::GameSave(dir.string(), codes, {}, "BISCPS-17001").load(t) == save::Result::Ok);
    CHECK(t.username == "Earlier" && t.money == 54'321);
    CHECK(card.save(t) == save::Result::Ok); // (written over now, as any save of the release)
    CHECK(save::GameSave(dir.string(), codes, {}, "BISCPS-17001").load(t) == save::Result::Ok && t.money == 54'321);
    std::filesystem::remove_all(dir);
}
