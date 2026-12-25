// What the bot learns from its own matches: plain statistics, nothing about places or people, so they hold on any map.
// It only chooses between things it can already do. No game code here: tested by src/test_bot.cpp.
#pragma once
#include "bot_rooms.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
constexpr int BOT_OPTIONS = 6;
struct BotStat { float n = 0, sum = 0; };                                // how often tried (old matches fade), and the results added up
// Habits, one option each per match.
enum { HABIT_WATCH, HABIT_MARGIN, HABIT_AMBUSH, HABIT_HIDE, HABIT_GAP, HABIT_CHASE, HABITS };
struct BotHabit { const char* name; int options, usual; float value[3]; };
inline const BotHabit& BotHabitInfo(int h) {
    static const BotHabit t[HABITS] = {{"wait at an open door (ms)", 3, 1, {1000, 2200, 4000}}, {"attacks when outnumbered by", 3, 1, {0, 1, 2}}, {"waits in ambush (ms)", 3, 1, {3000, 5000, 8000}},
                                       {"falls back below health", 3, 1, {20, 35, 50}}, {"group spread (m)", 3, 1, {4, 6, 9}}, {"follows as far as (m)", 3, 2, {12, 18, 25}}};
    return t[h];
}
// Ways into a room.
enum { WAY_WATCH, WAY_KICK, WAY_STUN, WAY_FRAG, WAY_CHARGE, WAY_CHARGE_GRENADE, WAYS };
inline const char* BotWayName(int w) { static const char* n[WAYS] = {"open and wait", "kick it in", "flashbang", "frag", "charge", "charge and grenade"}; return n[w]; }
// How a troop was lost, and the habit that has to answer for it (-1: none).
enum { LOST_DOOR, LOST_OUTNUMBERED, LOST_FALLING_BACK, LOST_ALONE, LOST_UNSEEN, LOST_OPEN, LOSSES };
inline const char* BotLossName(int l) { static const char* n[LOSSES] = {"in a doorway", "outnumbered", "falling back", "alone", "by somebody it did not see", "in an even fight"}; return n[l]; }
inline int BotLossHabit(int l) { static const int h[LOSSES] = {HABIT_WATCH, HABIT_MARGIN, HABIT_HIDE, HABIT_GAP, HABIT_CHASE, -1}; return h[l]; }
struct BotLearned {
    static constexpr int VERSION = 2, ROLES = 2, ODDS = 6;               // role 0: it attacks or meets a team, 1: it commands the enemies of a map
    int matches = 0; BotStat habit[ROLES][HABITS][3], way[ROLES][2][WAYS], usual[ROLES][ODDS]; float lost[LOSSES] = {};   // way[..][somebody known to be inside]
    static float gauss(BotRandom& r) { float s = 0; for (int i = 0; i < 12; i++) s += r.unit(); return s - 6; }
    // Tries what looks best, and what it has hardly tried now and then (Thompson sampling). `head` = what was thought of it beforehand.
    static float draw(const BotStat& s, float head, float noise, BotRandom& r) { constexpr float W = 2; return (s.sum + head * W) / (s.n + W) + gauss(r) * noise / sqrtf(s.n + W); }
    int chooseHabit(int role, int h, BotRandom& r) const { int best = 0; float top = -1e9f; for (int i = 0; i < BotHabitInfo(h).options; i++) { float v = draw(habit[role][h][i], i == BotHabitInfo(h).usual ? .08f : 0, .1f, r); if (v > top) { top = v; best = i; } } return best; }
    int chooseWay(int role, bool known, unsigned can, BotRandom& r) const {   // can: bit per way it has the equipment for
        static const float head[2][WAYS] = {{.0f, -.2f, .3f, -.1f, .05f, .2f}, {-.2f, -.2f, .3f, .2f, .15f, .3f}};
        int best = WAY_WATCH; float top = -1e9f; for (int i = 0; i < WAYS; i++) if (can >> i & 1) { float v = draw(way[role][known][i], head[known][i], .2f, r); if (v > top) { top = v; best = i; } } return best;
    }
    void entered(int role, bool known, int w, int kills, int losses) { BotStat& s = way[role][known][w]; s.n++; s.sum += std::clamp((kills - 1.5f * losses) / 2, -1.f, 1.f); }
    static int odds(int own, int foes) { return std::clamp((int)lroundf(log2f(std::max(1, foes) / (float)std::max(1, own))) + 2, 0, ODDS - 1); }
    // result: 0..1, compared with what is usual at these odds: losing 2 against 10 is no mistake by itself.
    float ended(int role, int own, int left, int foes, int killed, bool won, const int (&chosen)[HABITS], const int (&lostHow)[LOSSES]) {
        own = std::max(1, own); foes = std::max(1, foes); float result = .5f * std::min(1.f, killed / (float)foes) + .3f * std::min(1.f, left / (float)own) + .2f * won;
        BotStat& u = usual[role][odds(own, foes)]; float better = result - (u.sum + .5f) / (u.n + 1);
        for (auto& x : habit[role]) for (auto& s : x) { s.n *= .985f; s.sum *= .985f; }
        for (auto& k : way[role]) for (auto& s : k) { s.n *= .985f; s.sum *= .985f; }
        for (auto& l : lost) l *= .985f;
        u.n = u.n * .95f + 1; u.sum = u.sum * .95f + result;
        float blame[HABITS] = {}; for (int l = 0; l < LOSSES; l++) { lost[l] += lostHow[l]; if (BotLossHabit(l) >= 0) blame[BotLossHabit(l)] += .3f * lostHow[l] / own; }
        for (int h = 0; h < HABITS; h++) { BotStat& s = habit[role][h][std::clamp(chosen[h], 0, 2)]; s.n++; s.sum += better - blame[h]; }
        matches++; return better;
    }
    template <class F> void each(F f) { for (auto& r : habit) for (auto& h : r) for (auto& s : h) f(s); for (auto& r : way) for (auto& k : r) for (auto& s : k) f(s); for (auto& r : usual) for (auto& s : r) f(s); }
    std::string write() {
        char t[64]; snprintf(t, sizeof t, "dk2bot %d\nmatches %d\n", VERSION, matches); std::string o = t;
        each([&](BotStat& s) { snprintf(t, sizeof t, "%.4f %.4f\n", s.n, s.sum); o += t; }); for (float l : lost) { snprintf(t, sizeof t, "%.4f\n", l); o += t; } return o + "end\n";
    }
    bool read(const char* t) {                                           // all or nothing: a damaged file teaches nothing
        BotLearned n; int v = 0, at = 0; if (!t || sscanf(t, "dk2bot %d matches %d%n", &v, &n.matches, &at) != 2 || !at || v != VERSION || n.matches < 0) return false;
        const char* p = t + at; bool ok = true; auto num = [&](float lo, float hi) { char* e; float x = strtof(p, &e); if (e == p || !(x >= lo && x <= hi)) { ok = false; return 0.f; } p = e; return x; };
        n.each([&](BotStat& s) { if (!ok) return; s.n = num(0, 1e6f); if (ok) s.sum = num(-2 * s.n - 1, 2 * s.n + 1); }); for (float& l : n.lost) if (ok) l = num(0, 1e6f);
        if (!ok || strncmp(p, "\nend", 4)) return false;
        *this = n; return true;
    }
};
