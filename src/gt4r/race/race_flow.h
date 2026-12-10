#pragma once

// A race's own course from the start to the results, as the game's race object runs it: the start's
// hold and its signal, each car's laps and times on the race clock, the order, the finish rule and
// the result rows. It reads the cars' states after each step and nothing else of the simulation.
// docs/formats/race_flow.md.

#include "gt4r/base/types.h"
#include "gt4r/race/simulation.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace gt4r::race {

// How a race starts (the race information's start type).
enum class StartType : int {
    Moving = -2,  // a license test's moving start: no hold, the clock from the first step, the player's run timed from where
                  // its clock starts (the section's start, else the line)
    Rolling = -1, // the cars run up to the line; no hold, no count, the clock from the first car's crossing
    Given = 0,    // a hold of the race's own number of seconds
    Eight = 1,    // a hold of 8 s with the opening shots
    Ten = 2,      // a hold of 10 s with the opening shots
    None = 3,     // no hold
};

struct FlowSetup {
    StartType start = StartType::Ten;
    int start_seconds = 0; // for StartType::Given
    int laps = 2;          // 0: no lap count (the race ends otherwise)
    size_t player = 0;     // the player's car
    float lap_length = 0;  // metres (the road's)
    // Prologue's tests (DynamicsConductorLicense's start line 0x3B4C88): the clock runs from the race's first step, each car's
    // times count from its own crossing of the line (F + 0x534, the crossing's moment within its step).
    bool player_clock = false;
    std::vector<bool> past_line; // by car: it starts past the line (its crossings' count 1: 0x3C9838); empty: none
    // The road's split points (the sectors' ends but the last; none on a road section) and the race's goal along the course
    // (-1 none), for where the cars' crossings start. `counted` off: every car starts at 0 (Prologue, not read).
    std::vector<float> sectors;
    float goal = -1;
    bool counted = false;
    // A license test's, training's or mission's (the license conductor's rules): its road section's start (-1 none), each
    // car's crossings and start mark (F + 0x65B) as the set-up leaves them (empty: by start_crossings, 0), the kind of its
    // end (CFG +0x02: 2 at the goal, 3 and 6 at the laps), a mission (its times from the race's start).
    float section_start = -1;
    std::vector<int> crossings;
    std::vector<u8> marks;
    int test_kind = 0;
    bool mission = false;
    // A single player's race that starts on the move by its event's row (the photo drive: 0x347618, no clock hold as K +0xF886 is
    // cleared, vf27 0x3477C8): its clock from the first step and the first lap timed from it, as a mission's.
    bool timed_from_start = false;
    bool no_lap = false; // a course without a lap (COURSE +0x12 = 1, K +0xCBDE)
    // The race's time limit (ms; 0 none): the event's minutes (RACE +0x18, the conductor's +0xF850) x 60,000 (0x34C140). Once a
    // crossing of the line is at or past it, the leader finishes there and the others at their next crossings (0x34C158, vf21).
    s64 limit_ms = 0;
    // Each car's backward crossings to take back first (F + 0x4B0 as the set-up leaves it: 1 for a car of start kind 6 standing
    // past half the lap, 0x36437C; empty: none).
    std::vector<u8> back;
    // A free practice (DynamicsConductorFreePractice, a championship's Free Qualify and the practice): each car's grid place
    // (empty: not one). Its places go by the best laps (vf3 0x3F5350: the list in grid order at the start (vf2), each step sorted
    // by the best lap, no time behind every time, ties keeping their order); a car's times count from its counted start
    // (vf20 0x3F50F0: F + 0x614 the crossing's moment).
    std::vector<int> practice_grid;
    // A machine test's kind (DynamicsConductorMachineTest; 0 not one): no laps (vf37), nothing at the line (vf20, vf21), the run
    // ended at the goal (vf23 0x3F6C30 → 0x358000, as a license test of kind 2): its time the car's best (what 0x35E3F0 reads
    // back, vf34 and the sequence 0x115A90).
    int machine_test = 0;
};

