// The bot that plays the side nobody commands: which places it has looked at, what it has seen or heard, and where a
// squad goes next. No game code here: tested by src/test_bot.cpp. All times are game time in milliseconds.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
struct BotRandom {                                                      // own generator: the game's must not be disturbed
    unsigned s = 1; unsigned next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float unit() { return (next() >> 8) / 16777216.f; }
};
struct BotPoint { float x, z; };
inline float BotDist(BotPoint a, BotPoint b) { return hypotf(a.x - b.x, a.z - b.z); }
// The map in cells of 2 m: when each was last looked at, and how often no way there was found.
struct BotGrid {
    static constexpr float CELL = 2; float hx = 0, hz = 0; int w = 0, h = 0; std::vector<int> seen; std::vector<unsigned char> fails;
    void init(float halfW, float halfH) { hx = halfW; hz = halfH; w = std::max(1, (int)ceilf(2 * hx / CELL)); h = std::max(1, (int)ceilf(2 * hz / CELL)); seen.assign(w * h, -1); fails.assign(w * h, 0); }
    BotPoint at(int i) const { return {-hx + (i % w + .5f) * CELL, -hz + (i / w + .5f) * CELL}; }
    int cell(BotPoint p) const { int x = (int)((p.x + hx) / CELL), z = (int)((p.z + hz) / CELL); return std::clamp(z, 0, h - 1) * w + std::clamp(x, 0, w - 1); }
    template <class See> void look(BotPoint p, float radius, int now, See see) {   // see(point): nothing stands between
        int r = (int)(radius / CELL) + 1, c = cell(p);
        for (int dz = -r; dz <= r; dz++) for (int dx = -r; dx <= r; dx++) {
            int x = c % w + dx, z = c / w + dz; if (x < 0 || z < 0 || x >= w || z >= h) continue;
            int i = z * w + x; if (seen[i] == now) continue;
            BotPoint q = at(i); if (i == c || (BotDist(p, q) <= radius && see(q))) seen[i] = now;
        }
    }
    void fail(BotPoint p) { unsigned char& f = fails[cell(p)]; if (f < 3) f++; }
    // Never looked at comes first, then the longest ago; near ones before far ones, a little towards the rivals' start,
    // and away from where the other squads go. -1: no way to anything.
    int pick(BotPoint from, BotPoint rival, const std::vector<BotPoint>& taken, int now, BotRandom& rnd) const {
        int best = -1; float bestCost = 1e9f;
        for (int i = 0; i < w * h; i++) {
            if (fails[i] >= 2) continue;
            BotPoint p = at(i); float d = BotDist(from, p); if (d < 3) continue;
            float cost = d * .6f + BotDist(p, rival) * .35f + rnd.unit() * (now < 20000 ? 14 : 6) + fails[i] * 10;   // not the same first way every time
            if (seen[i] >= 0) cost += 15 + 45 * (1 - std::min(1.f, (now - seen[i]) / 60000.f));
            for (auto& t : taken) if (BotDist(t, p) < 7) cost += 12;
            if (cost < bestCost) { bestCost = cost; best = i; }
        }
        return best;
    }
};
// Opponents the bot knows about: only what its own troops saw, or shots they heard (roughly where).
struct BotMemory {
    struct Entry { unsigned id; BotPoint p; int time; }; std::vector<Entry> list;
    static constexpr int KEEP = 15000;
    void add(unsigned id, BotPoint p, int now) { for (auto& e : list) if (e.id == id) { e.p = p; e.time = now; return; } list.push_back({id, p, now}); }
    void drop(unsigned id) { list.erase(std::remove_if(list.begin(), list.end(), [&](const Entry& e) { return e.id == id; }), list.end()); }
    void age(int now) { list.erase(std::remove_if(list.begin(), list.end(), [&](const Entry& e) { return now - e.time > KEEP; }), list.end()); }
    const Entry* nearest(BotPoint p, float reach) const { const Entry* b = nullptr; for (auto& e : list) if (BotDist(p, e.p) < reach) { reach = BotDist(p, e.p); b = &e; } return b; }
};
// A troop that sees an opponent stops and fights. When that leads nowhere for a while (no clear shot), it moves for a
// moment. True: stand still now.
struct BotContact {
    static constexpr int CALM = 1200, STUCK = 6000, PUSH = 2500; int last = -100000, since = -100000, push = -100000;
    bool hold(bool visible, int now) {
        if (visible) { if (now - last > CALM) since = now; last = now; }
        if (now - last > CALM) return false;
        if (now < push) return false;
        if (now - since > STUCK) { push = now + PUSH; since = now + PUSH; return false; }
        return true;
    }
};
// How many of n enemies of the map leave their posts to look for the attackers; the others stay where the map put them.
inline int BotHunters(int n) { return n < 2 ? 0 : std::min(6, std::max(1, n / 3)); }
// --- Room entries and small tactics: only geometry. stand(p): a troop fits there; see(a, b): nothing solid in between.
struct BotDoor { BotPoint c, n; float half; };                          // middle of the opening, unit normal, half its width
inline BotPoint BotAt(BotPoint c, BotPoint n, float out, float side) { return {c.x + n.x * out - n.z * side, c.z + n.z * out + n.x * side}; }
inline bool BotCrosses(BotPoint a, BotPoint b, const BotDoor& d) {      // does the way from a to b lead through it?
    float da = (a.x - d.c.x) * d.n.x + (a.z - d.c.z) * d.n.z, db = (b.x - d.c.x) * d.n.x + (b.z - d.c.z) * d.n.z;
    if ((da > 0) == (db > 0)) return false;
    float t = da / (da - db); BotPoint m{a.x + (b.x - a.x) * t - d.c.x, a.z + (b.z - a.z) * t - d.c.z};
    return fabsf(-m.x * d.n.z + m.z * d.n.x) <= d.half + .15f;
}
// Places beside the opening on the side n points to: out of the line through it, left and right in turn, near ones first.
template <class Stand, class See> std::vector<BotPoint> BotStack(const BotDoor& d, int count, Stand stand, See see) {
    std::vector<BotPoint> r; BotPoint front = BotAt(d.c, d.n, .8f, 0);
    for (float side : {.5f, 1.3f, 2.1f}) for (float s : {1.f, -1.f}) for (float out : {.55f, .9f}) {
        BotPoint p = BotAt(d.c, d.n, out, s * (d.half + side)); if ((int)r.size() >= count || !stand(p) || !see(front, p)) continue;
        bool apart = true; for (auto& q : r) apart = apart && BotDist(p, q) > .7f;
        if (apart) { r.push_back(p); break; }
    }
    return r;
}
// Another way into the room behind a door: a spot of the same wall, open floor on both sides, that shows the same room.
template <class Stand, class See> bool BotBreach(const BotDoor& d, Stand stand, See see, BotDoor* out) {
    for (float side : {2.4f, -2.4f, 3.2f, -3.2f, 4.f, -4.f}) {
        BotPoint near_ = BotAt(d.c, d.n, .9f, side), far_ = BotAt(d.c, d.n, -1.2f, side);
        if (!stand(near_) || !stand(far_) || see(near_, far_) || !see(near_, BotAt(d.c, d.n, .9f, 0)) || !see(far_, BotAt(d.c, d.n, -1.2f, 0))) continue;
        *out = {BotAt(d.c, d.n, 0, side), d.n, .7f}; return true;
    }
    return false;
}
// A place to fire at foe from another side than mate does, at least 45 degrees apart.
template <class Stand, class See> bool BotFlank(BotPoint me, BotPoint mate, BotPoint foe, Stand stand, See see, BotPoint* out) {
    float best = 1e9f, mx = mate.x - foe.x, mz = mate.z - foe.z, ml = std::max(.1f, hypotf(mx, mz));
    for (float r : {5.f, 7.5f}) for (int i = 0; i < 16; i++) {
        float a = i * .3926991f, x = cosf(a), z = sinf(a); BotPoint p{foe.x + x * r, foe.z + z * r};
        if ((x * mx + z * mz) / ml > .7f || BotDist(me, p) >= best || BotDist(me, p) > 20 || !stand(p) || !see(p, foe)) continue;
        best = BotDist(me, p); *out = p;
    }
    return best < 1e8f;
}
// The nearest place the foe does not see.
template <class Stand, class See> bool BotCover(BotPoint me, BotPoint foe, Stand stand, See see, BotPoint* out) {
    float best = 1e9f;
    for (float r : {2.f, 3.5f, 5.f, 7.f}) for (int i = 0; i < 16; i++) {
        float a = i * .3926991f; BotPoint p{me.x + cosf(a) * r, me.z + sinf(a) * r}; float cost = r + (BotDist(p, foe) < BotDist(me, foe) ? 3 : 0);
        if (cost >= best || !stand(p) || see(p, foe) || !see(me, p)) continue;
        best = cost; *out = p;
    }
    return best < 1e8f;
}
enum BotGrenade { BOT_NONE, BOT_STUN, BOT_LETHAL, BOT_SMOKE };
inline BotGrenade BotGrenadeKind(int damage, int stunMs, int smokeMs, int fireMs) { return smokeMs > 0 ? BOT_SMOKE : damage >= 40 || fireMs > 0 ? BOT_LETHAL : stunMs > 0 ? BOT_STUN : BOT_NONE; }
// Far enough from the thrower and every own troop, near enough to reach. A stun grenade spares the own side.
inline bool BotSafeThrow(BotGrenade kind, BotPoint at, BotPoint thrower, const std::vector<BotPoint>& own, float radius) {
    float d = BotDist(at, thrower); if (d < 3 || d > 15) return false;
    if (kind == BOT_LETHAL) for (auto& p : own) if (BotDist(p, at) < radius + 1.5f) return false;
    return true;
}
// Where to fight from: a place near by that as few of the known foes as possible see, best exactly one, out of doorways
// and not on top of anybody. crowd(p) says how bad the place itself is (a doorway, a mate standing there). False: stay.
template <class Stand, class See, class Crowd> bool BotPost(BotPoint me, const std::vector<BotPoint>& foes, Stand stand, See see, Crowd crowd, BotPoint* out) {
    auto cost = [&](BotPoint p, float r) {
        int n = 0; float c = r * .6f + crowd(p); for (auto& f : foes) { n += see(p, f); if (BotDist(p, f) < 2.5f) c += 3; }
        return c + (n ? (n - 1) * 4.f : 2.5f);
    };
    float best = cost(me, 0) - 2; bool found = false;
    for (float r : {1.2f, 2.2f, 3.5f}) for (int i = 0; i < 12; i++) {
        float a = i * .5235988f; BotPoint p{me.x + cosf(a) * r, me.z + sinf(a) * r}; if (!stand(p) || !see(me, p)) continue;
        if (float c = cost(p, r); c < best) { best = c; *out = p; found = true; }
    }
    return found;
}
// Too many of them for an open fight: wait where they have to come one by one.
inline bool BotOutnumbered(int own, int foes, int margin = 1) { return foes > own + margin; }
// How long it may hold back. A group that has waited goes and does something for a good while before it waits again, and a
// troop falls back once per wound, not every time it is seen: health does not come back.
struct BotNerve {
    static constexpr int ACT = 18000; int until = -1, again = -1;
    bool waiting(int now) const { return now < until; }
    bool wait(int now, int length) { if (now < again) return waiting(now); until = now + length; again = until + ACT; return true; }
};
struct BotWound {
    static constexpr int REST = 3000; float last = 1000;
    bool fallBack(float health, float limit) { if (health >= limit || health > last - 20) return false; last = health; return true; }
};
