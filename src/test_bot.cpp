// The bot's decisions on a small walled map, without the game.
#include "bot_learn.h"
#include <cstdio>
static bool Wall(float x, float z) { return fabsf(x) < .3f && fabsf(z) > 1.2f; }          // a wall in the middle with one gap
static bool See(BotPoint a, BotPoint b) { for (int i = 0; i <= 60; i++) { float t = i / 60.f; if (Wall(a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t)) return false; } return true; }
int main() {
    int bad = 0; auto check = [&](bool ok, const char* what) { if (!ok) { printf("FAIL %s\n", what); bad++; } };
    for (unsigned seed = 1; seed <= 40; seed++) {
        BotGrid g; g.init(16, 11); BotRandom r; r.s = seed * 7919; BotPoint p{-13, 0}; int now = 0, trips = 0;
        BotPoint blocked{15, 10}; auto left = [&] { int n = 0; for (size_t i = 0; i < g.seen.size(); i++) n += g.seen[i] < 0 && g.fails[i] < 2; return n; };
        while (left() && trips < 200) {
            int i = g.pick(p, {13, 0}, {}, now, r); if (i < 0) break;
            BotPoint t = g.at(i); check(fabsf(t.x) <= 16 && fabsf(t.z) <= 11, "target inside the map");
            if (g.cell(t) == g.cell(blocked)) { g.fail(t); trips++; continue; }
            int steps = std::max(1, (int)BotDist(p, t)); BotPoint a = p; now += steps * 700; trips++;
            for (int k = 1; k <= steps; k++) { p = {a.x + (t.x - a.x) * k / steps, a.z + (t.z - a.z) * k / steps}; g.look(p, 8, now, [&](BotPoint q) { return See(p, q); }); }
        }
        check(!left() && trips < 60, "the whole map is searched");
        check(g.pick(p, {13, 0}, {}, now + 90000, r) >= 0, "it searches again when nothing is left");
    }
    BotGrid g; g.init(8, 8); BotRandom r; for (auto& f : g.fails) f = 2; check(g.pick({0, 0}, {0, 0}, {}, 0, r) == -1, "no way to anywhere");
    BotMemory m; m.add(5, {1, 1}, 0); m.add(5, {3, 1}, 100); m.add(6, {9, 9}, 100); check(m.list.size() == 2 && m.nearest({3, 0}, 20)->id == 5 && m.nearest({3, 1}, 20)->p.x == 3, "memory keeps the last place");
    m.drop(5); check(m.nearest({3, 0}, 5) == nullptr, "a dead opponent is forgotten"); m.age(100 + BotMemory::KEEP + 1); check(m.list.empty(), "old news is forgotten");
    BotContact c; check(!c.hold(false, 1000), "moves with nobody in view"); check(c.hold(true, 2000) && c.hold(false, 3000) && !c.hold(false, 3300), "holds, then goes on");
    int pushed = 0, held = 0; BotContact d; for (int t = 10000; t < 40000; t += 200) (d.hold(true, t) ? held : pushed)++;
    check(pushed > 20 && held > 60, "does not stare at the same opponent for ever");
    check(BotHunters(1) == 0 && BotHunters(2) == 1 && BotHunters(8) == 2 && BotHunters(60) == 6, "most enemies keep their posts");
    // Entries: a door in the gap of the wall x = 0, seen from the left.
    auto stand = [](BotPoint p) { return fabsf(p.x) < 15.5f && fabsf(p.z) < 10.5f && !Wall(p.x - .35f, p.z) && !Wall(p.x + .35f, p.z); };
    BotDoor door{{0, 0}, {-1, 0}, 1.2f};
    check(BotCrosses({-3, 0}, {3, .5f}, door) && !BotCrosses({-3, 4}, {3, 4}, door) && !BotCrosses({-3, 0}, {-1, 0}, door), "which way leads through the door");
    auto spots = BotStack(door, 4, stand, See); check(spots.size() == 4, "room for four beside the door");
    for (auto& q : spots) { check(q.x < -.3f && fabsf(q.z) > door.half + .3f && stand(q), "beside the door, not in front of it"); for (auto& o : spots) check(&o == &q || BotDist(o, q) > .7f, "not on top of each other"); }
    BotDoor hole{}; check(BotBreach(door, stand, See, &hole) && fabsf(hole.c.x) < .01f && fabsf(hole.c.z) > 2 && !See(BotAt(hole.c, hole.n, .9f, 0), BotAt(hole.c, hole.n, -1.2f, 0)), "a breach goes through solid wall into the same room");
    BotDoor open{{-8, 0}, {-1, 0}, 1}; check(!BotBreach(open, stand, See, &hole), "no breach where there is no wall");
    BotPoint f{}; check(BotFlank({-6, -5}, {-10, 0}, {-3, 0}, stand, See, &f) && See(f, {-3, 0}) && (f.x + 3) * -7 / (BotDist(f, {-3, 0}) * 7) < .71f, "a flank sees the foe from another side");
    BotPoint cv{}; check(BotCover({-1.5f, 0}, {4, 0}, stand, See, &cv) && !See(cv, {4, 0}) && See({-1.5f, 0}, cv), "cover is out of sight and reachable");
    check(BotGrenadeKind(1, 3500, 0, 0) == BOT_STUN && BotGrenadeKind(100, 1500, 0, 0) == BOT_LETHAL && BotGrenadeKind(0, 0, 9000, 0) == BOT_SMOKE && BotGrenadeKind(0, 0, 0, 5000) == BOT_LETHAL && BotGrenadeKind(0, 0, 0, 0) == BOT_NONE, "kinds of grenades");
    check(!BotSafeThrow(BOT_LETHAL, {5, 0}, {0, 0}, {{0, 0}, {4, 1}}, 3) && BotSafeThrow(BOT_STUN, {5, 0}, {0, 0}, {{0, 0}, {4, 1}}, 3) && BotSafeThrow(BOT_LETHAL, {6, 0}, {0, 0}, {{0, 0}}, 3) && !BotSafeThrow(BOT_STUN, {1, 0}, {0, 0}, {}, 3), "no frag near the own side");
    // Two foes to the right of the gap see the middle of the doorway; a step aside leaves one of them, or none.
    auto none = [](BotPoint p) { return fabsf(p.x) < .8f && fabsf(p.z) < 1.2f ? 3.f : 0.f; }; std::vector<BotPoint> two{{5, 4}, {5, -4}}; BotPoint post{};
    check(BotPost({-1, 0}, two, stand, See, none, &post) && See(post, two[0]) + See(post, two[1]) == 1, "fights one at a time");
    check(!BotPost({-6, 4}, {{-10, 4}}, stand, See, none, &post), "a good place is kept");
    check(BotOutnumbered(2, 4) && !BotOutnumbered(2, 3) && !BotOutnumbered(1, 2), "when it waits for them");
    // Learning: in a made-up world one option of a habit is better by a third of a match and "alone" losses come with a wide
    // spread. After 60 matches it should mostly do the better thing, and a world without differences must not break it.
    int late = 0, early = 0, ways = 0, tight = 0, even = 0; constexpr int RUNS = 200;
    for (int run = 0; run < RUNS; run++) {
        BotLearned l; BotRandom r; r.s = 77 + run * 7919; for (int i = 0; i < 20; i++) r.next();
        for (int m = 0; m < 60; m++) {
            int c[HABITS], how[LOSSES] = {}; for (int h = 0; h < HABITS; h++) c[h] = l.chooseHabit(0, h, r);
            float p = c[HABIT_MARGIN] == 0 ? .65f : .35f; int killed = 0; for (int i = 0; i < 4; i++) killed += r.unit() < p; bool won = killed == 4;
            if (c[HABIT_GAP] == 2) how[LOST_ALONE] = 2; else how[LOST_OPEN] = 1;
            l.ended(0, 4, won ? 2 : 0, 4, killed, won, c, how); (m < 10 ? early : late) += (m < 10 || m >= 50) && c[HABIT_MARGIN] == 0; tight += m >= 50 && c[HABIT_GAP] != 2;
            int w = l.chooseWay(0, true, 1 << WAY_WATCH | 1 << WAY_KICK | 1 << WAY_STUN, r); l.entered(0, true, w, r.unit() < (w == WAY_KICK ? .9f : .3f), r.unit() < (w == WAY_KICK ? .1f : .5f)); ways += m >= 50 && w == WAY_KICK;
        }
        BotLearned copy; std::string t = l.write(); check(copy.read(t.c_str()) && copy.write() == t && copy.matches == 60, "the file keeps everything");
        BotLearned f; int c[HABITS], how[LOSSES] = {}; for (int m = 0; m < 300; m++) { for (int h = 0; h < HABITS; h++) c[h] = f.chooseHabit(1, h, r); f.ended(1, 3, r.unit() < .5f, 9, r.next() % 10, r.unit() < .5f, c, how); }
        bool fine = true; f.each([&](BotStat& s) { fine = fine && s.n >= 0 && s.n < 80 && fabsf(s.sum) < 80; }); even += fine;
    }
    printf("learning: better option %d%% of matches 1-10, %d%% of 51-60; group together %d%%; better way in %d%%\n", early / (RUNS / 10), late / (RUNS / 10), tight / (RUNS / 10), ways / (RUNS / 10));
    check(late > early * 1.4f && late > RUNS * 10 * .6f, "learns the better habit"); check(tight > RUNS * 10 * .8f, "learns from how troops were lost"); check(ways > RUNS * 10 * .75f, "learns the better way in"); check(even == RUNS, "numbers stay in bounds");
    { BotLearned l; std::string t = l.write(); check(!l.read("") && !l.read("dk2bot 9\nmatches 1\n") && !l.read(t.substr(0, t.size() / 2).c_str()) && !l.read(("x" + t).c_str()) && l.read(t.c_str()), "a damaged file is ignored"); t.replace(t.find("0.0000"), 6, "nannan"); check(!l.read(t.c_str()), "no nonsense numbers"); }
    { BotLearned l; BotRandom r; bool only = true; for (int i = 0; i < 200; i++) only = only && l.chooseWay(0, i & 1, 1 << WAY_WATCH | 1 << WAY_KICK, r) <= WAY_KICK; check(only, "never chooses equipment it does not have"); }
    { BotLearned a; int c[HABITS] = {}, how[LOSSES] = {}; float first = a.ended(0, 2, 0, 10, 2, false, c, how), x = 0; for (int i = 0; i < 12; i++) x = a.ended(0, 2, 0, 10, 2, false, c, how); check(first < -.2f && fabsf(x) < .08f, "a usual result at bad odds is no mistake"); }
    // A hurt group that is outnumbered all the time: it must still act most of the time, and nobody hides for ever.
    BotNerve nv; int waited = 0; for (int t = 0; t < 120000; t += 200) { if (!nv.waiting(t)) nv.wait(t, 8000); waited += nv.waiting(t); } check(waited * 200 < 120000 * .35f && waited > 0, "acts more than it waits");
    BotWound wd; int hid = 0; for (int t = 0; t < 600; t++) hid += wd.fallBack(56, 65); check(hid == 1 && !wd.fallBack(40, 65) && wd.fallBack(35, 65) && !wd.fallBack(80, 65), "falls back once per wound");
    printf(bad ? "bot: %d FAILED\n" : "bot: ok\n", bad); return bad != 0;
}