// A championship's Free Qualify (0x119310): the grid by the practice's best laps (0x3EE808): each entry's place the count of
// entries with a strictly better time (ms; -1 none, as the program's 0x157529FF, behind every time), ties to the earlier
// entry first, each entry taking the first place not taken from its count on. Entry 0 the player's.
std::vector<int> qualify_places(std::span<const s64> best_ms);
// The free practice's starts (DynamicsConductorFreePractice::vf30 0x3F4F10): the player's car kind 6 (a pit start: in its box,
// race_start.h), every other car a rolling start of kind 5 at 120 km/h, (300 + 200 x its number) metres behind the line.
// Metres (below 0 behind).
constexpr float qualify_start_distance(size_t car) { return -float(300 + 200 * int(car)); }
constexpr float kQualifyStartKmh = 120;

// The time limit an event's RACE row gives (its u16 +0x18, minutes; 0x35E108 copies it to the rule block's +0x38): ms, 0 none.
s64 row_time_limit_ms(std::span<const u8> row);

// A car's crossings of the line where it stands at the start (the set-up 0x363B10, 0x364300 .. 0x36444C: F + 0x4AC), `v`
// its distance along the course: 1 (past the line) unless it stands in the lap's last sector; there still 1 short of the
// goal or in the lap's first half; else 0 (behind the line).
int start_crossings(float v, float lap_length, std::span<const float> sectors, float goal);

// The race clock: 3000 units a second, 50 a step.
constexpr int kClockPerStep = 50;
constexpr s64 clock_ms(s64 units) { return units / 3; }

// The grid's order: the player takes the last place, the others the places before it in entry order.
// Returns each entry's place (0 the front).
std::vector<int> grid_places(size_t entries, size_t player);

// The hold's length in steps for a start type (0 for none).
int start_hold_steps(StartType type, int given_seconds);

// The standing start an event's RACE row gives: its byte +0x40 the start type, +0x41 the seconds, which the race information
// keeps (0x4470E8) and the start's reset reads (0x3C0190; the hold by the table at 0x6A29C0, 0x3C0208): type 1 a hold of 8 s,
// 2 of 10 s, 3 none, 0 (and any other) of the row's seconds. False (nothing set) for a row without them.
bool row_start(std::span<const u8> row, StartType& type, int& seconds);

class RaceFlow {
public:
    struct CarRecord {
        int counter = 0;        // line crossings: 0 behind the line at the start, 1 past it, +1 a lap
        int laps_done = 0;      // laps completed
        bool finished = false;
        int finish_order = -1;  // 0 the first to finish
        s64 finish_units = -1;  // the race clock at the finish (the total time)
        s64 seen_units = -1;    // the race clock when it was seen to finish here (an online race's car finishes by its owner's)
        s64 base_ms = 0;        // F + 0x614: the moment its times count from (ms)
        s64 start_ms = 0;       // (FlowSetup::player_clock: its crossing of the line, the whole run's)
        s64 line_ms = -1;       // the race clock at its last lap's crossing of the line (ms; -1 none): a test's too, whose base stays
        u8 mark = 0;            // F + 0x65B: 1 before the section's start, 2 past it
        u8 back = 0;            // F + 0x4B0: backward crossings of the line not yet taken back
        s64 last_lap_ms = -1, best_lap_ms = -1;
        float prev_v = 0;
        bool has_v = false;
    };
    // What a step brought.
    struct Events {
        bool beep = false;          // a count beep (3, 2 and 1 s before the start)
        bool start = false;         // the start signal
        bool clock_started = false; // a rolling start's clock started (the first car took the line)
        std::vector<size_t> laps;   // cars that completed a lap this step (several cross in one step)
        bool lap_done(size_t car) const { return std::find(laps.begin(), laps.end(), car) != laps.end(); }
        std::vector<size_t> finished; // cars that finished this step
        bool player_finished = false;
        std::vector<size_t> started; // cars whose start was counted this step (the conductor's virtual 20: the line first
                                     // taken, or a section's start): let go from a rolling start
    };
    // A row of the results, in finishing order.
    struct ResultRow {
        size_t car = 0;
        bool finished = false;
        s64 total_ms = -1;   // the finish time
        int laps_behind = 0; // laps short of the winner's (a car that did not finish)
        s64 best_lap_ms = -1;
    };

    RaceFlow() = default;
    RaceFlow(const FlowSetup& setup, std::span<const CarState> cars) { begin(setup, cars); }
    void begin(const FlowSetup& setup, std::span<const CarState> cars);

