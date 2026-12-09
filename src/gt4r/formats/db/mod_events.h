#pragma once

// Mod events: championships and races the mods add to Gran Turismo mode, mods/<id>/events/*.ini in GT3 Revisited's format
// (docs/PLAYING.md "Mod events"). The file layer lists the files (gt3r::Vfs::kModCarsList); gt3r::data::parse_mod_event reads
// them.
//
// What the database adds: a RACE row for each race, cloned from a base race of the disc (the file's `base` when the disc has
// it, else the Sunday Cup's first race) with the course, laps, field size, prizes and license written over it, labelled
// `<series>_<count><round>` (`<series>_00NN` for single races, `<series>_<CC>NN` with its own `<series>_<CC>00` for a
// championship of `CC` races, as `race_util.ad` and `series_race_count` read the count from those two digits), and the race's
// pool of opponents (RACES/<35><row>): the cars of the file's [field] that have an ENEMY_CARS row, else the base race's own.
// The menus list the series on a league page (menu/mod_event_lists.cpp).

#include "gt4r/formats/db/specdb.h"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gt4r::db {

struct ModEventStatus {
    std::string mod, file, series, error; // error empty: loaded
    std::vector<std::string> warnings;
    bool loaded() const { return error.empty(); }
};

struct ModEventSeries {
    std::string series, mod, title, description;
    std::string league;              // the file's league page ("r/beginner/beginner"), as written
    std::string item;                // the code the league's list gets: the championship's, else the first race's
    std::string picture, icon;       // host PNG paths (optional): flyer (640x285) and league ticket (296x132)
    std::string flyer_disc;          // stand-in disc flyer ("piece/event_flyer/am_sunday.img") for size and fallback
    std::vector<std::string> races;  // the race codes, in order
    bool championship = false;
    u32 fee = 0;
};

class ModEvents {
public:
    // The series of the files the list names ("<mod id>\t<host path>" lines); `db` is read for the base races, courses and
    // ENEMY_CARS rows.
    static ModEvents build(SpecDb& db, std::string_view list);

    const std::vector<ModEventSeries>& series() const { return series_; }
    const std::vector<ModEventStatus>& statuses() const { return statuses_; }
    bool empty() const { return series_.empty(); }

    void extend(const std::string& table, Table& t) const;
    void extend(const std::string& table, Labels& l) const;
    std::optional<Bytes> race_file(u32 race_row) const;
    std::optional<ModPicture> picture(std::string_view path) const;

private:
    std::vector<ModEventSeries> series_;
    std::vector<ModEventStatus> statuses_;
    std::vector<std::pair<u32, Bytes>> rows_;
    std::vector<std::pair<u32, Bytes>> allow_rows_;
    std::vector<std::pair<std::string, u32>> labels_;
    std::map<u32, Bytes> pools_;
};

} // namespace gt4r::db
