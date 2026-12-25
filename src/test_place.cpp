// Checks moving start areas on a drawn map: walls, a sealed room, a narrow corridor, other areas.
#include "place.h"
#include <cstdio>
static int errors = 0;
static void Check(bool ok, const char* what) { if (!ok) { errors++; printf("FAIL %s\n", what); } }
// 40 x 40 m. A wall along x = 0 with a gap at z = 8..10, and a sealed room (12..18, 12..18).
static bool Wall(float x, float z) {
    if (fabsf(x) < .3f && !(z > 8 && z < 10)) return true;
    const bool in = x > 12 && x < 18 && z > 12 && z < 18, inner = x > 12.5f && x < 17.5f && z > 12.5f && z < 17.5f; return in && !inner;
}
int main() {
    Ground g; const int W = 160; std::vector<Spot> starts{{-10, -10}, {-9, -10}};
    g.w = g.h = W; g.init(W, W, starts, [&](int i, int j) { return Wall((i - W / 2 + .5f) * .25f, (j - W / 2 + .5f) * .25f); });
    Check(g.fits({-10, -10}) && g.fits({10, -10}), "open ground on both sides of the gap");
    Check(!g.fits({0, 0}) && !g.fits({.4f, 0}) && !g.fits({15, 15}) && !g.fits({30, 0}), "walls, beside a wall, a sealed room, off the map");
    std::vector<ZoneSlot> s; for (int i = 0; i < 6; i++) s.push_back({(unsigned)i + 1, -10.f + i % 3, -10.f + i / 3, true, 0});
    for (int i = 0; i < 4; i++) s.push_back({(unsigned)i + 7, 8.f + i % 2, -8.f + i / 2, true, 1});
    const auto shape = s;
    Check(PlaceArea(g, s, shape, 0, {-9, 5}) && fabsf(AreaMiddle(s, 0).x + 9) < .01f && fabsf(AreaMiddle(s, 0).z - 5) < .01f, "a free place is taken exactly");
    for (int i = 0; i < 6; i++) Check(fabsf((s[i].x - s[0].x) - (shape[i].x - shape[0].x)) < .01f && fabsf((s[i].z - s[0].z) - (shape[i].z - shape[0].z)) < .01f, "the shape is kept");
    for (int i = 6; i < 10; i++) Check(s[i].x == shape[i].x && s[i].z == shape[i].z, "other areas stay");
    const auto before = s;
    Check(!PlaceArea(g, s, shape, 0, {15, 15}), "the sealed room is refused"); Check(!PlaceArea(g, s, shape, 0, {100, 0}), "off the map is refused"); Check(!PlaceArea(g, s, shape, 5, {-9, 5}), "an area that does not exist");
    bool same = true; for (size_t i = 0; i < s.size(); i++) same = same && s[i].x == before[i].x && s[i].z == before[i].z; Check(same, "a refused move changes nothing");
    int moved = 0, refused = 0;
    for (float x = -21; x <= 21; x += .5f) for (float z = -21; z <= 21; z += .5f) for (int a = 0; a < 2; a++) {
        auto t = shape; if (!PlaceArea(g, t, shape, a, {x, z}, {{5, 5}})) { refused++; continue; }
        moved++; const Spot m = {x, z};
        for (size_t i = 0; i < t.size(); i++) {
            if (t[i].zone != a) continue;
            Check(g.fits({t[i].x, t[i].z}), "a slot where a troop fits"); Check(hypotf(t[i].x - 5, t[i].z - 5) >= SLOT_GAP - .001f, "nobody else's place");
            Check(hypotf(t[i].x - m.x, t[i].z - m.z) < 5, "near the place that was asked for");
            for (size_t j = 0; j < t.size(); j++) if (j != i) Check(hypotf(t[i].x - t[j].x, t[i].z - t[j].z) >= SLOT_GAP - .001f, "slots apart");
            // Next to the long wall everything stays on one side of it.
            if (fabsf(x) > 1 && fabsf(x) < 2 && z < 0) Check((t[i].x < 0) == (x < 0), "not through the wall");
        }
    }
    Check(moved > 1000 && refused > 50, "the sweep did something");
    std::vector<StartArea> v{{0, 0, 0, 6, 6}, {0, 0, 1, 4, 4}}; Check(fabsf(SidesApart(shape, v) - hypotf(16, 1)) < .01f, "distance between the sides"); v[1].side = 0; Check(SidesApart(shape, v) == 0, "only one side");
    // One side (terrorists: everybody else attacks): every slot is in an area of side 0.
    ZoneResult r; auto one = shape; auto areas = MakeAreas(one, 1, nullptr, &r); Check(r.zones == 1 && areas.size() == 2, "one side"); for (auto& a : areas) Check(a.side == 0, "one side owns all"); for (auto& a : one) Check(a.zone >= 0, "every slot in an area");
    printf("moving start areas: %d moves, %d refused: %s\n", moved, refused, errors ? "FAILED" : "OK"); return errors != 0;
}