    // Before a step: true while the start's hold runs (the cars are held, the clock stands).
    bool holding() const { return hold_ > 1; }
    // Steps of the hold left (the race information's +0xBC, counted down a frame at a time before the step: the step that
    // takes it to 0 is the first of the race).
    int hold_left() const { return hold_; }
    int hold_total() const { return hold_total_; }
    // A run taken up at a moment of it (a free run's recording, at its lap's line): the car's crossings, where its times count from
    // (F + 0x614, ms) and the race's clock; no hold.
    void resume(size_t car, int crossings, s64 base_ms, s64 clock, float v);
    // After a step of the simulation (held or not), with the cars' states it left.
    Events step(std::span<const CarState> cars);

    s64 clock() const { return clock_; }
    // The race clock runs (a rolling start's from the first car's crossing of the line).
    bool clock_running() const { return clock_running_; }
    s64 time_ms() const { return clock_ms(clock_) - (setup_.player_clock ? cars_[setup_.player].counter == 0 ? clock_ms(clock_) : cars_[setup_.player].start_ms : 0); }
    const CarRecord& car(size_t i) const { return cars_[i]; }
    size_t car_count() const { return cars_.size(); }
    // The cars by their race order now: by crossings of the line, then (equal crossings) a running car
    // ahead of a finished one, finished ones by their finish, running ones by distance along the lap.
    const std::vector<size_t>& order() const { return order_; }
    // A car's place, 1 the leader.
    int place(size_t car) const;
    // The lap the car is on (1 the first), at most the race's laps.
    int lap_shown(size_t car) const;
    // The running lap's time.
    s64 lap_ms(size_t car) const;
    bool player_finished() const { return cars_.empty() ? false : cars_[setup_.player].finished; }
    // A car's run ended by a rule of its own (a license test's stop, a failure) `share` of a step
    // into the step just run: its finish at the clock then.
    void finish_now(size_t car, float share = 0);
    // A car's finish as its own machine has it (an online race): its time, now or when it is seen to finish here, and its best
    // lap (ms; -1 none). The finished cars' order follows their times then.
    void claim_finish(size_t car, s64 units, s64 best_ms);
    // The player's start signal before the line (a free run's hand-over: event 4 from DynamicsConductorFreeRun::vf14): the next
    // step's Events::start.
    void signal_start() { signal_start_ = true; }
    // A finished car's time: the race's (the clock at its finish), a test's from where its clock started (F + 0x614).
    s64 run_ms(size_t car) const;
    bool everyone_finished() const;
    // Steps since the player finished (-1 before).
    int steps_since_player_finish() const { return player_finish_steps_; }
    // Steps since the start signal (-1 before).
    int steps_since_start() const { return started_steps_; }
    std::vector<ResultRow> results() const;
    const FlowSetup& setup() const { return setup_; }

private:
    float progress(size_t i, const CarState& c) const;
    void sort_order(std::span<const CarState> cars);
    void cross(size_t i, float was, float now, Events& ev);
    void start_car(size_t i, s64 t, Events& ev);
    void end_car(size_t i, s64 at, Events& ev);

    FlowSetup setup_;
    bool signal_start_ = false;
    void order_finishers();
    std::vector<s64> claims_; // claim_finish's, by car (empty: none)
    std::vector<CarRecord> cars_;
    std::vector<size_t> order_;
    std::vector<size_t> practice_; // a free practice's list (vf3), kept from step to step; empty: not one
    int hold_ = 0, hold_total_ = 0;
    s64 clock_ = 0;
    bool clock_running_ = true;
    int finishers_ = 0;
    int player_finish_steps_ = -1, started_steps_ = -1;
};

// The race's words the results' rows are written with (the race text's keys).
struct ResultWords {
    std::string lap = "Lap", laps = "Laps"; // WordOfLap, WordOfLaps: one lap short and several
    std::string running;                    // Running: every row's time until its car finishes (0x3E0530, from ResultArcade::vf2)
};

