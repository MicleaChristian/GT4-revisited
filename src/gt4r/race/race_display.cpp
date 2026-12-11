#include "gt4r/race/race_display.h"

#include "gt4r/sim/program_code.h"
#include "gt4r/sim/program_tables.h"

#include "base/ee_float.h"
#include "formats/gs_memory.h"
#include "formats/pcsx2_textures.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>

namespace gt4r::race {

u32 tire_color(int t) {
    int r = 0, g = 0, b = 0;
    const int hi = 0xFC; // (the program's -4, a byte)
    if (t >= 0x40) r = hi, g = 2 * (0x7F - t);
    else if (t >= 0x20) r = hi, g = 4 * (0x5F - t);
    else if (t >= 0) r = 8 * t, g = hi;
    else if (t >= -0x3F) g = hi + 4 * t, b = -4 * t;
    auto byte = [](int v) { return u32(v & 0xFF); };
    return byte(r) | byte(g) << 8 | byte(b) << 16;
}

namespace {

// The single race's tables in SCUS-97328 v1.01's program: the elements every race of that kind
// shows, then the lap times' side.
constexpr u32 kTableCommon = 0x6A09A8, kTableTimes = 0x6A0838, kTableTotal = 0x6A08F0, kTableMode1 = 0x6A0BA0, kTableStacked = 0x6A0DE0, kTableSide = 0x6A0FD8;
constexpr size_t kRow = 0x24;

constexpr u32 kRevFaces = 0x6A3D38, kSpeedFacesKmh = 0x6A3C88, kSpeedFacesMph = 0x6A3C50;

// The same tables in another build's program, where the routines that address them put them (sim::ProgramCode: a run of
// masked instructions by its hash and length, the instruction that builds the table's address; the first site found once
// serves). The first site of each is v1.01's code, as Europe's and Korea's programs have it (Japan's too for the common,
// mode 1 and stacked tables and the dials); the second Japan's own (SCPS-17001: 0x39B830, 0x39B8C8, 0x39B8F4).
struct DisplaySite {
    u64 hash;
    u32 words, index;
};
struct DisplaySites {
    u32 table;
    std::array<DisplaySite, 2> sites;
};
constexpr DisplaySites kDisplaySites[] = {
    {kTableCommon, {{{0xe4c793807dca7e45ull, 16, 4}}}},
    {kTableTimes, {{{0x0c937fa06f521b13ull, 16, 4}, {0xccce15b73da8c807ull, 16, 4}}}},
    {kTableTotal, {{{0x6eb5c3540ad05ce9ull, 16, 4}, {0x68e22814a80cb2e1ull, 16, 4}}}},
    {kTableMode1, {{{0x2833b3b8d9699c9eull, 16, 4}}}},
    {kTableStacked, {{{0x1467f5586982d070ull, 16, 12}}}},
    {kTableSide, {{{0x1b1e1bae060ae0ccull, 16, 4}, {0xa8b6f2e24e383b44ull, 16, 4}}}},
    {kRevFaces, {{{0x63dacf90318fdc29ull, 16, 4}}}},
    {kSpeedFacesKmh, {{{0x82a6f4f6d949296eull, 16, 4}}}},
    {kSpeedFacesMph, {{{0x9949648d5737e39cull, 16, 4}}}},
};

// Gran Turismo 4 Spec II v1.08 (SCUS-97436, its GT4 Online build): v1.01's tables and dial faces, the same rows and places,
// at its own addresses (found by their contents). Its display object keeps its members elsewhere: each row's first word is
// translated to v1.01's (most are 0x40 lower; four moved). Its common table has one element of its own (0x28DD), not drawn.
struct Spec2Table {
    u32 v101, spec2;
};
constexpr Spec2Table kSpec2Tables[] = {
    {kTableCommon, 0x6EC988}, {kTableTimes, 0x6EC818}, {kTableTotal, 0x6EC8D0}, {kTableMode1, 0x6ECBA8}, {kTableStacked, 0x6ECDE8},
    {kTableSide, 0x6ECFE0},   {kRevFaces, 0x6EEDE0},   {kSpeedFacesKmh, 0x6F1BB8}, {kSpeedFacesMph, 0x6F1B80},
};
constexpr std::pair<u32, u32> kSpec2Members[] = { // Spec II's first word, v1.01's
    {0x10C9, 0x1109}, {0x12C1, 0x1301}, {0x1359, 0x1399}, {0x13F9, 0x1439}, {0x1469, 0x14A9}, {0x1549, 0x1589},
    {0x15B9, 0x15F9}, {0x1629, 0x1669}, {0x1645, 0x1685}, {0x1661, 0x16A1}, {0x167D, 0x16BD}, {0x177D, 0x17BD},
    {0x239D, 0x23DD}, {0x24ED, 0x252D}, {0x2A2D, 0x291D}, {0x2B7D, 0x2A6D}, {0x2CCD, 0x2BBD}, {0x4301, 0x2D79},
};
constexpr u32 kSpec2OwnMember = 0x28DD;

// Spec II v1.08's program: its rev counter's first face names "rev_4000" where the table should be.
bool is_spec2_program(ByteSpan program, u32 load_address) {
    constexpr u32 at = 0x6EEDE0 + 12;
    if (load_address > at || at - load_address + 4 > program.size()) return false;
    const u32 name = rd32(program, at - load_address);
    if (name < load_address || name - load_address + 9 > program.size()) return false;
    return std::memcmp(program.data() + (name - load_address), "rev_4000", 9) == 0;
}

// v1.01's and Europe's programs have the tables at v1.01's places; Spec II's at its own (above); any other build's are looked
// for once per program.
u32 table_at(ByteSpan program, u32 load_address, u32 address) {
    const std::optional<sim::Release> release = sim::release_of(program, load_address);
    if (release == sim::Release::Us || release == sim::Release::Europe) return address;
    if (is_spec2_program(program, load_address)) {
        for (const Spec2Table& t : kSpec2Tables)
            if (t.v101 == address) return t.spec2;
        return address;
    }
    struct Found {
        const u8* data = nullptr;
        size_t size = 0;
        u32 load = 0;
        std::map<u32, u32> at; // v1.01's address -> this program's (0: not found)
    };
    static std::mutex mutex;
    static Found found;
    std::lock_guard<std::mutex> lock(mutex);
    if (found.data != program.data() || found.size != program.size() || found.load != load_address) {
        found = {program.data(), program.size(), load_address, {}};
        const sim::ProgramCode code(program, load_address);
        for (const DisplaySites& t : kDisplaySites) {
            u32& a = found.at[t.table];
            for (const DisplaySite& site : t.sites) {
                if (!site.words || a) continue;
                const std::vector<u32> places = code.find(site.hash, site.words);
                if (places.size() == 1) a = code.address_in(places[0], site.index, 0);
            }
        }
    }
    const auto it = found.at.find(address);
    return it == found.at.end() ? address : it->second;
}

// Reads a table's rows (ending at a zero first word); false when what is there is not a table.
bool read_table(ByteSpan program, u32 load_address, u32 address, std::vector<DisplayPlace>& out) {
    // (Japan's display object has its members 4 bytes before v1.01's: its rows name them so, 0x1395 for v1.01's 0x1399)
    const u32 member_shift = sim::release_of(program, load_address) == sim::Release::Japan ? 4 : 0;
    const bool spec2 = is_spec2_program(program, load_address);
    address = table_at(program, load_address, address);
    if (address < load_address) return false;
    size_t at = address - load_address;
    size_t rows = 0;
    for (;; at += kRow, ++rows) {
        if (at + kRow > program.size() || rows > 64) return false;
        const u32 member = rd32(program, at);
        if (member == 0) break;
        DisplayPlace p;
        u32 word = member;
        if (spec2) { // (its members as v1.01's; its own element is left out)
            if (member == kSpec2OwnMember) continue;
            const auto* m = std::find_if(std::begin(kSpec2Members), std::end(kSpec2Members), [&](const auto& e) { return e.first == member; });
            if (m == std::end(kSpec2Members)) return false;
            word = m->second;
        }
        p.member = word - 1 + member_shift;
        p.x = s32(rd32(program, at + 8)), p.y = s32(rd32(program, at + 12));
        p.w = s32(rd32(program, at + 16)), p.h = s32(rd32(program, at + 20));
        const u32 ax = rd32(program, at + 0x18), ay = rd32(program, at + 0x1C);
        // A row: an element's offset, places on or near the canvas, anchors of a few bits.
        if (member > 0x10000 || rd32(program, at + 4) != 0 || rd32(program, at + 0x20) != 0 || std::abs(p.x) > 2000 || std::abs(p.y) > 2000 ||
            p.w < 0 || p.w > 2000 || p.h < 0 || p.h > 2000 || ax > 15 || ay > 3)
            return false;
        p.anchor_x = u8(ax), p.anchor_y = u8(ay);
        out.push_back(p);
    }
    return rows >= 4;
}

} // namespace

namespace {
float g_wide_push = 96.0f;
// Touch screens: each side's lower places, their move (+ right) and the box they took (0 left, 1 right).
float g_touch_shift[2] = {0, 0};
DisplayRect g_lower[2] = {};
bool g_lower_any[2] = {false, false};
int lower_side(const DisplayPlace& p) { return p.y < 240 || !(p.anchor_x & 4) ? -1 : (p.anchor_x & 8) ? 1 : 0; }
void note_lower(int side, const DisplayRect& r) {
    DisplayRect& b = g_lower[side];
    if (!g_lower_any[side]) {
        b = r, g_lower_any[side] = true;
        return;
    }
    const float x0 = std::min(b.x, r.x), y0 = std::min(b.y, r.y);
    const float x1 = std::max(b.x + b.w, r.x + r.w), y1 = std::max(b.y + b.h, r.y + r.h);
    b = {x0, y0, x1 - x0, y1 - y0};
}
} // namespace
void set_wide_push(float units) { g_wide_push = units; }
// Ours: a half of two side by side wider than 16:9's 426.667 by `g_half_extra`: its parts by where they stand in the half at 16:9.
float g_half_extra = 0;
void set_half_extra(float units) { g_half_extra = std::max(0.0f, units); }
void set_touch_shift(float right, float left) { g_touch_shift[1] = -right, g_touch_shift[0] = left; }
DisplayRect take_lower_box(bool right_side) {
    const int side = right_side ? 1 : 0;
    const DisplayRect r = g_lower_any[side] ? g_lower[side] : DisplayRect{0, 0, 0, 0};
    g_lower_any[side] = false;
    return r;
}

float place_x(const DisplayPlace& p, bool wide) {
    float x = float(p.x);
    if (wide && (p.anchor_x & 4)) x += (p.anchor_x & 8) ? g_wide_push : -g_wide_push;
    if (g_half_extra > 0) {
        // (x + 106.667: the place in the half at 16:9; the left third keeps to the half's left edge, the right third to its right
        // edge, the middle third to its middle)
        const float h = x + 320.0f / 3.0f;
        x -= h < 426.667f / 3 ? g_half_extra : h < 426.667f * 2 / 3 ? g_half_extra / 2 : 0.0f;
    }
    if (const int side = lower_side(p); side >= 0) {
        note_lower(side, {x, float(p.y), 0, 0});
        x += g_touch_shift[side];
    }
    return x;
}


namespace {

namespace ee = gt3r::ee;
// VU0's products and sums: each rounded toward zero.
u32 vu_mul(u32 a, u32 b) { return ee::from_double(ee::to_double(a) * ee::to_double(b), ee::Round::Chop); }
u32 vu_add(u32 a, u32 b) { return ee::add(a, b, ee::Round::Chop); }
float host(u32 b) { return ee::to_host(b); }
// The canvas' edges as the program passes them: 0, 640, and with the wide flag -106.66666 (0xC2D55554) and 746.66666
// (0x443AAAAA); other sides of ours as they are.
constexpr u32 kWideLeft = 0xC2D55554u, kWideRight = 0x443AAAAAu;
bool is_wide(float side) { return std::fabs(side - 320.0f / 3) < 0.01f; }
float side_left(float side) { return side <= 0.001f ? 0.0f : is_wide(side) ? host(kWideLeft) : -side; }
float side_right(float side) { return side <= 0.001f ? 640.0f : is_wide(side) ? host(kWideRight) : 640 + side; }

} // namespace

DisplayFrame single_frame(float side) {
    DisplayFrame f;
    f.left = side_left(side), f.right = side_right(side);
    return f;
}

DisplayFrame stacked_frame(int half, float side) {
    DisplayFrame f;
    f.left = side_left(side), f.right = side_right(side);
    f.top = half == 0 ? -10.0f : 0.0f, f.bottom = f.top + 240, f.height = 224;
    return f;
}

DisplayFrame side_by_side_frame(float side) {
    DisplayFrame f;
    f.left = side_left(side), f.right = 320, f.width = 320;
    return f;
}

FramePlace frame_place(const DisplayFrame& f, float x, float y) {
    // The projection (0x39BB38, on the FPU): 2 / (r - l), 2 / (t - b), (l + r) / (l - r), (b + t) / (b - t); moved up by the
    // shift (0x4A7844 on VU0: the row's y times -shift, plus the row's translation).
    const u32 l = ee::from_host(f.left), r = ee::from_host(f.right), b = ee::from_host(f.bottom), t = ee::from_host(f.top);
    const u32 two = ee::from_host(2.0f);
    const u32 m00 = ee::div(two, ee::sub(r, l)), m11 = ee::div(two, ee::sub(t, b));
    const u32 m30 = ee::div(ee::add(l, r), ee::sub(l, r));
    u32 m31 = ee::div(ee::add(b, t), ee::sub(b, t));
    if (f.shift_y != 0) m31 = vu_add(vu_mul(m11, ee::from_host(-f.shift_y)), m31);
    // The place through it on VU0 (0x44DCC0: w stays 1, so the divide by w and the clamp leave it), then to pixels on the FPU.
    const u32 nx = vu_add(vu_mul(ee::from_host(x), m00), m30), ny = vu_add(vu_mul(ee::from_host(y), m11), m31);
    const u32 one = ee::from_host(1.0f), half = ee::from_host(0.5f);
    FramePlace p;
    p.x = host(ee::mul(ee::mul(ee::add(nx, one), ee::from_int(f.width)), half));
    p.y = host(ee::mul(ee::mul(ee::sub(one, ny), ee::from_int(f.height)), half));
    return p;
}

TextStart text_start(const DisplayFrame& f, float x, float y, int flags, float width, int ascent, int line_height, float scale_y) {
    const FramePlace p = frame_place(f, x, y);
    const int ix = int(std::trunc(p.x)), iy = int(std::trunc(p.y));
    TextStart s;
    const u32 w = ee::from_host(width);
    switch (flags & 3) {
    case 2: s.x = host(ee::sub(ee::from_int(ix), w)); break; // (the box 0 .. ix, the line at its right)
    case 3: s.x = host(ee::add(ee::from_int(ix - 320), ee::mul(ee::sub(ee::from_int(640), w), ee::from_host(0.5f)))); break; // (ix - 320 .. ix + 320, centered)
    case 1: s.x = 0; break;
    default: s.x = float(ix); break;
    }
    s.top = iy;
    const u32 sy = ee::from_host(scale_y);
    if ((flags & 12) == 0) s.top -= ee::to_int(ee::mul(ee::from_int(ascent), sy));
    else if ((flags & 12) == 12) s.top -= ee::to_int(ee::mul(ee::from_int(line_height >> 1), sy));
    return s;
}

float frame_to_canvas_x(const DisplayFrame& f, float px) { return f.left + px * (f.right - f.left) / float(f.width); }
float frame_to_canvas_y(const DisplayFrame& f, float py) { return f.top + py * (f.bottom - f.top) / float(f.height); }

DisplayRect place_rect(const DisplayPlace& p, float w, float h, bool wide) {
    if (p.w > 0) w = float(p.w);
    if (p.h > 0) h = float(p.h);
    DisplayRect r;
    r.w = w, r.h = h;
    const float x = place_x(p, wide), y = float(p.y);
    const int ax = p.anchor_x & 3, ay = p.anchor_y & 3;
    r.x = ax == 0 ? x : ax == 1 ? x - w : x - w * 0.5f;
    r.y = ay == 0 ? y : ay == 1 ? y - h : y - h * 0.5f;
    if (const int side = lower_side(p); side >= 0) note_lower(side, {r.x - g_touch_shift[side], r.y, r.w, r.h});
    return r;
}

const DisplayPlace* DisplayLayout::find(u32 member) const {
    for (const DisplayPlace& p : places)
        if (p.member == member) return &p;
    return nullptr;
}

DisplayLayout read_single_race_layout(ByteSpan program, u32 load_address) {
    DisplayLayout l;
    if (!read_table(program, load_address, kTableCommon, l.places) || !read_table(program, load_address, kTableTimes, l.places)) l.places.clear();
    // The tables of this release name the position, the lap count and the map.
    if (!l.find(element::kPosition) || !l.find(element::kLapCount) || !l.find(element::kMap)) l.places.clear();
    return l;
}

DisplayLayout read_total_race_layout(ByteSpan program, u32 load_address) {
    DisplayLayout l;
    if (!read_table(program, load_address, kTableCommon, l.places) || !read_table(program, load_address, kTableTotal, l.places)) l.places.clear();
    if (!l.find(element::kLapCount) || !l.find(element::kTotalTime) || !l.find(element::kBestTime) || l.find(element::kLastTime)) l.places.clear();
    return l;
}

DisplayLayout read_mode1_layout(ByteSpan program, u32 load_address) {
    DisplayLayout l;
    if (!read_table(program, load_address, kTableMode1, l.places)) l.places.clear();
    if (!l.find(element::kPosition) || !l.find(element::kTotalTime) || l.find(element::kBestTime)) l.places.clear();
    return l;
}

DisplayLayout read_split_layout(ByteSpan program, u32 load_address, bool side_by_side) {
    DisplayLayout l;
    if (!read_table(program, load_address, side_by_side ? kTableSide : kTableStacked, l.places)) l.places.clear();
    if (!l.find(element::kPosition) || !l.find(element::kMap) || !l.find(element::kLapTime) || l.find(element::kLapCount)) l.places.clear();
    return l;
}

std::string format_total_time(s64 ms) {
    if (ms < 0 || ms >= s64(100) * 3600000) return "\x7F:\x7F\x7F'\x7F\x7F.\x7F\x7F\x7F";
    char b[32];
    std::snprintf(b, sizeof b, "%d:%02d'%02d.%03d", int(ms / 3600000), int(ms / 60000 % 60), int(ms / 1000 % 60), int(ms % 1000));
    return b;
}

namespace {

float f32_at(ByteSpan d, size_t o) {
    float f;
    std::memcpy(&f, d.data() + o, 4);
    return f;
}
// A picture's name at an address of the program: letters, digits and underscores.
std::string name_at(ByteSpan program, u32 load_address, u32 address) {
    std::string s;
    if (address < load_address) return s;
    for (size_t o = address - load_address; o < program.size() && program[o] && s.size() < 32; ++o) {
        const char c = char(program[o]);
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return {};
        s += c;
    }
    return s;
}
// Rows of {f32 limit (the last: 0x7FFFFFFF), f32 max, [f32 min,] u32 -> name}.
std::vector<DialFace> read_faces(ByteSpan program, u32 load_address, u32 address, bool with_min, const std::string& prefix) {
    std::vector<DialFace> out;
    address = table_at(program, load_address, address);
    if (address < load_address) return out;
    const size_t row = with_min ? 16 : 12;
    for (size_t at = address - load_address; at + row <= program.size() && out.size() < 16; at += row) {
        DialFace f;
        const bool last = rd32(program, at) == 0x7FFFFFFFu;
        f.limit = last ? 1e30f : f32_at(program, at);
        f.max = f32_at(program, at + 4);
        f.min = with_min ? f32_at(program, at + 8) : 0.0f;
        // A speedometer's row names its picture ("speed_240km"); a rev counter's the number in
        // its picture's name ("8000": rev_8000).
        f.picture = name_at(program, load_address, rd32(program, at + row - 4));
        if (f.picture.empty() || !(f.max > f.min) || f.max > 1e6f) return {};
        if (with_min && f.picture.rfind(prefix, 0) != 0) f.picture = prefix + f.picture; // (Spec II's name "rev_4000" whole)
        else if (f.picture.rfind(prefix, 0) != 0) return {};
        out.push_back(std::move(f));
        if (last) return out;
    }
    return {};
}

} // namespace

std::vector<DialFace> read_rev_faces(ByteSpan program, u32 load_address) { return read_faces(program, load_address, kRevFaces, true, "rev_"); }
std::vector<DialFace> read_speed_faces(ByteSpan program, u32 load_address, bool mph) {
    return read_faces(program, load_address, mph ? kSpeedFacesMph : kSpeedFacesKmh, false, "speed_");
}
const DialFace* pick_face(const std::vector<DialFace>& faces, float value) {
    for (const DialFace& f : faces)
        if (value <= f.limit) return &f;
    return faces.empty() ? nullptr : &faces.back();
}
float rev_dial_maximum(float rev_limit) { return std::floor((rev_limit + 900.0f) / 1000.0f) * 1000.0f; }
float needle_angle(float value, float min, float max, float a0, float a1) {
    const float a = a0 + (a1 - a0) * (value - min) / std::max(max - min, 1e-6f);
    return std::clamp(a, a0, a1 + 2.0f) + 90.0f;
}
DisplayPlace boost_gauge_place(bool nitrous) {
    constexpr int C = 320, B = 452; // (the driver's panel's middle and bottom)
    return {0x964, C + 175 + (nitrous ? 8 : 0), B - 21, 54, 54, 0, 1};
}

std::string format_lap_time(s64 ms) {
    if (ms < 0 || ms > 359999998) return "\x7F'\x7F\x7F.\x7F\x7F\x7F";
    ms = std::min<s64>(ms, 999 * 60000 + 59999);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%d'%02d.%03d", int(ms / 60000), int(ms / 1000 % 60), int(ms % 1000));
    return buf;
}

float rev_bar_fraction(float rpm, float red_line) {
    if (red_line <= 0) return 0;
    return std::floor(40.0f * std::clamp(0.7f * rpm / red_line, 0.0f, 1.0f)) / 40.0f;
}

Blinker::Blinker(float period_s, float duty_share, float rise_s, float fall_s)
    : period(period_s), duty(duty_share), rise(1.0f / rise_s), fall(1.0f / fall_s) {}

void Blinker::step(float dt) {
    bool lit = on;
    if (count != 0) {
        phase += dt;
        if (phase > period) {
            phase -= std::floor(phase / period) * period;
            if (count > 0) --count;
        }
        lit = phase < duty * period;
    }
    level = std::clamp(level + (lit ? rise : -fall) * dt, 0.0f, 1.0f);
}

Blinker suggested_gear_blinker() { return Blinker(0.15f, 0.33f, 0.02f, 0.06f); }
Blinker shift_lamp_blinker() { return Blinker(0.15f, 0.2f, 0.02f, 0.15f); }

int odometer_figure(u32 meters, bool miles) {
    const u32 tenths = std::min<u32>(meters / (miles ? 160u : 100u), 999'999'999);
    return int(std::min<u32>(tenths / 10, 999'999));
}

Rgba8 gs_color(u32 c, float opacity) {
    auto ch = [](u32 v) { return u8(std::min(255u, v * 255u / 128u)); };
    Rgba8 o;
    o.r = ch(c & 0xFF), o.g = ch((c >> 8) & 0xFF), o.b = ch((c >> 16) & 0xFF);
    o.a = u8(std::clamp(float(ch(c >> 24)) * opacity, 0.0f, 255.0f));
    return o;
}

void CourseMap::map(float x, float z, float& px, float& py) const {
    const float r = rotation * 3.14159265f / 180.0f, dx = x - center_x, dz = z - center_z;
    px = float(image.width) * 0.5f + scale * (dx * std::cos(r) - dz * std::sin(r));
    py = float(image.height) * 0.5f + scale * (dx * std::sin(r) + dz * std::cos(r));
}

CourseMap CourseMap::parse(ByteSpan d) {
    CourseMap m;
    if (d.size() < 0x30 || !gt3r::has_magic(d, "GTCM")) return m;
    std::memcpy(&m.center_x, d.data() + 0x18, 4);
    std::memcpy(&m.center_z, d.data() + 0x1C, 4);
    std::memcpy(&m.scale, d.data() + 0x20, 4);
    std::memcpy(&m.rotation, d.data() + 0x24, 4);
    const u32 tex = rd32(d, 0x28);
    if (tex < 0x30 || tex + 0x40 > d.size() || !gt3r::has_magic(d.subspan(tex), "Tex1") || !(m.scale > 0)) return m;
    try {
        const ByteSpan sub = d.subspan(tex);
        const gt3r::Tex1 set = gt3r::Tex1::parse(sub);
        if (set.textures.empty()) return m;
        gt3r::GsMemory gs;
        set.upload(sub, gs);
        m.image = set.decode(gs, 0);
        if (auto replacement = gt3r::texture_pack::pcsx2_ui_picture(set, gs, 0)) m.shown = std::move(*replacement);
    } catch (const std::exception&) {
        m.image = {}, m.shown = {};
    }
    return m;
}

} // namespace gt4r::race
