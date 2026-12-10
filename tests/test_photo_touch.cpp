// Fingers on the photo page's map (src/gt4r/app/photo_touch.h): the pinch, a held finger's wait, the course's point under a
// finger. No game data.

#include "test_framework.h"

#include "gt4r/app/photo_touch.h"

using gt4r::MapPinch;

// One finger is not the pinch's; a second on the map makes it, the length then the base; the length follows the spread; a let go
// ends it, and a finger down while one of the pair is still down starts nothing.
TEST(photo_touch_pinch_follows_the_spread) {
    MapPinch p;
    MapPinch::Got g = p.event(1, 100, 100, true, false, true, 200);
    CHECK(!g.ours && !g.started && p.n == 1 && !p.on);
    CHECK(!p.event(1, 104, 100, false, false, false, 0).ours); // (its moves stay the map's or the pages')
    g = p.event(2, 204, 100, true, false, true, 200);
    CHECK(g.ours && g.started && p.on && p.x0 == 100 && p.y0 == 100);
    // Spread from 100 to 200: half the length; to 50: twice it.
    g = p.event(2, 304, 100, false, false, false, 0);
    CHECK(g.ours && g.length && *g.length == 100);
    g = p.event(1, 254, 100, false, false, false, 0);
    CHECK(g.length && *g.length == 400);
    // The first let go: the pinch's (ended); the other still down keeps it on, and a new finger does not join.
    g = p.event(1, 254, 100, false, true, false, 0);
    CHECK(g.ours && g.ended && p.n == 1 && p.on);
    CHECK(!p.event(3, 150, 100, true, false, true, 200).ours && p.n == 1);
    g = p.event(2, 304, 100, false, true, false, 0);
    CHECK(g.ours && g.ended && p.n == 0 && !p.on);
}

// A finger that goes down off the map, or a third, is not the pinch's.
TEST(photo_touch_pinch_only_on_the_map) {
    MapPinch p;
    CHECK(!p.event(1, 100, 100, true, false, false, 200).ours && p.n == 0);
    p.event(1, 100, 100, true, false, true, 200);
    CHECK(!p.event(2, 900, 100, true, false, false, 200).started && !p.on);
    CHECK(p.event(3, 120, 100, true, false, true, 200).started);
    CHECK(!p.event(4, 140, 100, true, false, true, 200).ours && p.n == 2);
}

// A finger held still on the map waits kMapSettle sixtieths; moved or let go, it acts at once.
TEST(photo_touch_map_hold_waits_for_a_pinch) {
    CHECK(!gt4r::map_hold_acts(false, false, 1) && !gt4r::map_hold_acts(false, false, gt4r::kMapSettle - 1));
    CHECK(gt4r::map_hold_acts(false, false, gt4r::kMapSettle));
    CHECK(gt4r::map_hold_acts(true, false, 1) && gt4r::map_hold_acts(false, true, 1));
}

// The middle of the map is its center; its corners are half its span off.
TEST(photo_touch_map_point) {
    const SDL_FRect map{100, 50, 200, 100};
    gt4r::photo::Vec2 at = gt4r::map_point(map, 10, 20, 400, 200, 200, 100);
    CHECK(at.x == 10 && at.z == 20);
    at = gt4r::map_point(map, 10, 20, 400, 200, 100, 50);
    CHECK(at.x == -190 && at.z == -80);
    at = gt4r::map_point(map, 10, 20, 400, 200, 250, 125);
    CHECK(at.x == 110 && at.z == 70);
}
