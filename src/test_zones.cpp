// Checks the start areas on real maps, for every number of sides and players. Reads the output of tools/deploy_maps.py.
#include "zones.h"
#include "labels.h"
#include <cstdio>
#include <cstring>
static const int NEED[][5] = {{2, 1, 1}, {3, 1, 1, 1}, {4, 1, 1, 1, 1}, {2, 2, 1}, {2, 2, 2}, {2, 1, 3}};   // sides, then the players of each
static struct { int maps, far, thin, bad, most, sum, stuck; float worst = 1e9f; int labels, onLabel, onSlot, hides; } r[6];
int main() {
    char l[256]; std::vector<ZoneSlot> s; int errors = 0;
    while (fgets(l, sizeof l, stdin)) {
        ZoneSlot a{}; int o;
        if (!strncmp(l, "map", 3)) { s.clear(); continue; }
        if (sscanf(l, "%u %f %f %d", &a.id, &a.x, &a.z, &o) == 4) { a.open = o; a.zone = -1; s.push_back(a); continue; }
        if (strncmp(l, "end", 3)) continue;
        for (int k = 0; k < 6; k++) {
            const int n = NEED[k][0], *need = NEED[k] + 1; int people = 0, open = 0, has[4] = {}, slots[4] = {}, total = 0; if ((int)s.size() < n) continue;
            for (int i = 0; i < n; i++) people += need[i];
            for (auto& z : s) open += z.open;
            auto t = s, u = s; std::reverse(u.begin(), u.end()); ZoneResult q, w; auto v = MakeAreas(t, n, need, &q), x = MakeAreas(u, n, need, &w); auto& c = r[k]; c.maps++;
            if (q.zones != n || q.distance != w.distance || v.size() != x.size() || (int)v.size() > MAX_AREAS) c.bad++;
            for (size_t i = 0; i < t.size(); i++) if (t[i].zone < 0 || t[i].zone >= (int)v.size() || t[i].id != u[i].id || t[i].zone != u[i].zone) c.bad++;
            for (auto& y : v) { has[y.side] += y.open; slots[y.side] += y.slots; total += y.slots; }
            if (total != (int)s.size()) c.bad++;
            int low = 1 << 30; for (int i = 0; i < n; i++) { low = std::min(low, has[i] / need[i]); if (!slots[i]) c.bad++; if (!has[i] && open >= people) c.stuck++; }
            c.far += q.distance >= 6; c.thin += low < 2; c.worst = std::min(c.worst, q.distance); c.most = std::max(c.most, (int)v.size()); c.sum += (int)v.size();
            // The labels on the screen, from a big map seen whole to one seen from close by.
            for (float metre : {12.f, 38.f, 70.f, 160.f}) {
                std::vector<LabelSlot> at; for (auto& y : t) at.push_back({y.x * metre, y.z * metre, y.zone});
                const float r = metre * .55f; auto l = PlaceLabels(at, (int)v.size(), r, {}); if (l.size() != v.size()) c.bad++;
                for (size_t i = 0; i < l.size(); i++) {
                    int hidden = 0; c.labels++; for (auto& y : at) hidden += LabelCovers(l[i].x, l[i].y, y, r); c.onSlot += hidden > 0; c.hides = std::max(c.hides, hidden);
                    for (size_t j = 0; j < i; j++) c.onLabel += LabelsMeet(l[i].x, l[i].y, l[j]);
                }
            }
            // The host may give any area to any side without ever leaving one side without any.
            for (int j = 0; j < (int)v.size() * n * 3; j++) { NextSide(v, j % (int)v.size(), n); int cnt[4] = {}; for (auto& y : v) if (y.side >= 0) cnt[y.side]++; for (int i = 0; i < n; i++) if (!cnt[i]) c.bad++; }
        }
    }
    for (int k = 0; k < 6; k++) {
        auto& c = r[k]; char who[32] = {}; for (int i = 0; i < NEED[k][0]; i++) sprintf(who + strlen(who), i ? " vs %d" : "%d", NEED[k][1 + i]);
        printf("%-14s maps=%d, sides at least 6 m apart=%d, smallest gap=%.1f m, areas %.1f on average, at most %d, under 2 free slots per player=%d, a side without free slots although there are enough=%d, errors=%d\n", who, c.maps, c.far, c.worst, c.maps ? (float)c.sum / c.maps : 0, c.most, c.thin, c.stuck, c.bad + c.onLabel);
        printf("               labels=%d, over another label=%d, over a slot=%d, at most %d slots\n", c.labels, c.onLabel, c.onSlot, c.hides);
        errors += c.bad + c.onLabel;
    }
    return errors != 0 || !r[0].maps;
}
