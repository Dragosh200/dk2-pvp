// Which chat lines switch a joining player's mod to co-op or to PvP, and with which teams.
#include "mode_line.h"
#include <cstdio>
static int bad;
static void Check(int author, const char* t, int n, bool line, bool pvp, const char* teams = "----") {
    bool got = false; int team[4] = {7, 7, 7, 7}; bool r = ModeFromChat(author, t, n, &got, team); char x[5] = "----";
    for (int p = 0; p < 4; p++) if (team[p] >= 0) x[p] = team[p] == 7 ? '-' : (char)('A' + team[p]);
    if (r != line || (r && got != pvp) || (r && strcmp(x, teams))) { printf("FAIL author=%d n=%d '%s': line=%d pvp=%d teams=%s\n", author, n, t, r, got, x); bad++; }
}
int main() {
    const char *co = MODE_LINE MODE_COOP " against the enemies of the map", *ffa = MODE_LINE MODE_FFA, *tvt = MODE_LINE MODE_TVT, *ter = MODE_LINE "Terrorists. Co-op commands the enemies";
    Check(0, co, (int)strlen(co) + 1, true, false);
    Check(0, ffa, (int)strlen(ffa) + 1, true, true);
    Check(0, tvt, (int)strlen(tvt) + 1, true, true);     // what v0.3.0 writes when every player is alone
    Check(0, ter, (int)strlen(ter) + 1, true, true);     // a player called "Co-op"
    const char *t2 = MODE_LINE MODE_TEAMS "1 vs 2", *t3 = MODE_LINE MODE_TEAMS "2 vs 1+3", *t4 = MODE_LINE MODE_TEAMS "1+4 vs 2+3", *no = MODE_LINE MODE_TEAMS "x";
    Check(0, t2, (int)strlen(t2) + 1, true, true, "AB--"); Check(0, t3, (int)strlen(t3) + 1, true, true, "BAB-"); Check(0, t4, (int)strlen(t4) + 1, true, true, "ABBA");
    Check(0, no, (int)strlen(no) + 1, true, true); Check(0, t4, (int)strlen(t4) - 4, true, true); Check(2, t4, (int)strlen(t4) + 1, false, false);
    Check(1, co, (int)strlen(co) + 1, false, false);     // typed by a joining player
    Check(0, "hello", 6, false, false);
    Check(0, co, 3, false, false); Check(0, co, 0, false, false); Check(0, co, -5, false, false);   // cut off
    if (strlen(co) > 63 || strlen(MODE_LINE MODE_TEAMS "1+2+3 vs 4") > 63) { printf("FAIL a mode line is longer than the game's 63 characters\n"); bad++; }
    printf(bad ? "" : "mode line: OK\n"); return bad != 0;
}
