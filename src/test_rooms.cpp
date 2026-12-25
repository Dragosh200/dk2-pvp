// A pair of troops clears a made-up house: corridor in the middle, three rooms on each side, one of them behind another.
#include "bot_rooms.h"
#include <cstdio>
struct Box { float x0, z0, x1, z1; };
static float shift = 0; static std::vector<Box> walls; static std::vector<BotDoor> doors;
static bool Cut(BotPoint a, BotPoint b) { int n = std::max(2, (int)(BotDist(a, b) * 10)); for (int i = 0; i <= n; i++) { float t = i / (float)n, x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t; for (auto& w : walls) if (x > w.x0 && x < w.x1 && z > w.z0 && z < w.z1) return true; } return false; }
static void Wall(float x0, float z0, float x1, float z1, float door = 1e9f) {   // a wall along x or z, with a door at that coordinate
    bool h = z0 == z1; auto add = [&](float a, float b) { if (h) walls.push_back({a, z0 - .12f, b, z0 + .12f}); else walls.push_back({x0 - .12f, a, x0 + .12f, b}); };
    if (door < 1e8f) door += shift; float a = h ? x0 : z0, b = h ? x1 : z1; if (door > 1e8f) { add(a, b); return; } add(a, door - .6f); add(door + .6f, b); doors.push_back({h ? BotPoint{door, z0} : BotPoint{x0, door}, h ? BotPoint{0, 1} : BotPoint{1, 0}, .6f});
}
int main() {
    // The same house with its doors moved by a few centimetres: no position of a door may cut the map in two.
    int bad = 0; for (shift = -.5f; shift <= .5f; shift += .07f) { walls.clear(); doors.clear(); Wall(-10, -6, 10, -6); Wall(-10, 6, 10, 6); Wall(10, -6, 10, 6); Wall(-10, -6, -10, 6, 0); Wall(0, -6, 0, 6, 2); BotRooms m; m.init(16, 9, doors, {{-13, 0}}, [](BotPoint a, BotPoint b) { return !Cut(a, b); }); int in = 0; for (char o : m.outdoor) in += !o; if (in != 2 || m.size.size() != 3) { printf("FAIL doors moved by %.2f: %d rooms\n", shift, in); bad++; } }
    shift = 0; walls.clear(); doors.clear(); auto check = [&](bool ok, const char* what) { if (!ok) { printf("FAIL %s\n", what); bad++; } };
    Wall(-10, -6, 10, -6); Wall(-10, 6, 10, 6); Wall(10, -6, 10, 6); Wall(-10, -6, -10, 6, 0);             // outer walls, way in from the left
    Wall(-10, -1.2f, -3, -1.2f, -7); Wall(-3, -1.2f, 4, -1.2f, 0.5f); Wall(4, -1.2f, 10, -1.2f);             // below the corridor; the last room only through its neighbour
    Wall(-10, 1.2f, -3, 1.2f, -6); Wall(-3, 1.2f, 4, 1.2f, 1.5f); Wall(4, 1.2f, 10, 1.2f, 7);
    Wall(-3, -6, -3, -1.2f); Wall(4, -6, 4, -1.2f, -4); Wall(-3, 1.2f, -3, 6); Wall(4, 1.2f, 4, 6);
    walls.push_back({6, 3, 8, 3.6f});                                                                      // a cupboard to look behind
    auto walk = [](BotPoint a, BotPoint b) { return !Cut(a, b); };
    int passed = 0, crossings = 0, behind = 0, runs = 60, time = 0, worst = 0;
    for (int run = 1; run <= runs; run++) {
        BotRooms m; BotRandom r; r.s = run * 7919; BotPoint p{-13, 0}; m.init(16, 9, doors, {p}, walk); int now = 0, trips = 0; unsigned by = 0;
        if (run == 1) { int indoor = 0; for (char o : m.outdoor) indoor += !o; check(indoor == 7 && (int)m.size.size() == 8, "seven rooms and the yard"); check(m.room[m.cell({0, 0})] != m.room[m.cell({0, -3})] && m.room[m.cell({-8, 0})] == m.room[m.cell({8, 0})], "doors divide, a corridor is one room"); }
        auto see = [&](BotPoint a) { return [a](BotPoint q) { return !Cut(a, q); }; }; float reach = 9; std::vector<int> foe; BotPoint dir{1, 0};
        auto indoorLeft = [&] { int n = 0; for (size_t i = 0; i < m.room.size(); i++) n += m.room[i] >= 0 && !m.outdoor[m.room[i]] && m.seen[i] < 0; return n; };
        while (indoorLeft() > 0 && trips++ < 200) {
            int g = m.pick(p, {8, 0}, {}, now, r); if (g < 0) break;
            auto back = m.walkFrom(m.at(g)); int c = m.standing(p);
            for (int s = 0; c != g && s < 600 && m.unknown(g, now); s++) {                                  // half a metre at a time, the eyes on the nearest place not looked at
                int n = c; if (int k = m.link[c]; k >= 0 && back[k] >= 0 && back[k] < back[n]) n = k; for (int k = 0; k < 4; k++) if (m.open[c] >> k & 1 && back[m.next(c, k)] >= 0 && back[m.next(c, k)] < back[n]) n = m.next(c, k); if (n == c) break;
                BotPoint q = m.at(n); if (m.room[n] != m.room[c] && !m.outdoor[m.room[c]]) {                       // leaving a room: is it done?
                    crossings++; passed += m.left(m.room[c], q, 4, now) > 4;
                }
                // Doors close behind the back: somebody waiting in a room whose door has just been walked by, unseen.
                for (auto& d : doors) if (m.room[n] == m.room[c] && BotDist(q, d.c) < 1.6f && !Cut(q, BotAt(d.c, d.n, q.z * d.n.z + q.x * d.n.x > d.c.z * d.n.z + d.c.x * d.n.x ? .2f : -.2f, 0))) { BotPoint in = BotAt(d.c, d.n, (q.x - d.c.x) * d.n.x + (q.z - d.c.z) * d.n.z > 0 ? -1.2f : 1.2f, 0); int rr = m.room[m.cell(in)], gr = m.room[g]; if (rr >= 0 && rr != gr && !m.outdoor[rr] && m.left(rr, in, 9, now) > 24 && BotDist(m.at(g), d.c) > 5 && !(by >> (&d - &doors[0]) & 1)) { by |= 1 << (&d - &doors[0]); behind++; } }
                for (int turn = 0; turn < 2; turn++) { int k = m.corner(q, 7, now, see(q)); BotPoint l = k >= 0 ? m.at(k) : BotPoint{q.x * 2 - p.x, q.z * 2 - p.z}; float len = std::max(.1f, BotDist(q, l)); dir = {(l.x - q.x) / len, (l.z - q.z) / len}; now += 180; m.look(q, dir, .7f, reach, now, see(q)); }
                p = q; c = n;
            }
            if (m.unknown(g, now)) m.seen[g] = now;
        }
        check(indoorLeft() == 0, "every room is looked at"); time += now / runs; worst = std::max(worst, now);
    }
    printf("rooms: %d ms on average, %d at most; left a room unfinished %d of %d times, walked by an unchecked door %d times in %d runs\n", time, worst, passed, crossings, behind, runs);
    check(passed * 20 <= crossings, "finishes a room before it leaves"); check(behind * 20 <= runs, "does not walk by unchecked rooms"); check(worst < 120000, "does not take for ever");
    { BotRooms m; m.init(16, 9, doors, {{-13, 0}}, walk); m.look({-13, 0}, {-1, 0}, .7f, 9, 5, [](BotPoint) { return true; }); check(m.seen[m.cell({-15, 0})] == 5 && m.seen[m.cell({-9.5f, 0})] < 0, "nothing behind the back counts as checked"); }
    printf(bad ? "rooms: %d FAILED\n" : "rooms: ok\n", bad); return bad != 0;
}
