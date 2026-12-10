#pragma once

// Fingers on the photo page's map (ours; app/screen_photo.cpp, docs/formats/photo.md "Touch"): the pinch made by two of them,
// when a single finger held there starts to act, and the course's point under a finger.

#include "base/bytes.h"
#include "gt4r/photo/photo_course.h"

#include <SDL3/SDL_rect.h>

#include <algorithm>
#include <cmath>
#include <optional>

namespace gt4r {

// Sixtieths a finger held still on the map waits before it moves the car or the camera: a second finger down meanwhile makes the
// pair a pinch and the first one moves nothing. A finger that moves past the tap's slop, or is let go, acts at once.
constexpr int kMapSettle = 6;
inline bool map_hold_acts(bool moved, bool up, int held) { return moved || up || held >= kMapSettle; }

// The course's point (x across, z down the map) under (x, y), UI units, on the map drawn at `map`: the map's middle is
// (center_x, center_z) and it shows span_x metres across, span_z down.
inline photo::Vec2 map_point(const SDL_FRect& map, float center_x, float center_z, float span_x, float span_z, float x, float y) {
    return {center_x + ((x - map.x) / map.w - 0.5f) * span_x, center_z + ((y - map.y) / map.h - 0.5f) * span_z};
}

// Two fingers on the map: the length it shows follows their spread.
struct MapPinch {
    int n = 0;         // fingers down on the map
    bool on = false;   // two of them: the pinch
    bool live = false; // the first still down (a second may start the pinch)
    u64 id[2]{};
    float x[2]{}, y[2]{}, x0 = 0, y0 = 0, d0 = 1, length0 = 0;

    struct Got {
        bool ours = false;           // the event was the pinch's (the map's own finger and the pages get nothing of it)
        bool started = false;        // this finger made the pair a pinch
        bool ended = false;          // a pinch's finger let go
        std::optional<float> length; // the map's length for the spread now
    };
    // A finger's event at (x, y): down (`on_map`: it went down on the live map; `length_now`: the map's length then), a move, or
    // up. The first finger alone is not the pinch's: it stays the map's or the pages'.
    Got event(u64 finger, float px, float py, bool down, bool up, bool on_map, float length_now) {
        int i = n > 0 && id[0] == finger ? 0 : n > 1 && id[1] == finger ? 1 : -1;
        Got g;
        if (down) {
            if (i >= 0 || n >= 2 || !on_map) return g;
            if (n == 1 && !live) return g; // (a finger let go of the map's pair still down)
            i = n++;
            id[i] = finger, x[i] = px, y[i] = py;
            if (i == 0) {
                x0 = px, y0 = py, live = true;
                return g;
            }
            on = true;
            d0 = spread();
            length0 = length_now;
            g.ours = g.started = true;
            return g;
        }
        if (i < 0) return g;
        x[i] = px, y[i] = py;
        if (on && n == 2) g.length = length0 * d0 / spread();
        g.ours = on;
        if (up) {
            g.ended = on;
            if (i == 0) id[0] = id[1], x[0] = x[1], y[0] = y[1];
            if (--n == 0) *this = {};
            else live = false;
        }
        return g;
    }
    float spread() const { return std::max(std::hypot(x[1] - x[0], y[1] - y[0]), 1.0f); }
};

} // namespace gt4r
