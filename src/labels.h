// Where the label of every start area goes on the deploy screen. No game code here: tested by src/test_zones.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
struct LabelSlot { float x, y; int area; };                             // a deploy slot on the screen (y grows upwards), and its area
struct LabelBox { float x0, y0, x1, y1; };                              // a part of the screen where no label should be
constexpr float LABEL_W = 260, LABEL_H = 44;
inline bool LabelCovers(float x, float y, const LabelSlot& s, float r) {  // the label's box and the slot's circle
    float dx = std::max(fabsf(s.x - x) - LABEL_W / 2, 0.f), dy = std::max(fabsf(s.y - y) - LABEL_H / 2, 0.f); return dx * dx + dy * dy < r * r;
}
inline bool LabelsMeet(float x, float y, const LabelSlot& o) { return fabsf(o.x - x) < LABEL_W + 4 && fabsf(o.y - y) < LABEL_H + 4; }
// Above the area if there is room, else right, left or below, moved along until it hides no slot (circles of radius r), no
// other label and nothing of `keep`; where that is impossible, the place that hides least. Labels are placed from top to bottom.
inline std::vector<LabelSlot> PlaceLabels(const std::vector<LabelSlot>& s, int areas, float r, const std::vector<LabelBox>& keep) {
    struct Area { float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; int a = 0; }; std::vector<Area> v(areas); std::vector<LabelSlot> out;
    for (int a = 0; a < areas; a++) v[a].a = a;
    for (auto& p : s) if (p.area >= 0 && p.area < areas) { auto& b = v[p.area]; b.x0 = std::min(b.x0, p.x); b.x1 = std::max(b.x1, p.x); b.y0 = std::min(b.y0, p.y); b.y1 = std::max(b.y1, p.y); }
    std::stable_sort(v.begin(), v.end(), [](const Area& a, const Area& b) { return a.y1 > b.y1; });
    for (auto& b : v) {
        if (b.x0 > b.x1) continue;                                       // no slots
        const float mx = (b.x0 + b.x1) / 2, my = (b.y0 + b.y1) / 2, gap = 4; LabelSlot best{mx, my, b.a}; float least = 1e18f;
        for (int where = 0; where < 4; where++) for (int k = -8; k <= 8; k++) {
            const float move = k * (LABEL_H + 6) / 2; float x = mx, y = my;
            if (where == 0 || where == 3) { if (k < 0) continue; y = where ? b.y0 - r - LABEL_H / 2 - gap - move : b.y1 + r + LABEL_H / 2 + gap + move; }
            else { x = where == 1 ? b.x1 + r + LABEL_W / 2 + gap : b.x0 - r - LABEL_W / 2 - gap; y += move; }
            float cost = where * 6 + fabsf(move);
            for (auto& p : s) if (LabelCovers(x, y, p, r)) cost += 1000;
            for (auto& o : out) if (LabelsMeet(x, y, o)) cost += 4000;
            for (auto& q : keep) if (x + LABEL_W / 2 > q.x0 && x - LABEL_W / 2 < q.x1 && y + LABEL_H / 2 > q.y0 && y - LABEL_H / 2 < q.y1) cost += 2000;
            if (cost < least) { least = cost; best = {x, y, b.a}; }
        }
        out.push_back(best);
    }
    return out;
}
