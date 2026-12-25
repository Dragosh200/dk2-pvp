// Who is on whose side. No game code here: tested by src/test_teams.cpp.
// A player is an index 0-3 or the owner mask 1 << index. In team vs team there are two teams, 0 (A) and 1 (B); in every
// other mode each player is a side alone.
#pragma once
#include <cstdio>
#include <cstring>
constexpr int PLAYERS = 4;
static inline bool OnePlayer(int m) { return m == 1 || m == 2 || m == 4 || m == 8; }
// side[owner mask] = the mask of everybody on that player's side. Two troops are on the same side exactly when their
// values are equal: masks that are not one player (0 = nobody, 15 = everybody) get a value that no side has.
// The vision patches read this table from machine code. team = nullptr, or -1 for a player: alone.
static inline void MakeSides(int (&side)[16], const int* team) {
    for (int m = 0; m < 16; m++) {
        side[m] = OnePlayer(m) ? m : m | 0x100; if (!OnePlayer(m) || !team) continue;
        int me = __builtin_ctz(m); if (team[me] < 0) continue;
        for (int p = 0; p < PLAYERS; p++) if (team[p] == team[me]) side[m] |= 1 << p;
    }
}
static inline int TeamMask(const int* team, int players, int t) { int m = 0; for (int p = 0; p < PLAYERS; p++) if (players >> p & 1 && team[p] == t) m |= 1 << p; return m; }
// Both teams must have somebody: after a player left or joined, the players are dealt again, one to each team in turn.
static inline bool FixTeams(int (&team)[PLAYERS], int players) {
    if (__builtin_popcount(players) < 2 || (TeamMask(team, players, 0) && TeamMask(team, players, 1))) return false;
    for (int p = 0, n = 0; p < PLAYERS; p++) if (players >> p & 1) team[p] = n++ % 2;
    return true;
}
// Moves a player to the other team. When that leaves a team empty, all the others change too, so two players just swap.
static inline void ToggleTeam(int (&team)[PLAYERS], int players, int p) {
    if (p < 0 || p >= PLAYERS || !(players >> p & 1)) return;
    int from = team[p]; team[p] = 1 - from; if (TeamMask(team, players, from)) return;
    for (int q = 0; q < PLAYERS; q++) if (q != p && players >> q & 1) team[q] = from;
}
// "1+3 vs 2+4": what the host's mode line in the chat says after TEAMS_LINE, and how the other PCs read it.
static inline void PlayersText(char (&t)[16], int mask) { char* o = t; *o = 0; for (int p = 0; p < PLAYERS; p++) if (mask >> p & 1) o += sprintf(o, o == t ? "%d" : "+%d", p + 1); }
static inline bool ReadTeams(const char* d, int n, int (&team)[PLAYERS]) {   // n = bytes that may be read; false: not a list of teams, everybody alone
    int t = 0, found[2] = {}; for (int& x : team) x = -1;
    bool ok = true;
    for (int i = 0; ok && i < n && d[i];) {
        if (d[i] >= '1' && d[i] <= '4' && team[d[i] - '1'] < 0) { team[d[i++] - '1'] = t; found[t]++; if (i < n && d[i] == '+') i++; }
        else if (t == 0 && n - i >= 4 && !memcmp(d + i, " vs ", 4)) { t = 1; i += 4; }
        else ok = false;
    }
    if (ok && found[0] && found[1]) return true;
    for (int& x : team) x = -1;
    return false;
}
