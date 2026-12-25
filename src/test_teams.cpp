// Sides, teams and the start areas the host hands out, for 2, 3 and 4 players.
#include "teams.h"
#include "zones.h"
static int bad;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); bad++; } } while (0)
static std::vector<ZoneSlot> Map(int groups, int each, float apart) {
    std::vector<ZoneSlot> s; unsigned id = 1; for (int g = 0; g < groups; g++) for (int i = 0; i < each; i++) s.push_back({id++, g * apart + i % 3, float(i / 3), true, -1});
    return s;
}
static void Areas(int groups, int each, float apart, int n, const int* need) {
    auto s = Map(groups, each, apart); ZoneResult r; auto v = MakeAreas(s, n, need, &r); int people = 0; for (int i = 0; i < n; i++) people += need[i];
    CHECK(r.zones == n && (int)v.size() >= n && (int)v.size() <= MAX_AREAS);
    auto has = [&](int side) { int c = 0; for (auto& a : v) c += a.side == side; return c; };
    int slots = 0; for (auto& a : v) { slots += a.slots; CHECK(a.side >= 0 && a.side < n && a.slots > 0); } CHECK(slots == (int)s.size());
    for (auto& z : s) CHECK(z.zone >= 0 && z.zone < (int)v.size());
    int open[4] = {}; for (auto& a : v) open[a.side] += a.open;
    for (int k = 0; k < n; k++) { CHECK(has(k) > 0); if (groups * each >= 2 * people && each >= 4) CHECK(open[k] >= need[k]); }
    // The host clicks around: every side always keeps an area, and every side can get every area.
    for (int a = 0; a < (int)v.size(); a++) {
        bool got[5] = {}; for (int c = 0; c < 12; c++) { NextSide(v, a, n); CHECK(v[a].side >= -1 && v[a].side < n); got[v[a].side + 1] = true; for (int k = 0; k < n; k++) CHECK(has(k) > 0); }
        for (int k = 0; k < n; k++) CHECK(got[k + 1]);
    }
    unsigned x = 12345; for (int c = 0; c < 2000; c++) { x = x * 1103515245 + 12345; NextSide(v, (x >> 16) % v.size(), n); for (int k = 0; k < n; k++) CHECK(has(k) > 0); }
    auto w = v; NextSide(v, -1, n); NextSide(v, 99, n); for (size_t i = 0; i < v.size(); i++) CHECK(v[i].side == w[i].side);
}
int main() {
    int side[16];
    MakeSides(side, nullptr); for (int m = 0; m < 16; m++) CHECK(OnePlayer(m) ? side[m] == m : side[m] > 15);
    for (int bits = 0; bits < 16; bits++) {                              // every way to put four players in two teams
        int team[4]; for (int p = 0; p < 4; p++) team[p] = bits >> p & 1;
        MakeSides(side, team);
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) { CHECK((side[1 << a] == side[1 << b]) == (team[a] == team[b])); CHECK(!(side[1 << a] & 1 << b) == (team[a] != team[b])); }
        for (int m = 0; m < 16; m++) if (!OnePlayer(m)) for (int k = 0; k < 16; k++) CHECK((side[m] == side[k]) == (m == k));
        for (int players = 1; players < 16; players++) {
            int t[4]; memcpy(t, team, sizeof t); FixTeams(t, players);
            const int count = __builtin_popcount(players); if (count < 2) continue;
            CHECK(TeamMask(t, players, 0) && TeamMask(t, players, 1) && (TeamMask(t, players, 0) | TeamMask(t, players, 1)) == players);
            for (int p = 0; p < 4; p++) { int u[4]; memcpy(u, t, sizeof u); ToggleTeam(u, players, p); CHECK(TeamMask(u, players, 0) && TeamMask(u, players, 1)); CHECK((u[p] != t[p]) == (players >> p & 1)); }
            // What the host writes in the chat is what the other PCs understand.
            char a[16], b[16], line[64]; PlayersText(a, TeamMask(t, players, 0)); PlayersText(b, TeamMask(t, players, 1)); snprintf(line, sizeof line, "%s vs %s", a, b);
            int got[4]; CHECK(ReadTeams(line, (int)strlen(line) + 1, got)); for (int p = 0; p < 4; p++) CHECK(got[p] == (players >> p & 1 ? t[p] : -1));
            CHECK(ReadTeams(line, (int)strlen(line), got));              // without the final 0
        }
    }
    int two[4] = {0, 1, 0, 1}; ToggleTeam(two, 3, 0); CHECK(two[0] == 1 && two[1] == 0);   // two players swap
    int got[4]; for (const char* t : {"", "1", "1 vs ", " vs 2", "1+1 vs 2", "1 vs 2 vs 3", "5 vs 1", "1+2", "hello"}) { CHECK(!ReadTeams(t, (int)strlen(t) + 1, got)); for (int x : got) CHECK(x == -1); }
    const int needs[][5] = {{2, 1, 1}, {3, 1, 1, 1}, {4, 1, 1, 1, 1}, {2, 2, 1}, {2, 1, 2}, {2, 2, 2}, {2, 3, 1}, {2, 1, 3}};   // sides, then the players of each
    for (auto& q : needs) for (int groups : {1, 2, 3, 4, 6, 12, 20}) for (int each : {4, 5, 8}) for (float apart : {8.f, 30.f}) Areas(groups, each, apart, q[0], q + 1);
    { auto s = Map(2, 4, 40); s.insert(s.end(), {{90, 80, 0, true, -1}, {91, 81, 0, true, -1}, {92, 40, 1, true, -1}, {93, 41, 1, true, -1}}); int need[2] = {1, 3}; auto v = MakeAreas(s, 2, need); int o[2] = {}; for (auto& a : v) o[a.side] += a.open; CHECK(o[1] > o[0]); }   // three against one: more slots for the three
    { std::vector<ZoneSlot> s = Map(1, 1, 1); CHECK(MakeAreas(s, 2).empty()); }   // one slot cannot be shared by two sides
    printf(bad ? "%d FAILED\n" : "teams and start areas: OK\n", bad); return bad != 0;
}
