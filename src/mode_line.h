#pragma once
// The host's mode line in the game's chat, as OnServerCommand (dk2pvp.cpp) reads it on every PC. Tested by test_mode.cpp.
#include <cstring>
#include "teams.h"
#define MODE_LINE "Mode: "
#define MODE_COOP "Co-op"
#define MODE_FFA "Free for all"
#define MODE_TVT "Team vs Team"
#define MODE_TEAMS MODE_TVT ", "                                         // then who plays with whom, see PlayersText
// n = bytes that may be read; false: not a mode line. team: who is in which team, -1 = alone.
static bool ModeFromChat(int author, const char* d, int n, bool* pvp, int (&team)[PLAYERS]) {
    constexpr int L = sizeof MODE_LINE - 1, C = sizeof MODE_COOP - 1, T = sizeof MODE_TEAMS - 1;
    if (!d || author != 0 || n < L || memcmp(d, MODE_LINE, L)) return false;   // only the host's own line counts
    d += L; n -= L; *pvp = !(n >= C && !memcmp(d, MODE_COOP, C));
    if (n >= T && !memcmp(d, MODE_TEAMS, T)) ReadTeams(d + T, n - T, team); else for (int& t : team) t = -1;
    return true;
}
