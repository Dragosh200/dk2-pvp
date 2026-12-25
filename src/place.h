// Where the host may put a start area. No game code here: tested by src/test_place.cpp.
#pragma once
#include "zones.h"
struct Spot { float x, z; };
// The ground of a map in the cells of the game's pathfinder (25 cm): where a troop fits, and can walk to from the map's own
// deploy slots, so that no area ends up behind a wall nobody can pass.
struct Ground {
    static constexpr float CELL = .25f; static constexpr int BODY = 1;   // cells kept free around a troop on every side
    int w = 0, h = 0; std::vector<uint8_t> ok;
    float x(int i) const { return (i - w / 2 + .5f) * CELL; }
    float z(int j) const { return (j - h / 2 + .5f) * CELL; }
    int col(float v) const { return (int)floorf(v / CELL) + w / 2; }
    int row(float v) const { return (int)floorf(v / CELL) + h / 2; }
    bool at(int i, int j) const { return i >= 0 && j >= 0 && i < w && j < h && ok[(size_t)j * w + i]; }
    bool fits(Spot p) const { return at(col(p.x), row(p.z)); }
    // The nearest good cell at most `reach` metres away, -1 = none.
    int nearest(Spot p, float reach) const {
        const int n = (int)(reach / CELL) + 1, c = col(p.x), r = row(p.z); int best = -1; float least = reach * reach;
        for (int j = r - n; j <= r + n; j++) for (int i = c - n; i <= c + n; i++) if (at(i, j)) {
            float dx = x(i) - p.x, dz = z(j) - p.z, d = dx * dx + dz * dz; if (d <= least) { least = d; best = j * w + i; }
        }
        return best;
    }
    // blocked(i, j): no troop can stand in this cell.
    template <class F> void init(int width, int height, const std::vector<Spot>& starts, F blocked) {
        w = std::max(0, width); h = std::max(0, height); ok.assign((size_t)w * h, 0); std::vector<uint8_t> wall((size_t)w * h);
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) wall[(size_t)j * w + i] = blocked(i, j);
        for (int j = BODY; j < h - BODY; j++) for (int i = BODY; i < w - BODY; i++) {
            bool free = true; for (int b = -BODY; b <= BODY && free; b++) for (int a = -BODY; a <= BODY && free; a++) free = !wall[(size_t)(j + b) * w + i + a];
            ok[(size_t)j * w + i] = free;
        }
        std::vector<uint8_t> seen((size_t)w * h); std::vector<int> todo;
        for (auto& s : starts) if (int c = nearest(s, 1.5f); c >= 0 && !seen[c]) { seen[c] = 1; todo.push_back(c); }
        while (!todo.empty()) {
            int c = todo.back(); todo.pop_back(); const int i = c % w, j = c / w, next[4][2] = {{i + 1, j}, {i - 1, j}, {i, j + 1}, {i, j - 1}};
            for (auto& n : next) if (at(n[0], n[1]) && !seen[(size_t)n[1] * w + n[0]]) { seen[(size_t)n[1] * w + n[0]] = 1; todo.push_back(n[1] * w + n[0]); }
        }
        ok = seen;
    }
};
constexpr float SLOT_GAP = .85f;                                        // two troops side by side
// Moves the slots of one area so that its middle comes to `to`. They keep their places around the middle as well as the
// ground allows: every slot takes the nearest free spot that can be walked to from the middle, so none lands in the next
// room. `shape` = the slots as they were when the move began. False, and nothing changed: there is no room.
inline bool PlaceArea(const Ground& g, std::vector<ZoneSlot>& slots, const std::vector<ZoneSlot>& shape, int area, Spot to, const std::vector<Spot>& taken = {}) {
    std::vector<int> mine; float mx = 0, mz = 0; if (shape.size() != slots.size()) return false;
    for (int i = 0; i < (int)shape.size(); i++) if (shape[i].zone == area) { mine.push_back(i); mx += shape[i].x; mz += shape[i].z; }
    if (mine.empty()) return false;
    mx /= mine.size(); mz /= mine.size(); float far = 0;
    auto off = [&](int i) { return hypotf(shape[i].x - mx, shape[i].z - mz); };
    for (int i : mine) far = std::max(far, off(i));
    const int from = g.nearest(to, 2); if (from < 0) return false;
    // Everything within reach of the middle, without leaving the circle the area needs.
    const float circle = far + 2.5f; std::vector<uint8_t> seen(g.ok.size()); std::vector<int> cells{from}; seen[from] = 1;
    for (size_t k = 0; k < cells.size(); k++) {
        const int i = cells[k] % g.w, j = cells[k] / g.w, next[4][2] = {{i + 1, j}, {i - 1, j}, {i, j + 1}, {i, j - 1}};
        for (auto& n : next) {
            if (!g.at(n[0], n[1]) || hypotf(g.x(n[0]) - to.x, g.z(n[1]) - to.z) > circle) continue;
            const int c = n[1] * g.w + n[0]; if (!seen[c]) { seen[c] = 1; cells.push_back(c); }
        }
    }
    std::vector<Spot> used = taken; for (int i = 0; i < (int)slots.size(); i++) if (shape[i].zone != area) used.push_back({slots[i].x, slots[i].z});
    auto room = [&](Spot p) { for (auto& u : used) if (hypotf(u.x - p.x, u.z - p.z) < SLOT_GAP) return false; return true; };
    std::sort(mine.begin(), mine.end(), [&](int a, int b) { float x = off(a), y = off(b); return x != y ? x < y : a < b; });
    std::vector<Spot> found;
    for (int i : mine) {
        const Spot want{to.x + shape[i].x - mx, to.z + shape[i].z - mz}; Spot best = want; float least = 1e18f;
        if (const int c = g.fits(want) ? g.row(want.z) * g.w + g.col(want.x) : -1; c < 0 || !seen[c] || !room(want))
            for (int k : cells) { const Spot p{g.x(k % g.w), g.z(k / g.w)}; const float d = hypotf(p.x - want.x, p.z - want.z); if (d < least && room(p)) { least = d; best = p; } }
        else least = 0;
        if (least > 1e17f) return false;
        used.push_back(best); found.push_back(best);
    }
    for (size_t k = 0; k < mine.size(); k++) { slots[mine[k]].x = found[k].x; slots[mine[k]].z = found[k].z; }
    return true;
}
// The middle of an area, and how far apart the closest slots of two sides are (metres; 0 = there are no two sides).
inline Spot AreaMiddle(const std::vector<ZoneSlot>& s, int area) { Spot m{0, 0}; int n = 0; for (auto& a : s) if (a.zone == area) { m.x += a.x; m.z += a.z; n++; } if (n) { m.x /= n; m.z /= n; } return m; }
inline float SidesApart(const std::vector<ZoneSlot>& s, const std::vector<StartArea>& v) {
    float best = 1e9f; auto side = [&](const ZoneSlot& a) { return a.zone >= 0 && a.zone < (int)v.size() ? v[a.zone].side : -1; };
    for (size_t i = 0; i < s.size(); i++) for (size_t j = 0; j < i; j++) if (int a = side(s[i]), b = side(s[j]); a >= 0 && b >= 0 && a != b) best = std::min(best, hypotf(s[i].x - s[j].x, s[i].z - s[j].z));
    return best > 1e8f ? 0 : best;
}
