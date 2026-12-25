// The map as rooms: where one can walk, which openings join the rooms, and what has really been looked at. Tested by
// src/test_rooms.cpp in a made-up house; the game only answers walk(a, b), "nothing solid between two near points".
#pragma once
#include "bot.h"
#include <queue>
struct BotRooms {
    static constexpr float CELL = .5f;                                  // a door is 1.2 m wide: with cells of 1 m its frame could be in the way of every one of them
    static constexpr int STALE = 45000;                                  // somebody may have walked into a cleared room since
    float hx = 0, hz = 0; int w = 0, h = 0; std::vector<unsigned char> open; std::vector<int> room, seen; std::vector<char> outdoor; std::vector<int> size, link;   // link: the cell on the other side of an opening
    BotPoint at(int i) const { return {-hx + (i % w + .5f) * CELL, -hz + (i / w + .5f) * CELL}; }
    int cell(BotPoint p) const { return std::clamp((int)floorf((p.z + hz) / CELL), 0, h - 1) * w + std::clamp((int)floorf((p.x + hx) / CELL), 0, w - 1); }
    // open[i]: bit 0 to the right, 1 down, 2 left, 3 up; bits 4-7 the same when an opening (door) lies in between.
    template <class Walk> void init(float halfW, float halfH, const std::vector<BotDoor>& doors, const std::vector<BotPoint>& starts, Walk walk) {
        hx = halfW; hz = halfH; w = std::max(1, (int)ceilf(2 * hx / CELL)); h = std::max(1, (int)ceilf(2 * hz / CELL)); link.assign(w * h, -1); open.assign(w * h, 0); room.assign(w * h, -1); seen.assign(w * h, -1); outdoor.clear(); size.clear();
        auto join = [&](int a, int b, int bit) {
            if (!walk(at(a), at(b))) return;
            bool door = false; for (auto& d : doors) door = door || (BotDist(at(a), d.c) < 3 && BotCrosses(at(a), at(b), d));
            open[a] |= 1 << bit | (door ? 16 << bit : 0); open[b] |= 1 << (bit + 2) | (door ? 16 << (bit + 2) : 0);
        };
        for (int z = 0; z < h; z++) for (int x = 0; x < w; x++) { int i = z * w + x; if (x + 1 < w) join(i, i + 1, 0); if (z + 1 < h) join(i, i + w, 1); }
        for (auto& d : doors) {                                          // whatever stands in the frame: a door leads from one side to the other
            int a = standing(BotAt(d.c, d.n, .8f, 0)), b = standing(BotAt(d.c, d.n, -.8f, 0)); auto side = [&](int i) { BotPoint p = at(i); return (p.x - d.c.x) * d.n.x + (p.z - d.c.z) * d.n.z; };
            if (open[a] && open[b] && side(a) > 0 && side(b) < 0 && link[a] < 0 && link[b] < 0) { link[a] = b; link[b] = a; }
        }
        std::vector<char> can(w * h, 0); for (auto& s : starts) { auto d = walkFrom(s); for (int i = 0; i < w * h; i++) can[i] |= d[i] >= 0; }
        for (int i = 0; i < w * h; i++) if (can[i] && room[i] < 0) {      // everything joined without passing an opening is one room
            int r = (int)size.size(), n = 0; bool edge = false; std::queue<int> q; q.push(i); room[i] = r;
            while (!q.empty()) { int a = q.front(); q.pop(); n++; edge = edge || a % w == 0 || a % w == w - 1 || a / w == 0 || a / w == h - 1; for (int k = 0; k < 4; k++) if (open[a] >> k & 1 && !(open[a] >> (k + 4) & 1)) { int b = next(a, k); if (room[b] < 0) { room[b] = r; q.push(b); } } }
            size.push_back(n); float m2 = n * CELL * CELL; outdoor.push_back(m2 > 160 || (edge && m2 > 40));
        }
    }
    int next(int a, int k) const { return a + (k == 0 ? 1 : k == 1 ? w : k == 2 ? -1 : -w); }
    int standing(BotPoint p) const {                                     // the cell a troop stands in, or the nearest one it can have come from
        int c = cell(p); if (open[c]) return c;
        for (int r = 1; r < 4; r++) { int best = -1; float bd = 1e9f; for (int dz = -r; dz <= r; dz++) for (int dx = -r; dx <= r; dx++) { int x = c % w + dx, z = c / w + dz; if (x < 0 || z < 0 || x >= w || z >= h || !open[z * w + x]) continue; float d = BotDist(p, at(z * w + x)); if (d < bd) { bd = d; best = z * w + x; } } if (best >= 0) return best; }
        return c;
    }
    std::vector<int> walkFrom(BotPoint p) const { std::vector<int> d(w * h, -1); std::queue<int> q; int s = standing(p); d[s] = 0; q.push(s); while (!q.empty()) { int a = q.front(); q.pop(); for (int k = 0; k < 4; k++) if (open[a] >> k & 1) { int b = next(a, k); if (d[b] < 0) { d[b] = d[a] + 1; q.push(b); } } if (int b = link[a]; b >= 0 && d[b] < 0) { d[b] = d[a] + 3; q.push(b); } } return d; }
    bool unknown(int i, int now) const { return room[i] >= 0 && (seen[i] < 0 || now - seen[i] > STALE); }
    // Only what lies in the direction of the eyes counts as looked at (and the spot one stands on).
    template <class See> void look(BotPoint p, BotPoint dir, float cosHalf, float reach, int now, See see) {
        int r = (int)(reach / CELL) + 1, c = cell(p);
        for (int dz = -r; dz <= r; dz++) for (int dx = -r; dx <= r; dx++) {
            int x = c % w + dx, z = c / w + dz; if (x < 0 || z < 0 || x >= w || z >= h) continue;
            int i = z * w + x; if (room[i] < 0 || (seen[i] >= 0 && now - seen[i] < 1000)) continue; BotPoint q = at(i); float d = BotDist(p, q);
            if (d < 1.2f || (d <= reach && ((q.x - p.x) * dir.x + (q.z - p.z) * dir.z) >= cosHalf * d && see(q))) seen[i] = now;
        }
    }
    // The nearest place in sight that nobody has looked at: that is where the eyes belong. -1: none.
    template <class See> int corner(BotPoint p, float reach, int now, See see) const {
        int r = (int)(reach / CELL) + 1, c = cell(p), best = -1; float bd = reach; bool inside = room[c] >= 0 && !outdoor[room[c]];
        for (int dz = -r; dz <= r; dz++) for (int dx = -r; dx <= r; dx++) {
            int x = c % w + dx, z = c / w + dz; if (x < 0 || z < 0 || x >= w || z >= h) continue;
            int i = z * w + x; float d = BotDist(p, at(i)); if (d >= bd || !unknown(i, now) || (inside && outdoor[room[i]]) || !see(at(i))) continue; bd = d;   // not out of the windows best = i;
        }
        return best;
    }
    int left(int r, BotPoint near_, float reach, int now) const { int n = 0; for (int i = 0; i < w * h; i++) n += room[i] == r && BotDist(near_, at(i)) < reach && unknown(i, now); return n; }
    // The next place to clear: the nearest on foot, so a room is finished before the next one and no door is passed by.
    // Never seen before stale; open country counts as farther. taken: where other groups are going.
    int pick(BotPoint from, BotPoint rival, const std::vector<BotPoint>& taken, int now, BotRandom& rnd) const {
        auto d = walkFrom(from); int best = -1, here = room[standing(from)]; float bc = 1e9f;
        std::vector<int> todo(size.size(), 0); for (int i = 0; i < w * h; i++) if (unknown(i, now)) todo[room[i]]++;
        std::vector<float> whim(size.size()); for (auto& x : whim) x = rnd.unit() * 2;
        for (int i = 0; i < w * h; i++) {
            if (d[i] < 0 || !unknown(i, now)) continue; int r = room[i]; BotPoint p = at(i);
            float c = d[i] * CELL + BotDist(p, rival) * .1f + whim[r] + (seen[i] >= 0 ? 40 : 0) + (outdoor[r] ? 14 : 0) + (r == here && !outdoor[r] ? -2 : 0) + (todo[r] < 8 && r != here ? 15 : 0);
            for (auto& t : taken) if (room[cell(t)] == r || BotDist(t, p) < 5) c += 20;
            if (c < bc) { bc = c; best = i; }
        }
        return best;
    }
};
