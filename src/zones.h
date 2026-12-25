// Splits a map's deploy slots into start areas, one or more per side. No game code here: tested by src/test_zones.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
struct ZoneSlot { unsigned id; float x, z; bool open; int zone; };       // open: any troop may use it (no concealment, mobility or unit rule)
struct ZoneResult { int zones = 0; float distance = 0; int smallest = 0; };  // distance between the two closest slots of different zones, metres; smallest: open slots per player
// Slots closer than 4 m belong together. Of all ways to pick n groups as centres (every other group joins the nearest one),
// the best has the most open slots in its smallest zone, counting up to 4 per player, and then the largest gap between zones.
// A map with fewer groups than zones is split slot by slot (bySlot).
// need[z] = how many players share zone z (nullptr: one each); a team with more players gets the zone with more slots.
inline int ZoneLow(const int* size, const int* need, int n) {            // open slots per player where they are fewest
    int a[4], b[4], low = 1 << 30; for (int z = 0; z < n; z++) { a[z] = size[z]; b[z] = need ? need[z] : 1; }
    std::sort(a, a + n); std::sort(b, b + n); for (int z = 0; z < n; z++) low = std::min(low, a[z] / b[z]);
    return low;
}
inline ZoneResult MakeZonesBy(std::vector<ZoneSlot>& s, int n, bool bySlot, const int* need = nullptr) {
    ZoneResult best; for (auto& a : s) a.zone = -1;
    if (n < 2 || n > 4 || (int)s.size() < n) return best;
    std::sort(s.begin(), s.end(), [](const ZoneSlot& a, const ZoneSlot& b) { return a.id < b.id; });
    const int N = (int)s.size();
    auto dist = [&](int a, int b) { return hypotf(s[a].x - s[b].x, s[a].z - s[b].z); };
    std::vector<int> g(N); int G = 0;
    for (int i = 0; i < N; i++) g[i] = -1;
    for (int i = 0; i < N; i++) if (g[i] < 0) {
        std::vector<int> todo{i}; g[i] = G;
        while (!todo.empty()) { int a = todo.back(); todo.pop_back(); for (int b = 0; b < N; b++) if (g[b] < 0 && dist(a, b) < 4) { g[b] = G; todo.push_back(b); } }
        G++;
    }
    if (bySlot || G < n || G > 24) { G = std::min(N, 24); for (int i = 0; i < N; i++) g[i] = std::min(i, G - 1); }
    std::vector<float> gd(G * G, 1e9f);                                   // closest slots of two groups
    for (int a = 0; a < N; a++) for (int b = 0; b < N; b++) { float& d = gd[g[a] * G + g[b]]; d = std::min(d, g[a] == g[b] ? 0 : dist(a, b)); }
    std::vector<int> open(G); int total = 0; for (int i = 0; i < N; i++) if (s[i].open) { open[g[i]]++; total++; }
    int people = 0; for (int z = 0; z < n; z++) people += need ? need[z] : 1;
    const int cap = std::max(1, std::min(4, total / people));
    std::vector<int> pick(n), zone(G), bestZone; for (int i = 0; i < n; i++) pick[i] = i;
    for (;;) {
        int size[4] = {}; float gap = 1e9f;
        for (int a = 0; a < G; a++) {
            int z = 0; for (int k = 1; k < n; k++) if (gd[a * G + pick[k]] < gd[a * G + pick[z]]) z = k;
            zone[a] = z; size[z] += open[a];
        }
        for (int a = 0; a < G; a++) for (int b = 0; b < a; b++) if (zone[a] != zone[b]) gap = std::min(gap, gd[a * G + b]);
        int low = ZoneLow(size, need, n), have = std::min(low, cap), had = std::min(best.smallest, cap);
        if (!best.zones || have > had || (have == had && gap > best.distance + .01f)) { best = {n, gap, low}; bestZone = zone; }
        int k = n - 1; while (k >= 0 && pick[k] == G - n + k) k--;
        if (k < 0) break;
        pick[k]++; for (int j = k + 1; j < n; j++) pick[j] = pick[j - 1] + 1;
    }
    int to[4] = {0, 1, 2, 3};
    if (need && *std::min_element(need, need + n) != *std::max_element(need, need + n)) {   // biggest zone -> most players
        int size[4] = {}, zs[4] = {0, 1, 2, 3}, ps[4] = {0, 1, 2, 3}; for (int a = 0; a < G; a++) size[bestZone[a]] += open[a];
        std::stable_sort(zs, zs + n, [&](int a, int b) { return size[a] > size[b]; }); std::stable_sort(ps, ps + n, [&](int a, int b) { return need[a] > need[b]; });
        for (int i = 0; i < n; i++) to[zs[i]] = ps[i];
    }
    for (int i = 0; i < N; i++) s[i].zone = to[bestZone[g[i]]];
    return best;
}
// Everybody must be able to deploy: when whole groups would leave a player with fewer than 2 open slots (or fewer than
// an equal share, if that is less), the map is split slot by slot instead, provided that helps.
inline ZoneResult MakeZones(std::vector<ZoneSlot>& s, int n, const int* need = nullptr) {
    ZoneResult r = MakeZonesBy(s, n, false, need); if (!r.zones) return r;
    int open = 0, people = 0; for (auto& a : s) open += a.open;
    for (int z = 0; z < n; z++) people += need ? need[z] : 1;
    if (r.smallest >= std::min(2, open / people)) return r;
    auto t = s; ZoneResult q = MakeZonesBy(t, n, true, need);
    if (q.smallest <= r.smallest) return r;
    s = t; return q;
}
// --- What the host hands out on the deploy screen: areas = groups of slots, each with a side. At first the sides are the
// zones above, so nothing changes for a host who touches nothing; a zone made of several groups is several areas.
struct StartArea { float x, z; int side, slots, open; };                 // the middle of its slots; side -1 = nobody starts there
constexpr int MAX_AREAS = 8;
inline std::vector<StartArea> MakeAreas(std::vector<ZoneSlot>& s, int n, const int* need = nullptr, ZoneResult* result = nullptr) {
    ZoneResult r;
    if (n == 1) { std::sort(s.begin(), s.end(), [](const ZoneSlot& a, const ZoneSlot& b) { return a.id < b.id; }); for (auto& a : s) { a.zone = 0; r.zones = 1; r.smallest += a.open; } r.smallest /= need ? std::max(1, need[0]) : 1; }   // everybody on one side
    else r = MakeZones(s, n, need);
    if (result) *result = r;
    std::vector<StartArea> v; if (!r.zones) return v;
    const int N = (int)s.size(); std::vector<int> side(N), g(N); for (int i = 0; i < N; i++) { side[i] = s[i].zone; g[i] = i; }
    auto join = [&](int a, int b) { int from = std::max(g[a], g[b]), to = std::min(g[a], g[b]); for (int& x : g) if (x == from) x = to; };
    auto count = [&] { int c = 0; for (int i = 0; i < N; i++) c += std::find(g.begin(), g.end(), g[i]) - g.begin() == i; return c; };
    auto dist = [&](int a, int b) { return hypotf(s[a].x - s[b].x, s[a].z - s[b].z); };
    for (int a = 0; a < N; a++) for (int b = 0; b < a; b++) if (side[a] == side[b] && g[a] != g[b] && dist(a, b) < 4) join(a, b);
    while (count() > MAX_AREAS) {                                        // the closest two of one side become one
        int x = -1, y = -1; float best = 1e9f;
        for (int a = 0; a < N; a++) for (int b = 0; b < a; b++) if (side[a] == side[b] && g[a] != g[b] && dist(a, b) < best) { best = dist(a, b); x = a; y = b; }
        if (x < 0) break;
        join(x, y);
    }
    std::vector<int> id(N, -1);
    for (int i = 0; i < N; i++) {
        int& k = id[g[i]]; if (k < 0) { k = (int)v.size(); v.push_back({0, 0, side[i], 0, 0}); }
        s[i].zone = k; v[k].x += s[i].x; v[k].z += s[i].z; v[k].slots++; v[k].open += s[i].open;
    }
    for (auto& a : v) { a.x /= a.slots; a.z /= a.slots; }
    return v;
}
// A click on an area gives it to the next side, after the last one to nobody. Every side keeps at least one area: when the
// old side would have none left, it gets one of the new side's in exchange.
inline void NextSide(std::vector<StartArea>& v, int area, int n) {
    if (area < 0 || area >= (int)v.size() || n < 2) return;
    const int old = v[area].side; int left = 0, next = old + 1 < n ? old + 1 : -1; for (auto& a : v) left += a.side == old;
    if (old >= 0 && left == 1) {
        if (next < 0) next = 0;
        int give = -1; for (int i = 0; i < (int)v.size(); i++) if (i != area && v[i].side == next && (give < 0 || v[i].open > v[give].open)) give = i;
        if (give < 0) return;                                            // cannot happen: every side has one
        v[give].side = old;
    }
    v[area].side = next;
}