// The results page's rows as the program keeps them (ResultArcade, docs/formats/race_flow.md "The
// results"): a row per place; a car's row is written for good when it finishes (its time: the
// winner's total, the others' gap to it, or the laps short of it), and while the page is up and
// cars still run, the rows of the running cars follow the race's order (their names, and the race's
// word for a car still running, "Running...", in the time's place).
// Each row has a "changed" mark the page takes once (CB_STABLE).
class ResultBoard {
public:
    struct Row {
        int car = -1;     // the car shown (-1 none yet)
        std::string time; // " 1'23.456", "+0'01.234", "+1Lap"; the running word while the car runs
        bool changed = false;
        bool fixed = false; // the car has finished
    };
    using Words = ResultWords;
    // `time_limit`: a race with a time limit (ResultArcade +0x50 = 1, 0x3DF0A4): its rows by laps.
    void begin(size_t cars, size_t player, Words words = {}, bool time_limit = false);
    // The race's words, also once the rows are made: the running cars' rows take the new running word.
    void set_words(Words words);
    // The cars that finished in a step, in that order (RaceFlow::Events::finished).
    void finished(const RaceFlow& flow, std::span<const size_t> cars);
    // While the page is up: the running cars' rows from the race's order now.
    void follow(const RaceFlow& flow);
    // The page's question for a row: changed since it last asked (the mark is taken).
    // Every row as changed: the results movie reads them all again (the points pages of a championship).
    void touch();
    bool take_changed(size_t row);
    const std::vector<Row>& rows() const { return rows_; }
    int player_row() const { return player_row_; }
    bool all_fixed() const { return all_fixed_; }

private:
    void put(size_t row, int car);
    void set_player_row(int row);

    std::vector<Row> rows_;
    std::vector<bool> recorded_;
    size_t player_ = 0;
    int player_row_ = 0;
    bool all_fixed_ = false;
    s64 leader_ms_ = 0;
    int leader_laps_ = 0;
    bool time_limit_ = false;
    Words words_;
};

// The visit's best lap or test run (RaceOrganization +0x928 .. +0x968: up to 16 section times and
// the run's total time, updated by 0x35E550 -> 0x3C0CC8 -> 0x3BB8C8 independently of the ghost
// recorder so pace-car training tests and runs with the ghost switched off still post sector and
// finish diffs via 0x35E6B0 and 0x35E740).
struct BestRunRecord {
    static constexpr size_t kMaxSections = 16;

    s64 total_ms = -1;                 // best run's total or lap time (-1 none yet)
    std::vector<s64> sections;         // best run's cumulative time at each section (-1 not passed)
    std::vector<s64> current_sections; // current lap or run's section times so far

    void clear_all() {
        total_ms = -1;
        sections.clear();
        current_sections.clear();
    }
    void begin_run() { current_sections.clear(); }

    // Compare a section crossing against the best run's time at `section` (0x35E6B0).
    std::optional<s64> section_diff(size_t section, s64 ms) const {
        if (section >= kMaxSections || ms < 0 || section >= sections.size() || sections[section] < 0) return std::nullopt;
        return ms - sections[section];
    }

    // Record the current run's time at `section` (0x35E428 -> 0x3C0C60 -> 0x3B6A00).
    void record_section(size_t section, s64 ms) {
        if (section >= kMaxSections || ms < 0) return;
        if (current_sections.size() <= section) current_sections.resize(section + 1, -1);
        current_sections[section] = ms;
    }

    // Compare a finished run or lap against the best run's total time (0x35E740).
    std::optional<s64> finish_diff(s64 ms) const {
        if (ms <= 0 || total_ms <= 0) return std::nullopt;
        return ms - total_ms;
    }

    // Commit a completed lap or passed test run (0x35E550 -> 0x3C0CC8 -> 0x3BB8C8).
    bool finish(s64 ms) {
        if (ms <= 0) return false;
        if (total_ms <= 0 || ms < total_ms) {
            total_ms = ms;
            sections = current_sections;
            return true;
        }
        return false;
    }

    // Replace the best run from a loaded ghost or logger lap.
    void load(s64 ms, std::vector<s64> secs = {}) {
        total_ms = ms;
        sections = std::move(secs);
    }
};

// The results page's time for a row: " M'SS.mmm" for the winner (`plus` false), "+M'SS.mmm" for a gap.
std::string result_time(s64 milliseconds, bool plus);

} // namespace gt4r::race
