// DK2 PvP, stage 2: troops of different owners fight each other.
// For now this only runs as a solo test (dk2pvp.ini: solotest=1): after deployment half of your troops
// become "player 2". It never runs in campaigns and switches itself off when anybody else connects.
#include "version.h"
#include "labels.h"
#include "zones.h"
#include "place.h"
#include "teams.h"
#include "mode_line.h"
#include "bot_learn.h"
#include "hook.h"
#include "offsets.h"
#include <cstdio>
#include <cstdarg>
#include <cmath>
#include <atomic>
#include <map>
#include <vector>
#include <string>

static uint8_t* g_base; static wchar_t g_dir[MAX_PATH]; static bool g_solo; static std::atomic<bool> g_pvp;
// g_pvp: the PvP rules are on (server side). g_clientPvp: this game draws other players' troops as opponents
// (client side); on a joining player's PC it comes from the host's mode line in the chat, since that PC does not run the rules.
static bool g_pvpMode; static std::atomic<bool> g_clientPvp; static bool g_soloSplit;
static int g_npcOwner = 0;                                            // owner mask of the player who commands the enemies during a match, 0 = nobody
static std::atomic<bool> g_npcMode;                                                // one player commands the map's enemies (chosen by the host, see the mode buttons)
static std::atomic<bool> g_coop;                                                   // the host chose co-op: the game's own rules, nothing below applies
static std::atomic<bool> g_tvt;                                                    // team vs team: two teams (g_team). None of the three: free for all, every player is a side
// g_side: owner mask -> mask of everybody on that player's side (teams.h), for the rules on the server; fixed during a match.
// g_clientSide: the same for what this PC draws; a joining player's PC reads the teams from the host's mode line.
static volatile int g_side[16], g_clientSide[16];
static int Side(int mask) { return OnePlayer(mask) ? g_side[mask] : mask; }
static int OneSide(int players) {                                      // everybody on the side these players share, 0 when they are on different ones (or nobody)
    int s = players ? Side(players & -players) : 0; return players & ~s ? 0 : s;
}
static bool Foes(int a, int b) { return OnePlayer(a) && OnePlayer(b) && !(g_side[a] & b); }
static CRITICAL_SECTION g_cs; static FILE* g_log;

static void Log(const char* f, ...) {
    EnterCriticalSection(&g_cs);
    if (g_log) {
        SYSTEMTIME t; GetLocalTime(&t); fprintf(g_log, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        va_list a; va_start(a, f); vfprintf(g_log, f, a); va_end(a); fputc('\n', g_log); fflush(g_log);
    }
    LeaveCriticalSection(&g_cs);
}
template <class T> static T& At(const void* p, uint32_t o) { return *(T*)((uint8_t*)p + o); }
static int Type(const void* h) { return At<int>(h, OFF_Human_Server_m_humanType); }
static int Owner(const void* h) { return At<int>(h, OFF_Human_Server_m_ownerMask); }
static float Health(const void* e) { return At<float>(e, OFF_Entity_Common_m_health); }
static unsigned Id(const void* e) { return At<unsigned>(e, OFF_Entity_Common_m_id); }
static bool IsHuman(const void* e) {
    return e && ((void* (*)(const void*))(*(void***)e)[1])(e) == *(void**)(g_base + RVA_HumanType);
}
static bool IsActionWP(const void* e) {    // an action waypoint of a troop's plan (ActionWP_Server)
    return e && ((void* (*)(const void*))(*(void***)e)[1])(e) == *(void**)(g_base + RVA_ActionWPType);
}
static bool Opponents(const void* a, const void* b) {
    return Type(a) == 0 && Type(b) == 0 && Foes(Owner(a), Owner(b));
}
static const char* TypeName(int t) { static const char* n[] = {"GOODGUY","BADGUY","HOSTAGE","CIVILIAN","RESCUED"}; return t >= 0 && t < 5 ? n[t] : "?"; }

static void DumpHumans(const char* why) {
    void* gs = *(void**)(g_base + RVA_pGameServer); if (!gs) return;
    void** pool = &At<void*>(gs, OFF_GameCommon_m_entityPool);
    Log("--- humans: %s", why); int other = 0;
    for (int i = 0; i < 12000; i++) {
        void* e = pool[i]; if (!IsHuman(e)) continue;
        if (Type(e) != 0) { other++; continue; }
        void* br = At<void*>(e, OFF_Human_Server_m_pBrain);
        Log("  id=%u %s owner=%d health=%.0f controllable=%d brain=%d", Id(e), TypeName(Type(e)), Owner(e), Health(e),
            At<uint8_t>(e, OFF_Human_Server_m_isControlable), br ? At<int>(br, OFF_AI_Brain_m_eBrainType) : -1);
    }
    Log("--- plus %d non-player humans", other);
}

static void* Server() { return *(void**)(g_base + RVA_pGameServer); }
static void Once(std::atomic<bool>& done, const char* msg) { if (!done.exchange(true)) Log("first time: %s", msg); }

static thread_local int t_inTarget = 0, t_oppChecks = 0;
static thread_local void* t_shooter = nullptr; // troop whose AI is shooting right now (set around TryShootingFirearm)
static bool (*oIsAThreat)(const void*, const void*);
static bool hIsAThreat(const void* me, const void* e) {
    bool r = oIsAThreat(me, e);
    if (r || !g_pvp || !IsHuman(e) || Health(e) <= 0 || !Opponents(me, e)) return r;
    static std::atomic<bool> d; Once(d, "a troop treats an opposing troop as a threat");
    if (t_inTarget) t_oppChecks++;
    return true;
}

// The game refuses to shoot when someone of the same type is in the line of fire. Same geometry here,
// but opponents do not count. Used only in PvP; otherwise the original runs.
static bool (*oFriendliesInLOF)(const void*, uint64_t, float, bool);
static bool hFriendliesInLOF(const void* me, uint64_t target, float radius, bool ignoreHostages) {
    if (!g_pvp) return oFriendliesInLOF(me, target, radius, ignoreHostages);
    float t[2]; memcpy(t, &target, 8);
    const float* o = &At<float>(me, OFF_Entity_Common_m_origin);
    float ax = o[0], az = o[2], dx = t[0] - ax, dz = t[1] - az, len = dx * dx + dz * dz;
    const void* list = (const uint8_t*)me + OFF_Human_Server_m_entitiesInView; // List: capacity, data at +8, count at +16
    const unsigned* ids = At<const unsigned*>(list, 8); int n = At<int>(list, 16);
    void** pool = &At<void*>(Server(), OFF_GameCommon_m_entityPool);
    for (int i = 0; i < n; i++) {
        const void* e = ids[i] < 12000 ? pool[ids[i]] : nullptr;
        if (!IsHuman(e) || Opponents(me, e)) continue;
        if (Type(e) != Type(me) && (ignoreHostages || Type(e) != 2)) continue;
        const float* q = &At<float>(e, OFF_Entity_Common_m_origin); float x = q[0] - ax, z = q[2] - az, tx = q[0] - t[0], tz = q[2] - t[1];
        float r = At<float>(e, OFF_Entity_Common_m_boundingCircleRadius) * At<float>(e, OFF_Entity_Common_m_scale) + radius; r *= r;
        if (x * x + z * z <= r || tx * tx + tz * tz <= r) return true;
        float k = len > 0 ? (x * dx + z * dz) / len : -1;
        if (k >= 0 && k <= 1 && (x - k * dx) * (x - k * dx) + (z - k * dz) * (z - k * dz) <= r) return true;
    }
    return false;
}

// Bullets pass through same-type humans (0 = ignore). For opponents return what the game returns for an enemy.
// The game's fog check is left out on purpose: an opponent you cannot see can still be hit.
static int (*oBulletFilter)(const void*, unsigned, void*);
static int hBulletFilter(const void* hit, unsigned flags, void* shooterId) {
    int r = oBulletFilter(hit, flags, shooterId);
    void* gs = Server(); unsigned id = (unsigned)(uintptr_t)shooterId;
    if (r || !g_pvp || !gs || *(void**)(g_base + RVA_pGameCommon) != gs || id >= 12000 || flags & 0x20) return r; // server side only
    const void* shooter = (&At<void*>(gs, OFF_GameCommon_m_entityPool))[id];
    if (shooter == hit || !IsHuman(shooter) || !IsHuman(hit) || !Opponents(shooter, hit)) return r;
    static std::atomic<bool> d; Once(d, "a bullet is allowed to hit an opposing troop");
    return flags & 2 ? 2 : 1;
}

// A grenade whose own side is spared (friendlyFire="false": flashbangs) spares by human type, so it did nothing to another
// player's troops. In PvP it works on opponents as it does on the enemies of the map; the thrower's own troops stay spared.
static bool HitsOpponent(const void* thrower, const void* victim) {     // both null or human (ProjectileDetonationHit)
    if (!g_pvp || !thrower || !victim || !Opponents(thrower, victim)) return false;
    static std::atomic<bool> d; Once(d, "a grenade that spares its own side works on an opponent's troop"); return true;
}
static uint8_t* BuildSpareOwnPatch() {
    uint8_t* mem = AllocNear(g_base + RVA_SpareOwn, 0x1000); if (!mem) return nullptr;
    uint8_t* end = EmitOrDecision(mem, SIG_SpareOwn, 7, 5, g_base + RVA_SpareOwnHit, g_base + RVA_SpareOwnNext, (void*)HitsOpponent, [](uint8_t*& p) {
        EMIT(0x48, 0x89, 0xf9, 0x4c, 0x89, 0xf2);                       // mov rcx,rdi ; mov rdx,r14
    });
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return nullptr;
    FlushInstructionCache(GetCurrentProcess(), mem, end - mem);
    return mem;
}

// --- Diagnostics for the solo test: where does the chain target -> line of fire -> shot stop?
// At most one line per hook per second, only while PvP is on and only for opposing troops.
static bool g_diag;
static bool Every(std::atomic<DWORD>& last) { if (!g_diag) return false; DWORD t = GetTickCount(), l = last; return t - l >= 1000 && last.compare_exchange_strong(l, t); }
// Silent ROE (the F button): a troop holds its fire until its player confirms. The game lets it return fire without that
// (AI::BrainPlayer::Think) only when a BADGUY has it in view, and no player's troop is one. In PvP a troop that an
// opponent fired at, hit or suppressed in the last seconds may shoot the opponent it is aiming at. As with the button,
// the permission holds until it has no target or takes another one.
constexpr int RETURN_FIRE_MS = 3000;                                  // game time, so a pause does not use it up
static int g_attackedAt[12000];                                       // server thread; per troop id, 0 = never in this match
static void Attacked(const void* h) { if (Id(h) < 12000) g_attackedAt[Id(h)] = At<int>(Server(), OFF_GameCommon_m_gameTime) + 1; }
static void ReturnFire(const void* me, void* target) {                 // right after Think chose its target, before it looks at the ROE
    if (!g_pvp || !At<bool>(me, OFF_Human_Server_m_roe) || Id(me) >= 12000 || !g_attackedAt[Id(me)]) return;
    uint8_t* b = At<uint8_t*>(me, OFF_Human_Server_m_pBrain); const void* tg = At<void*>(target, 0);
    if (!b || At<int>(b, OFF_AI_Brain_m_eBrainType) != 2 || target != b + OFF_AI_BrainPlayer_m_currentTarget) return;
    if (!IsHuman(tg) || !Opponents(me, tg) || At<int>(Server(), OFF_GameCommon_m_gameTime) + 1 - g_attackedAt[Id(me)] > RETURN_FIRE_MS) return;
    unsigned& allowed = At<unsigned>(b, OFF_AI_BrainPlayer_m_roeShootAllowTarget);
    if (allowed == Id(tg)) return;
    allowed = Id(tg); Log("roe: id=%u owner=%d was attacked and returns fire at id=%u without confirmation", Id(me), Owner(me), Id(tg));
}
static bool (*oUpdateEnemyTarget)(const void*, void*);
static bool hUpdateEnemyTarget(const void* me, void* t) {
    t_inTarget = 1; t_oppChecks = 0;
    bool r = oUpdateEnemyTarget(me, t); ReturnFire(me, t);
    t_inTarget = 0;
    { static std::atomic<DWORD> lastAny; const void* cur = At<void*>(t, 0);
      if (g_pvp && Every(lastAny)) Log("diag select: id=%u owner=%d r=%d target=%u opponentChecks=%d", Id(me), Owner(me), r, IsHuman(cur) ? Id(cur) : 0, t_oppChecks); }
    const void* tg = g_pvp ? At<void*>(t, 0) : nullptr; static std::atomic<DWORD> last;
    if (tg && IsHuman(tg) && Opponents(me, tg) && Every(last)) Log("diag target: id=%u owner=%d picked id=%u owner=%d r=%d", Id(me), Owner(me), Id(tg), Owner(tg), r);
    return r;
}
static void* (*oTargetState)(void*, const void*, const void*);
static void* hTargetState(void* st, const void* me, const void* tg) {
    void* r = oTargetState(st, me, tg); static std::atomic<DWORD> last;
    if (g_pvp && IsHuman(me) && IsHuman(tg) && Opponents(me, tg) && Every(last))
        Log("diag state: id=%u -> id=%u dist=%.1f los=%d inCover=%d", Id(me), Id(tg), At<float>(r, 0x14), At<int>(r, 0x18), At<bool>(r, 0x2e));
    return r;
}
static int (*oTryShooting)(void*, void*);
static int hTryShooting(void* me, void* t) {
    const void* tg = At<void*>(t, 0);
    void* prev = t_shooter; t_shooter = me;
    int r = oTryShooting(me, t); static std::atomic<DWORD> last;
    t_shooter = prev;
    if (r == 2 && g_pvp && IsHuman(tg) && Opponents(me, tg)) Attacked(tg);   // a shot at it, whether it hits or not
    if (g_pvp && tg && IsHuman(tg) && Opponents(me, tg) && Every(last)) Log("diag shoot: id=%u -> id=%u result=%d (0 wait 1 aim 2 shoot 3 reload)", Id(me), Id(tg), r);
    return r;
}

// --- Direct fire: the player behind every hitscan shot, whatever fired it.
// Firearm::Fire hands its raycast filter a user value that holds only the shooter's human type. A patch in Fire
// (ShotUserdata) puts the firearm's m_ownerId+1 in the high dword; the game's filter reads only the low one.
// A troop's weapon belongs to the troop: its AI (TryShootingFirearm, also area suppression and launchers) and its
// commands (door shotgun). A sniper's weapon belongs to the sniper position, which has no owner: the shot is made by
// the player whose EV_SNIPER_SHOT the server is handling, recorded at the entry of SniperPosition_Server::Net_ReceiveEvent.
static void* EntityType(const void* e) { return ((void* (*)(const void*))(*(void***)e)[1])(e); }
static const void* EntityById(unsigned id) { void* gs = Server(); return gs && id < 12000 ? (&At<void*>(gs, OFF_GameCommon_m_entityPool))[id] : nullptr; }
static bool IsSniper(const void* e) { return e && EntityType(e) == *(void**)(g_base + RVA_SniperType); }
static thread_local const void* t_sniper = nullptr; static thread_local int t_sniperSender = 0;
static void OnSniperEvent(const void* sniper, int sender, int ev, unsigned) {
    t_sniper = sniper; t_sniperSender = sender;
    if (g_pvp && ev == 36) Log("sniper: id=%u fires, ordered by owner %d", Id(sniper), sender);   // EV_SNIPER_SHOT
}
// Owner mask of the player who shoots with a weapon that belongs to entity e (0: no player, e.g. an enemy).
static int ShooterMask(const void* e) {
    if (IsHuman(e)) return Type(e) == 0 && OnePlayer(Owner(e)) ? Owner(e) : 0;
    if (e && e == t_sniper && IsSniper(e)) return OnePlayer(t_sniperSender) ? t_sniperSender : 0;
    return 0;
}
// Same, falling back to the troop whose AI is shooting (a weapon the troop does not own, e.g. a mounted one).
static int ShotMask(const void* weaponOwner) { int m = ShooterMask(weaponOwner); return m ? m : ShooterMask(t_shooter); }
static bool OpposesMask(int mask, const void* h) { return Type(h) == 0 && Foes(mask, Owner(h)); }

// Hitscan bullets: Firearm::Fire raycasts with this filter, which looks up a type x type friendly-fire table
// (GOODGUY -> GOODGUY = pass through). The shooter comes from the high dword of the user value (see above); a caller
// that passes only the type (FireProjectile's aiming ray) falls back to t_shooter.
// For an opposing troop return what the game returns for a hittable human.
static int (*oShotFilter)(const void*, unsigned, intptr_t);
static int hShotFilter(const void* hit, unsigned flags, intptr_t data) {
    int r = oShotFilter(hit, flags, (intptr_t)(int32_t)(uint32_t)data);   // exactly what the unpatched game passes
    if (r || !g_pvp || !hit) return r;
    uint32_t tag = (uint32_t)((uint64_t)data >> 32);                      // m_ownerId+1, or 0 / ~0 (sign of the type)
    bool fromFire = tag != 0 && tag != 0xffffffffu;
    const void* owner = fromFire ? EntityById(tag - 1) : nullptr;
    int mask = fromFire ? ShotMask(owner) : ShooterMask(t_shooter);
    void* ty = EntityType(hit);
    if (ty != *(void**)(g_base + RVA_HumanTemplateType) && ty != *(void**)(g_base + RVA_HumanType)) return r;
    if (Health(hit) <= 0 || !OpposesMask(mask, hit)) return r;
    static std::atomic<bool> d[4];
    if (IsHuman(owner) && owner == t_shooter) Once(d[0], "a hitscan bullet is allowed to hit an opposing troop (troop AI)");
    else if (IsHuman(owner)) Once(d[1], "a hitscan bullet fired on a direct command (door shotgun) hits an opposing troop");
    else if (IsSniper(owner)) Once(d[2], "a sniper's hitscan bullet hits an opposing troop");
    else Once(d[3], "a hitscan bullet hits an opposing troop (shooter from the troop AI, weapon not owned by the troop)");
    return flags & 2 ? 2 : 1;
}

// Suppression and damage reactions follow owners in PvP. Each function below is called by a patch at a type test
// of the game (see BuildDirectFirePatches) and says "treat this as the enemy case" for opposing troops.
// Near miss (Firearm::Fire, after a bullet that hit no human): a non-BADGUY shooter suppresses only BADGUYs; now also
// opposing troops. The game then adds the suppression only if the bullet passed within 1 m, so the log looks at the
// remembered troop on the next check (or the next scenario tick) to see whether its suppression went up.
static thread_local unsigned t_nmId; static thread_local float t_nmBefore; static thread_local int t_nmMask;
static float Suppression(const void* h) { return At<float>(h, OFF_Human_Server_m_suppressionAmount); }
static void NearMissLog() {
    unsigned id = t_nmId; t_nmId = 0;
    const void* h = id ? EntityById(id) : nullptr;
    if (!IsHuman(h) || Suppression(h) <= t_nmBefore) return;
    Attacked(h);
    static std::atomic<DWORD> last; DWORD t = GetTickCount(), l = last;
    if (t - l >= 1000 && last.compare_exchange_strong(l, t))
        Log("suppression: id=%u owner=%d %.0f -> %.0f, near miss by owner %d", id, Owner(h), t_nmBefore, Suppression(h), t_nmMask);
}
static bool PvpNearMiss(const void* weaponOwner, const void* h) {
    NearMissLog();
    if (!g_pvp || !IsHuman(h)) return false;
    int mask = ShotMask(weaponOwner);
    if (!OpposesMask(mask, h)) return false;
    t_nmId = Id(h); t_nmBefore = Suppression(h); t_nmMask = mask;
    return true;
}
// Human_Server::TakeDamage, "a friend next to me was hit": every non-BADGUY near a non-BADGUY victim is suppressed.
// The victim's opponents are not its friends.
static bool PvpNotFriendOf(const void* victim, const void* h) { return g_pvp && IsHuman(h) && Opponents(victim, h); }
// Human_Server::TakeDamage: the victim's AI gets SELF_TOOK_DAMAGE only from a hostile type (GOODGUY -> GOODGUY is not).
static bool PvpHostileHit(const void* attacker, const void* victim) {
    if (!g_pvp || !Opponents(attacker, victim)) return false;
    static std::atomic<bool> d; Once(d, "a troop hit by an opponent gets the AI reaction to an enemy hit (SELF_TOOK_DAMAGE)");
    return true;
}
// Human_Server::ProcessCmdAreaSuppression: a visible human of the shooter's own type inside the cone stops the fire.
// An opposing troop does not (it is usually the one being suppressed).
static bool PvpNotBlocking(const void* me, const void* h) {
    if (!g_pvp || !Opponents(me, h)) return false;
    static std::atomic<bool> d; Once(d, "area suppression: an opposing troop in the cone does not stop the fire");
    return true;
}

// The raw patches above, all in one page near the game. Every byte they rely on is checked by tools/gen_offsets.py.
enum { DF_USERDATA, DF_SNIPER, DF_NEARMISS, DF_FRIENDHIT, DF_HITREACTION, DF_SUPPRESSBLOCK, DF_KNOCKBACK, DF_COUNT };
// Melee: the damage and the stun are the game's own, but Human_Server::CmdKnockback never pushes a GOODGUY back. A troop
// struck by an opponent is pushed like an enemy; the game keeps it out of walls. Doors and damage areas are unchanged.
static thread_local const void* t_melee = nullptr;                       // the troop whose melee command is running
static bool (*oMeleeAttack)(void*, void*);
static bool hMeleeAttack(void* me, void* cmd) { const void* prev = t_melee; t_melee = me; bool r = oMeleeAttack(me, cmd); t_melee = prev; return r; }
static bool PvpPush(const void* victim) {
    if (!g_pvp || !t_melee || !Opponents(t_melee, victim)) return false;
    static std::atomic<bool> d; Once(d, "melee: a troop struck by an opponent is pushed back like an enemy");
    return true;
}
static bool BuildDirectFirePatches(uint8_t* out[DF_COUNT]) {
    uint8_t* mem = AllocNear(g_base + RVA_ShotUserdata, 0x1000); if (!mem) return false;
    uint8_t* p = mem; auto at = [](uint32_t rva) { return (const void*)(g_base + rva); };
    static_assert(OFF_Firearm_m_ownerHumanType < 0x80 && OFF_Equipment_m_ownerId < 0x80, "disp8 below");
    // Firearm::Fire, rbx = this: user value = m_ownerHumanType (low dword, as before) | (m_ownerId + 1) << 32.
    out[DF_USERDATA] = p;
    EMIT(0x8b, 0x43, (uint8_t)OFF_Firearm_m_ownerHumanType);           // mov eax,[rbx+m_ownerHumanType]
    EMIT(0x51);                                                          // push rcx
    EMIT(0x8b, 0x4b, (uint8_t)OFF_Equipment_m_ownerId);                 // mov ecx,[rbx+m_ownerId]
    EMIT(0xff, 0xc1, 0x48, 0xc1, 0xe1, 0x20, 0x48, 0x09, 0xc8);          // inc ecx ; shl rcx,32 ; or rax,rcx
    EMIT(0x59);                                                          // pop rcx
    memcpy(p, SIG_ShotUserdata + 4, 4); p += 4;                          // mov [rbp-30h],rax (original)
    JmpAbs(p, at(RVA_ShotUserdataNext));
    // SniperPosition_Server::Net_ReceiveEvent(this, sender mask, event, ...): remember who gives this sniper orders.
    out[DF_SNIPER] = p; p = EmitEntryCall(p, g_base + RVA_SniperEvent, SIG_SniperEvent, sizeof SIG_SniperEvent, (void*)OnSniperEvent);
    // Fire, near miss for the human in rax: a BADGUY (cmp ecx,1 ; equal) or PvpNearMiss(owner entity at [rbp+slot]) -> suppress.
    out[DF_NEARMISS] = p;
    p = EmitOrDecision(p, SIG_NearMiss, 3, 4, at(RVA_NearMissHit), at(RVA_NearMissSkip), (void*)PvpNearMiss, [](uint8_t*& p) {
        EMIT(0x48, 0x89, 0xc2, 0x48, 0x8b, 0x4d, FIRE_OWNER_SLOT);       // mov rdx,rax ; mov rcx,[rbp+slot]
    });
    // TakeDamage (victim r14), friend-hit suppression for the human in rax: a BADGUY (cmp ecx,1 ; equal) or an opponent -> skip.
    out[DF_FRIENDHIT] = p;
    p = EmitOrDecision(p, SIG_FriendHit, 3, 4, at(RVA_FriendHitSkip), at(RVA_FriendHitApply), (void*)PvpNotFriendOf, [](uint8_t*& p) {
        EMIT(0x4c, 0x89, 0xf1, 0x48, 0x89, 0xc2);                       // mov rcx,r14 ; mov rdx,rax
    });
    // TakeDamage, AI reaction: hostile by the type table (cmp byte [rdx+rax],r12b ; not equal) or attacker rdi opposes victim r14.
    out[DF_HITREACTION] = p;
    p = EmitOrDecision(p, SIG_HitReaction, 4, 5, at(RVA_HitReactionHostile), at(RVA_HitReactionFriendly), (void*)PvpHostileHit, [](uint8_t*& p) {
        EMIT(0x48, 0x89, 0xf9, 0x4c, 0x89, 0xf2);                       // mov rcx,rdi ; mov rdx,r14
    });
    // ProcessCmdAreaSuppression (this = rbx), human rdi in the cone: another type (cmp [rbx+138h],eax ; not equal) or an
    // opponent -> it does not stop the fire.
    out[DF_SUPPRESSBLOCK] = p;
    p = EmitOrDecision(p, SIG_SuppressBlock, 6, 5, at(RVA_SuppressBlockSkip), at(RVA_SuppressBlockCheck), (void*)PvpNotBlocking, [](uint8_t*& p) {
        EMIT(0x48, 0x89, 0xd9, 0x48, 0x89, 0xfa);                       // mov rcx,rbx ; mov rdx,rdi
    });
    // CmdKnockback, victim rbx: not a GOODGUY (cmp [rbx+138h],r13d ; not equal) or struck by an opponent -> pushed.
    out[DF_KNOCKBACK] = p;
    p = EmitOrDecision(p, SIG_Knockback, 7, 5, at(RVA_KnockbackPush), at(RVA_KnockbackDone), (void*)PvpPush, [](uint8_t*& p) {
        EMIT(0x48, 0x89, 0xd9);                                         // mov rcx,rbx
    });
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return false;
    FlushInstructionCache(GetCurrentProcess(), mem, p - mem);
    return true;
}

static bool SomeoneElseConnected(void* gs) {
    for (int i = 1; i < 4; i++) if (At<int>(gs, OFF_GameServer_m_clients + i * SIZE_sClient + OFF_sClient_state) != 0) return true;
    return false;
}
template <class F> static void EachTroop(void* gs, F f) {
    void** pool = &At<void*>(gs, OFF_GameCommon_m_entityPool);
    for (int i = 0; i < 12000; i++) if (IsHuman(pool[i]) && Type(pool[i]) == 0) f(pool[i]);
}
// --- Per-player fog of war.
// The server builds one snapshot per tick for everyone and sends each client a delta between the snapshot
// that client last acknowledged (one of the 48 in m_snapshots, or the base snapshot) and the current one.
// For each client we keep our own copy of every snapshot we sent it, in which opposing troops that none of
// its troops can see carry the game's own "hidden" flag (8) and their last known state. While writing the
// delta for that client, both ends are swapped for those copies, so the client always gets a delta against
// exactly what it holds. A copy exists only when it differs from the real snapshot.
constexpr int RING = 48, MAXID = 12000; // m_snapshots is Snapshot[48]
struct Shadow { bool used = false; uint32_t time = 0; std::vector<uint8_t> buf; alignas(8) uint8_t snap[SIZE_Snapshot]; };
static Shadow g_shadow[4][RING]; static int g_lastSlot[4] = {-1, -1, -1, -1};
static thread_local int t_client = -1;
static void ForgetSeen(int c);
static void ForgetClient(int c) { ForgetSeen(c); for (auto& s : g_shadow[c]) s.used = false; g_lastSlot[c] = -1; }
static int SlotOf(void* gs, const void* snap) {
    intptr_t d = (const uint8_t*)snap - ((uint8_t*)gs + OFF_GameServer_m_snapshots);
    return d >= 0 && d % SIZE_Snapshot == 0 && d / SIZE_Snapshot < RING ? (int)(d / SIZE_Snapshot) : -1;
}
// NPC mode: the map's snipers belong to the players with troops, never to the one who commands the enemies. What a sniper
// has in view counts as seen by them (EachSniperView).
template <class F> static void EachSniperView(F f) {
    uint8_t* head = g_base + RVA_SniperList; uint8_t* node = At<uint8_t*>(head, 8);
    for (int i = 0; node && node != head && i < 64; i++) {
        void* e = At<void*>(node, 0x18); if (!e) break;
        const void* l = (uint8_t*)e + OFF_SniperPosition_Server_m_badguysInView; const unsigned* ids = At<const unsigned*>(l, 8);
        for (int k = 0, n = At<int>(l, 16); ids && k < n; k++) if (ids[k] < (unsigned)MAXID) f(ids[k]);
        node = At<uint8_t*>(e, OFF_SniperPosition_Server_linkType + 8);
    }
}
static void (*oSniperSees)(void*, void*);
static void hSniperSees(void* sniper, void* e) {
    if (!g_pvp || !g_npcOwner || !IsHuman(e) || Type(e) != 0 || Owner(e) != g_npcOwner) return oSniperSees(sniper, e);
    // The original adds only BADGUYs. This runs on the game's vision thread, so the troop itself is not changed.
    if (Health(e) <= 0) return;
    uint8_t* l = (uint8_t*)sniper + OFF_SniperPosition_Server_m_badguysInView; int& n = At<int>(l, 16);   // List: capacity, data +8, count +16, fixed +20
    if (n >= At<int>(l, 0)) { if (At<bool>(l, 20)) return; ((void (*)(void*, int))(g_base + RVA_ListReserve))(l, n ? n * 2 | 1 : 1); }
    At<unsigned*>(l, 8)[n++] = Id(e);
    static std::atomic<bool> d; Once(d, "npc mode: a sniper sees a taken-over enemy");
}
// The vision loop never tests a GOODGUY for a sniper, so the function above was not even called for a taken-over enemy.
// Two raw patches in FieldOfView_Server::Update let these through; distance, angle and line of sight stay the game's own.
static bool SniperTarget(const void* h) { return g_pvp && g_npcOwner && Type(h) == 0 && Owner(h) == g_npcOwner; }
static void SniperPool(uint8_t* eyes, int n) {                         // the loop's own copy of the types, not used by troops any more
    for (int i = 0; i < n; i++) if (const void* h = At<void*>(eyes + i * 0x30, 0)) if (SniperTarget(h)) At<int>(eyes + i * 0x30, 8) = 1;
}
static bool BuildSniperPatches(uint8_t* out[2]) {
    uint8_t* mem = AllocNear(g_base + RVA_SniperPool, 0x1000); if (!mem) return false;
    uint8_t* p = out[0] = mem;
    EmitCall(p, (const void*)SniperPool, false, [](uint8_t*& p) {
        EMIT(0x48, 0x8d, 0x4d, 0x50, 0x89, 0xda);                       // lea rcx,[rbp+50h] ; mov edx,ebx
    });
    memcpy(p, SIG_SniperPool, sizeof SIG_SniperPool); p += sizeof SIG_SniperPool;   // its test sets the flags of the jump that follows
    JmpAbs(p, g_base + RVA_SniperPoolNext);
    // Human rax and a sniper: not a GOODGUY (cmp [rax+138h],0 ; not equal) or a taken-over enemy -> look.
    out[1] = p;
    p = EmitOrDecision(p, SIG_SniperGate, 7, 5, g_base + RVA_SniperGateLook, g_base + RVA_SniperGateSkip, (void*)SniperTarget, [](uint8_t*& p) {
        EMIT(0x48, 0x89, 0xc1);                                         // mov rcx,rax
    });
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return false;
    FlushInstructionCache(GetCurrentProcess(), mem, p - mem);
    return true;
}
static uint8_t* Entry(void* list, int i) { return At<uint8_t*>(list, 8) + i * SIZE_Snapshot_sEntityState; }
// The client hides an entity by a bit in its serialized state: Entity_Server::IsHiddenInFog(). To hide a troop
// from one client only, its state is written again with that function forced to true for this thread and entity.
static thread_local const void* t_forceHidden = nullptr;
static bool (*oHiddenInFog)(const void*);
static bool hHiddenInFog(const void* e) { return e == t_forceHidden || oHiddenInFog(e); }
static int WriteStateWithoutMarker(const void* h, uint8_t* out);
static int WriteHiddenState(const void* h, uint8_t* out) {
    // Without its marker too: this state stays on the client as the troop's silhouette, Fire button included.
    t_forceHidden = h; int n = WriteStateWithoutMarker(h, out); t_forceHidden = nullptr;
    return n;
}
// A player troop's state also carries its "line of fire blocked" marker (e.g. the Fire button of the silent ROE),
// which names an entity: its current target or whatever stands in the way. If that entity is hidden from this
// client, the marker would point at it through the fog; such a troop is written again with that LOS result cleared.
// Runs on the server thread, the same one that runs the AI, so the brain is not changed under anyone's feet.
constexpr uint32_t BRAIN_LOS = OFF_AI_BrainPlayer_m_currentTarget + OFF_AI_sFirearmTarget_state + OFF_AI_sFirearmTarget_sState_los;
static void* PlayerBrain(const void* h) { void* b = At<void*>(h, OFF_Human_Server_m_pBrain); return b && At<int>(b, OFF_AI_Brain_m_eBrainType) == 2 ? b : nullptr; }
template <class Hidden> static bool MarkerPointsAtHidden(const void* h, Hidden hidden) {
    void* b = PlayerBrain(h); if (!b) return false;
    const void* tgt = At<void*>(b, OFF_AI_BrainPlayer_m_currentTarget);                    // sFirearmTarget::pHuman
    const void* solid = At<void*>(b, BRAIN_LOS + OFF_AI_sLOS_pFirstSolid);
    return (tgt && hidden(tgt)) || (solid && hidden(solid));
}
// Results the game draws a marker for (Human_Server::Net_SerializeStateWrite): 3 = held by the ROE or blind fire, 5 and 6 = blocked.
static bool HasMarker(const void* h) {
    void* b = PlayerBrain(h); if (!b) return false;
    int los = At<int>(b, BRAIN_LOS + OFF_AI_sLOS_state); return los == 3 || los == 5 || los == 6;
}
static int WriteStateWithoutMarker(const void* h, uint8_t* out) {
    void* b = PlayerBrain(h); int none = 0, &los = b ? At<int>(b, BRAIN_LOS + OFF_AI_sLOS_state) : none;
    int was = los; los = 0;                                                                  // LOS_SOLID: no marker
    alignas(8) uint8_t bp[0x20] = {}; At<uint8_t*>(bp, 0) = out; At<int>(bp, 8) = 0xff;      // BitPacker, set up as Net_CreateSnapshot does
    ((void (*)(const void*, void*))(*(void***)h)[0x28 / 8])(h, bp);                          // Net_SerializeStateWrite
    los = was;
    return At<int>(bp, 0xc) + (At<int>(bp, 0x10) != 0);
}
// --- Private plans (PvP).
// A troop's plan reaches the other players by three ways: its path, as entity events (EV_HUMAN_SET_WAYPOINTS, the
// whole path, from Human_Server::Net_SendSetWaypointsEvent; EV_HUMAN_PATH_MODIFY, each edit, which the server relays
// from the planning player to everybody); its action waypoints, which are ActionWP_Server entities in the snapshot;
// and the player's go-code presses and map drawings, which the server relays to everybody as commands. In PvP each
// player keeps all of it: the action waypoints are left out of the other players' snapshot copies (BuildMasked) and
// the commands are taken out of their outgoing queues right before a packet is written (hSerializeCommands). An
// opponent's plan stays hidden even while the troop itself is in view, as an AI enemy's would.
// With pvp=1 this starts at map load, so nothing leaks during deploy; the solo test starts it at its split.
constexpr int SCMD_ENTITY_EVENT = 4, SCMD_EXECUTE_GOCODE = 6, SCMD_DRAW_STUFF = 12;   // eServerCommand
constexpr int EV_HUMAN_SET_WAYPOINTS = 4, EV_HUMAN_PATH_MODIFY = 33;                    // Entity_Common::eEntityEvent
static bool ModeChoice(void* gs) { return g_pvpMode && !At<bool>(gs, OFF_GameServer_m_isCampaignMap); }   // the host may choose a mode for this map
static std::atomic<bool> g_bot{true};                                  // bot= in the ini and the OPPONENT button: alone in a PvP mode, the other side is a bot
static bool BotWanted(void* gs) { return g_bot && ModeChoice(gs) && !g_coop && !SomeoneElseConnected(gs); }
static void BotHear(const void* by, const float* at);
static bool PlansPrivate(void* gs) { return g_pvp || (ModeChoice(gs) && !g_coop); }
static bool OtherPlayersTroop(const void* h, int mask) { return h && Type(h) == 0 && OnePlayer(Owner(h)) && Owner(h) != mask; }   // not theirs to command
static bool FoesTroop(const void* h, int mask) { return h && Type(h) == 0 && Foes(Owner(h), mask); }                             // hidden from them; teammates share vision and plans, as in the game's co-op
// The troop an action waypoint belongs to (sActionWP::ownerId); an orphaned waypoint keeps it.
static const void* WaypointOwner(void* gs, const void* wp) {
    unsigned o = At<unsigned>(wp, OFF_ActionWP_Server_m_action + OFF_sActionWP_ownerId);
    const void* h = o < MAXID ? (&At<void*>(gs, OFF_GameCommon_m_entityPool))[o] : nullptr;
    return IsHuman(h) ? h : nullptr;
}
// --- Start areas (free for all and team vs team, two or more sides).
// The map's deploy slots are split into areas (zones.h) and each area belongs to a side: a player, or a team. At first
// every side gets about the same; the host changes it on the deploy screen by clicking the areas' labels. The server
// decides: it refuses to put a troop on another side's slot (RefuseEvent), and in each player's snapshot copy it marks
// the others' slots as hidden in fog and empty, so nobody sees where an opponent deploys. On the player's own PC the
// deploy screen then blocks those slots (hDeployUpdate). Players without this version of the mod are not restricted,
// their deploy screen could not show it; the version check has warned everyone.
static uint8_t g_everSeen[4][MAXID / 8 + 1];                         // per player: opposing troops it has seen (server thread)
static char g_peerVersion[4][16];                                    // from the version check; "" = no mod or an old one
static bool g_zoneTest = false;                                      // zonetest=N: alone, the deploy screen behaves as if N players were connected (start areas, and the slots of whoever commands the enemies)
static int g_pretend = 0;                                            // players in such a test (zonetest=2-4, or solotest=2-4, where the host may use every slot), 0 = none
static bool IsDeploySlot(const void* e) { return e && ((void* (*)(const void*))(*(void***)e)[1])(e) == *(void**)(g_base + RVA_DeploySlotType); }
template <class F> static void EachDeploySlot(F f) {                   // DeploySlot_Server::typeList: {owner?, next, prev, entity}
    uint8_t* head = g_base + RVA_DeploySlots; uint8_t* node = At<uint8_t*>(head, 8);
    for (int i = 0; node && node != head && i < 1000; i++) { void* e = At<void*>(node, 0x18); if (!e) break; f(e); node = At<uint8_t*>(e, OFF_DeploySlot_Server_linkType + 8); }
}
static std::vector<ZoneSlot> CollectSlots() {
    std::vector<ZoneSlot> s;
    EachDeploySlot([&](void* e) {
        const int* c = &At<int>(At<void*>(e, OFF_Entity_Common_m_pTemplate), OFF_DeploySlot_Template_constraints);   // {mandatory, concealment, mobility, unit}
        s.push_back({Id(e), At<float>(e, OFF_Entity_Common_m_origin), At<float>(e, OFF_Entity_Common_m_origin + 8), !c[1] && !c[2] && !c[3], -1});
    });
    return s;
}
static int ConnectedPlayers(void* gs) {
    int m = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t* cl = (uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient;
        if (At<int>(cl, OFF_sClient_state) != 0 && At<unsigned>(cl, OFF_sClient_index) < 4) m |= 1 << At<unsigned>(cl, OFF_sClient_index);
    }
    return m;
}
static int Players(void* gs) {                                         // who plays, or would: with the bot, or with the pretended players of a test
    int m = ConnectedPlayers(gs); if (m != 1) return m;
    return g_pretend ? (1 << g_pretend) - 1 : BotWanted(gs) ? 3 : 1;
}
// The host's choices, made by the client's thread and used by the server's: under g_choice.
static CRITICAL_SECTION g_choice; struct Choice { Choice() { EnterCriticalSection(&g_choice); } ~Choice() { LeaveCriticalSection(&g_choice); } };
static int g_team[PLAYERS] = {0, 1, 0, 1};                            // team vs team: 0 = A, 1 = B
static std::vector<int> g_areaClicks;                                 // labels clicked since the server last looked
static struct AreaView { bool on = false, teams = false, attack = false, noRoom = false, moved = false; int side[4] = {}, version = 0; float apart = 0; std::vector<ZoneSlot> slots; std::vector<StartArea> areas; } g_areaView;   // for the panel and the labels
static struct { int area = -1, serial = 0, version = 0; Spot to{}; } g_areaMove;   // an area being dragged on the map; serial: a new one for every drag
static bool g_areaReset = false;                                      // every slot back to where the map has it
static bool TeamsOn(void* gs) { return g_tvt && ModeChoice(gs) && (g_pretend || __builtin_popcount(ConnectedPlayers(gs)) > 1); }   // alone against the bot there is nothing to choose
static void UpdateSides(void* gs) {                                    // server thread
    if (g_pvp) return;                                                 // fixed until the match is over
    int t[16]; const bool teams = TeamsOn(gs);
    { Choice lock; if (teams) FixTeams(g_team, Players(gs)); MakeSides(t, teams ? g_team : nullptr); }
    for (int m = 0; m < 16; m++) { g_side[m] = t[m]; g_clientSide[m] = t[m]; }
}
// Server thread only. map: the slots as the map has them; moved: where the host has put some of them instead.
static struct {
    int players = 0, sides = 0, side[4] = {}, serial = 0, version = 0; bool teams = false, touched = false, attack = false, noRoom = false;
    struct Known { void* e; float x, z; }; std::vector<Known> known; std::map<unsigned, Spot> moved; Ground ground;
    std::vector<ZoneSlot> map, slots, shape; std::vector<StartArea> areas;
} g_zones;
static int SlotSide(const ZoneSlot& z) { return z.zone >= 0 && z.zone < (int)g_zones.areas.size() ? g_zones.areas[z.zone].side : -1; }   // index into g_zones.side
static bool SameSlots(const std::vector<ZoneSlot>& a, const std::vector<ZoneSlot>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) if (a[i].id != b[i].id || a[i].x != b[i].x || a[i].z != b[i].z) return false;
    return true;
}
static bool ModeOpen(void* gs); static int Terrorist(void* gs);
template <class F> static void EachTroop(void* gs, F f);
// Puts every deploy slot where it belongs now. The position of an entity is part of the state every player gets, so the
// slot moves on their screens as well (hDeployUpdate); a troop deployed on it starts there (hDeployHuman).
static void PutSlots(bool asInMap) {
    auto& z = g_zones;
    EachDeploySlot([&](void* e) {
        auto k = std::find_if(z.known.begin(), z.known.end(), [&](auto& a) { return a.e == e; }); if (k == z.known.end()) return;
        for (auto& s : z.map) if (s.id == Id(e)) {
            Spot to{s.x, s.z}; if (auto m = z.moved.find(s.id); !asInMap && m != z.moved.end()) to = m->second;
            const float* o = &At<float>(e, OFF_Entity_Common_m_origin);
            if (o[0] != to.x || o[2] != to.z) {
                float at[3] = {to.x, o[1], to.z}; alignas(16) float m[12] = {}; const float* r = &At<float>(e, OFF_Entity_Common_m_left);   // left, up, forward: the columns of the matrix
                for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) m[i * 3 + j] = r[j * 3 + i];
                ((void (*)(void*, const float*, const float*, float))(g_base + RVA_SetTransform))(e, at, m, At<float>(e, OFF_Entity_Common_m_scale));
            }
            k->x = to.x; k->z = to.z;
        }
    });
}
static void ReadGround(void* gs) {                                     // once per map, when the host moves the first area
    const void* pf = At<void*>(gs, OFF_GameCommon_m_pPathfinder); auto& z = g_zones; if (!pf || !At<void*>(pf, OFF_Pathfinder_m_cellFlags)) return;
    const uint32_t* f = At<uint32_t*>(pf, OFF_Pathfinder_m_cellFlags); const int w = At<int>(pf, OFF_Pathfinder_m_width), h = At<int>(pf, OFF_Pathfinder_m_height);
    if (w < 8 || h < 8 || w > 4096 || h > 4096) { Log("WARNING start areas: cannot be moved, unknown map size %d x %d", w, h); return; }
    std::vector<Spot> starts; for (auto& s : z.map) starts.push_back({s.x, s.z});
    z.ground.init(w, h, starts, [&](int i, int j) { return (f[(size_t)j * w + i] & 4) != 0; });   // bit 4: what no path crosses
    int cells = 0, good = 0; for (uint8_t c : z.ground.ok) cells += c; for (auto& s : starts) good += z.ground.fits(s);
    Log("%sstart areas: they can be moved over %d m2 of this map; %d of its %d slots are on that ground", good * 2 < (int)starts.size() ? "WARNING " : "", cells / 16, good, (int)starts.size());
}
static bool UpdateZones(void* gs) {
    auto& z = g_zones; bool seen = true;
    EachDeploySlot([&](void* e) {                                      // a slot that is new, or not where it was put: the map has been loaded, or loaded again
        const float* o = &At<float>(e, OFF_Entity_Common_m_origin);
        if (std::none_of(z.known.begin(), z.known.end(), [&](auto& k) { return k.e == e && k.x == o[0] && k.z == o[2]; })) seen = false;
    });
    bool fresh = false;
    if (!seen) {
        auto map = CollectSlots(); if (!SameSlots(map, z.map)) { fresh = true; z.moved.clear(); z.ground = {}; }   // the same map again keeps what the host has set up
        z.map = map; z.known.clear(); EachDeploySlot([](void* e) { const float* o = &At<float>(e, OFF_Entity_Common_m_origin); g_zones.known.push_back({e, o[0], o[2]}); });
    }
    if (!ModeChoice(gs) || g_coop) { PutSlots(true); return false; }
    // The sides. Terrorists: everybody else attacks, from all the areas; the host can only move them.
    const int players = Players(gs); const bool teams = TeamsOn(gs) && !g_npcMode, attack = g_npcMode; int side[4] = {}, need[4], n = 0;
    if (attack) { int t = 1 << Terrorist(gs); side[n++] = players & ~t ? players & ~t : t == 1 ? 2 : 1; }
    else if (teams) { Choice lock; for (int t = 0; t < 2; t++) if (int m = TeamMask(g_team, players, t)) side[n++] = m; }
    else for (int p = 0; p < 4; p++) if (players >> p & 1) side[n++] = 1 << p;
    if (n < 2 && !attack) { PutSlots(true); return false; }
    for (int i = 0; i < n; i++) need[i] = __builtin_popcount(side[i]);
    // Used slots are deleted once their player is ready. The areas must not move then, so they are only made again for
    // a new map or when the sides change: a player joins or leaves, another mode, other teams.
    // Teams that change after the host has handed out the areas keep them, and so does the same map played again.
    const bool same = teams == z.teams && attack == z.attack && n == z.sides && (attack || (teams ? z.touched || !memcmp(side, z.side, sizeof side) : players == z.players));
    bool changed = memcmp(side, z.side, sizeof side) != 0, reset, noRoom = z.noRoom; decltype(g_areaMove) move;
    { Choice lock; reset = g_areaReset; g_areaReset = false; move = g_areaMove; g_areaMove.area = -1; }
    if (reset) { z.moved.clear(); fresh = true; noRoom = false; Log("start areas: back to the places of the map"); }
    fresh = fresh || !same;
    z.players = players; z.teams = teams; z.attack = attack; z.sides = n; memcpy(z.side, side, sizeof side);
    if (fresh) {
        ZoneResult r; z.slots = z.map; for (auto& s : z.slots) if (auto m = z.moved.find(s.id); m != z.moved.end()) { s.x = m->second.x; s.z = m->second.z; }
        z.areas = MakeAreas(z.slots, n, need, &r); z.touched = false; changed = true; z.version++;
        if (r.zones) Log("start areas: %d players, %d sides, %d slots in %d areas, %.1f m between sides, smallest side has %d free-choice slots per player", __builtin_popcount(players), n, (int)z.slots.size(), (int)z.areas.size(), r.distance, r.smallest);
        else { Log("start areas: not possible, the map has %d deploy slots", (int)z.slots.size()); z.slots.clear(); z.areas.clear(); }
    }
    // The host drags an area over the map: its slots follow at once, as far as the ground allows.
    if (move.area >= 0 && move.version == z.version && move.area < (int)z.areas.size() && ModeOpen(gs)) {
        if (z.ground.ok.empty()) ReadGround(gs);
        if (move.serial != z.serial) { z.serial = move.serial; z.shape = z.slots; }
        std::vector<Spot> taken; EachTroop(gs, [&](void* h) { const float* o = &At<float>(h, OFF_Entity_Common_m_origin); taken.push_back({o[0], o[2]}); });
        noRoom = z.ground.ok.empty() || !PlaceArea(z.ground, z.slots, z.shape, move.area, move.to, taken);
        if (!noRoom) {
            for (auto& s : z.slots) if (s.zone == move.area) z.moved[s.id] = {s.x, s.z};
            const Spot m = AreaMiddle(z.slots, move.area); z.areas[move.area].x = m.x; z.areas[move.area].z = m.z; z.touched = changed = true;
        }
    }
    if (noRoom != z.noRoom) { z.noRoom = noRoom; changed = true; }
    {
        Choice lock;
        for (int a : g_areaClicks) if (a < (int)z.areas.size() && !attack) {
            NextSide(z.areas, a, n); z.touched = changed = true; char who[16]; PlayersText(who, z.areas[a].side < 0 ? 0 : side[z.areas[a].side]);
            Log("start areas: area %d (%.0f, %.0f) now belongs to player %s", a + 1, z.areas[a].x, z.areas[a].z, *who ? who : "nobody");
        }
        g_areaClicks.clear();
        if (changed || !g_areaView.on) {
            auto& v = g_areaView; v.on = !z.areas.empty(); v.teams = teams; v.attack = attack; v.noRoom = noRoom; v.moved = !z.moved.empty(); v.version = z.version; v.apart = SidesApart(z.slots, z.areas);
            memcpy(v.side, side, sizeof side); v.slots = z.slots; v.areas = z.areas;
        }
    }
    PutSlots(false);
    return !attack && !z.slots.empty();
}
static bool g_zonesOn = false;                                        // every side has its own areas; as of the last Zones()
static bool Zones(void* gs) {                                          // once per server tick, before the first player's packet: brings g_zones up to date
    if ((g_zonesOn = UpdateZones(gs))) return true;
    Choice lock; if (g_npcMode && ModeChoice(gs)) return false;         // the attackers' areas stay in view
    g_areaView.on = false; g_areaClicks.clear(); return false;
}
// --- Who commands the enemies in NPC mode: the player the host chose, otherwise the first one who is not the host.
// Alone (solo test) 0 = the host commands them, 1 = "player 2" does and the host attacks.
static std::atomic<int> g_terrorist{-1};                              // the host's choice, a client index
static std::atomic<bool> g_allBlocked{false};                         // this PC: every deploy slot belongs to somebody else
static int Terrorist(void* gs) {
    int m = ConnectedPlayers(gs), t = g_terrorist;
    if (__builtin_popcount(m) < 2) return t == 1 ? 1 : 0;
    return t >= 0 && m >> t & 1 ? t : __builtin_ctz(m & ~1);
}
static bool NpcRoles(void* gs) { return g_npcMode && PlansPrivate(gs) && __builtin_popcount(ConnectedPlayers(gs)) >= (g_zoneTest ? 1 : 2); }
static bool SlotBlocked(void* gs, const void* slot, int c) {            // may player c not use this slot?
    if (c >= 0 && c < 4 && NpcRoles(gs)) return c == Terrorist(gs) && !strcmp(g_peerVersion[c], DK2PVP_VERSION);   // the attackers may use all
    if (c < 0 || c > 3 || strcmp(g_peerVersion[c], DK2PVP_VERSION) || !g_zonesOn || !(g_zones.players >> c & 1)) return false;
    if (g_solo && g_pretend && !g_zoneTest && g_zones.players != ConnectedPlayers(gs)) return false;   // solotest=2-4: the host places everybody's troops
    for (auto& s : g_zones.slots) if (s.id == Id(slot)) { int k = SlotSide(s); return k < 0 || !(g_zones.side[k] >> c & 1); }
    return false;
}
static std::vector<ZoneSlot> g_soloSlots;                            // all slots as they were when the troops were deployed
static int WriteBlockedSlot(void* slot, uint8_t* out) {
    int& n = At<int>(slot, OFF_DeploySlot_Server_m_deployedSize); int was = n; n = 0;
    alignas(8) uint8_t bp[0x20] = {}; At<uint8_t*>(bp, 0) = out; At<int>(bp, 8) = 0xff;
    float* o = &At<float>(slot, OFF_Entity_Common_m_origin), x = o[0], z = o[2];
    for (auto& s : g_zones.map) if (s.id == Id(slot)) { o[0] = s.x; o[2] = s.z; }   // as the map has it: a slot the host has moved must not tell where
    t_forceHidden = slot; ((void (*)(const void*, void*))(*(void***)slot)[0x28 / 8])(slot, bp); t_forceHidden = nullptr;
    o[0] = x; o[2] = z; n = was; return At<int>(bp, 0xc) + (At<int>(bp, 0x10) != 0);
}
// Somebody is still deploying in a PvP game with several players: troops of those who are ready already stand on the map.
static bool DeployFog(void* gs) {
    return !g_pvp && (At<unsigned>(gs, OFF_GameCommon_m_gameFlags) & 0x1e00) && PlansPrivate(gs) && __builtin_popcount(ConnectedPlayers(gs)) >= 2;
}
// Client side, every frame of the deploy screen: a slot the server hides from this player is empty, accepts nothing and is not shown.
static void SetVisible(void* item, bool on) { ((void (*)(void*, bool))(*(void***)item)[0x48 / 8])(item, on); }   // GUI::Item::SetVisible
static void UpdatePanel(void* gui);
static void (*oDeployUpdate)(void*);
static void hDeployUpdate(void* gui) {
    void* gc = *(void**)(g_base + RVA_pGameClient); const void* list = (uint8_t*)gui + OFF_GameGUI_m_deploySlots;
    uint8_t** it = At<uint8_t**>(list, 8); int n = At<int>(list, 16), blocked = 0, slots = 0, shown = 0; static std::vector<void*> hide, hidden; hide.clear();   // hidden: by us, until now
    for (int i = 0; g_pvpMode && gc && it && i < n; i++) {
        if (!it[i] || !At<bool>(it[i], OFF_GameGUI_sDeploySlot_isMapSlot)) continue;
        unsigned id = At<unsigned>(it[i], OFF_GameGUI_sDeploySlot_map); void* e = id < MAXID ? (&At<void*>(gc, OFF_GameCommon_m_entityPool))[id] : nullptr;
        if (!e || ((void* (*)(const void*))(*(void***)e)[1])(e) != *(void**)(g_base + RVA_DeploySlotClientType)) continue;
        memcpy(it[i] + OFF_GameGUI_sDeploySlot_map + 4, &At<float>(e, OFF_Entity_Common_m_origin), 12);   // the screen's own copy, from when it opened
        slots++; int& owner = At<int>(e, OFF_DeploySlot_Client_m_ownerMask); void* ui = At<void*>(it[i], OFF_GameGUI_sDeploySlot_pUI);
        if (At<bool>(e, OFF_Entity_Client_m_bHiddenInFOW)) {
            if (At<void*>(e, OFF_DeploySlot_Client_m_pTrooper) || At<void*>(it[i], OFF_GameGUI_sDeploySlot_pDeployedLink)) ((void (*)(void*))(g_base + RVA_Undeploy))(it[i]);
            owner = 0; blocked++; if (ui) hide.push_back(ui);
        } else {
            // The game never shows a slot again by itself, and the state that frees it also sets its owner: only our own list tells.
            if (!owner && !At<void*>(e, OFF_DeploySlot_Client_m_pTrooper)) owner = 0xf;
            if (ui && std::find(hidden.begin(), hidden.end(), ui) != hidden.end()) { SetVisible(ui, true); shown++; }
        }
    }
    static int last = 0; if (blocked != last) Log("deploy screen on this PC: %d of the slots belong to other players", last = blocked);
    if (shown) Log("deploy screen on this PC: %d slots can be used again and are shown", shown);
    g_allBlocked = slots && blocked == slots; hidden = hide;
    UpdatePanel(gui);
    oDeployUpdate(gui);
    for (void* ui : hide) if (!At<bool>(ui, OFF_GUI_Item_m_hidden)) SetVisible(ui, false);   // after the game placed and showed it
}

// --- Start positions. A troop's first state on an opponent's PC carries a corner of the map instead of its position
// (WriteHiddenState, first = true), and so does the event that announces a deployed troop (hDeployHuman).
static float MapHalf(bool x) { const void* m = At<void*>(Server(), OFF_GameCommon_m_pMap); return m ? At<int>(m, x ? OFF_Map_m_widthMeters : OFF_Map_m_heightMeters) * .5f : 0; }
struct Bits { alignas(8) uint8_t bp[0x20] = {}; uint8_t buf[64] = {}; Bits() { At<uint8_t*>(bp, 0) = buf; At<int>(bp, 8) = sizeof buf; }
              int count() const { return At<int>(bp, 0xc) * 8 + At<int>(bp, 0x10); } };
static void PutFloat(Bits& b, float v, float h) { ((void (*)(void*, float, float, float, float))(g_base + RVA_WriteFloatCompressed))(b.bp, v, -h, h, 0.006f); }
// The blob a client deploys a troop with ends with x and z (range half the map + 2 m, as in GameCommon::
// WriteCompressedMapCoords) and a rotation. Rewrites them; `end` is the bit where the game stopped reading it.
static bool MoveDeployPosition(uint8_t* d, int start, int end, const float* origin, float toX, float toZ, const float* turn) {
    float hx = MapHalf(true) + 2, hz = MapHalf(false) + 2; Bits fake, x;
    PutFloat(x, 0, hx); PutFloat(fake, toX, hx); PutFloat(fake, toZ, hz); int coords = fake.count();
    ((void (*)(void*, const float*))(g_base + RVA_WriteUnitQuat))(fake.bp, turn);
    int n = fake.count(), at = end - n; if (at < start * 8) return false;
    float got[2];                                                       // is this really the position?
    for (int k = 0; k < 2; k++) {
        int bit = at + (k ? x.count() : 0), len = k ? coords - x.count() : x.count(); Bits r;
        for (int i = 0; i < len; i++) if (d[(bit + i) / 8] >> ((bit + i) % 8) & 1) r.buf[i / 8] |= 1 << (i % 8);
        float h = k ? hz : hx; got[k] = ((float (*)(void*, float, float, float))(g_base + RVA_ReadFloatCompressed))(r.bp, -h, h, 0.006f);
    }
    if (fabsf(got[0] - origin[0]) > .1f || fabsf(got[1] - origin[2]) > .1f) return false;
    for (int i = 0; i < n; i++) { uint8_t m = 1 << ((at + i) % 8); uint8_t& b = d[(at + i) / 8]; b = (fake.buf[i / 8] >> (i % 8) & 1) ? b | m : b & ~m; }
    return true;
}
static bool HideDeployPosition(uint8_t* d, int start, int end, const float* origin) {
    static const float straight[4] = {0, 0, 0, 1}; return MoveDeployPosition(d, start, end, origin, -MapHalf(true) - 2, -MapHalf(false) - 2, straight);
}
// What each of the host's troops was deployed with, for the bot's copy of the team: from the trooper's name up to the position.
struct DeployedTroop { const char* tmpl; std::vector<uint8_t> data; int endBit; float origin[3]; };
static std::vector<DeployedTroop> g_deployed;                         // server thread only
struct NetMaskOverride { volatile DWORD thread, mask; };              // read by the patch; thread 0 = off
static NetMaskOverride g_netMask;                                     // see BuildNetMaskPatch
static void (*oDeployHuman)(void*, const void*);
static void hDeployHuman(void* h, const void* bp) {                    // Human_Server::Deploy; its only network command is that event
    static DWORD last = 0; DWORD now = GetTickCount();                  // all troops of a player are deployed at once
    if (g_solo && (g_soloSlots.empty() || now - last > 2000)) g_soloSlots = CollectSlots();
    last = now;
    void* gs = Server(); int owner = Owner(h);
    if (Id(h) < MAXID) for (auto& s : g_everSeen) s[Id(h) / 8] &= ~(1 << (Id(h) % 8));   // ids are used again on the next map
    if (!gs || !PlansPrivate(gs) || !OnePlayer(owner) || g_netMask.thread) return oDeployHuman(h, bp);
    int start = At<int>(bp, OFF_BitPacker_m_cursor), size = At<int>(bp, OFF_BitPacker_m_dataSize); const uint8_t* d = At<const uint8_t*>(bp, OFF_BitPacker_m_pData);
    std::vector<uint8_t> copy; if (d && start >= 0 && size > start && size <= 512) copy.assign(d, d + size);
    if (copy.empty()) return oDeployHuman(h, bp);
    // The data come from the slot and hold the position the player's PC knew. On a slot the host has moved the server's counts,
    // and the event for the troop's own side is written again with it.
    const uint8_t* from = nullptr; EachDeploySlot([&](void* e) { if ((const uint8_t*)e + OFF_DeploySlot_Server_m_deployed == d && g_zones.moved.count(Id(e))) from = (const uint8_t*)e; });
    g_netMask.mask = from ? 0 : Side(owner); g_netMask.thread = GetCurrentThreadId();   // the real event goes to its own side only
    oDeployHuman(h, bp);
    g_netMask.thread = 0;
    int end = At<int>(bp, OFF_BitPacker_m_cursor) * 8 + At<int>(bp, OFF_BitPacker_m_bitCursor);
    if (from) {
        const float *o = &At<float>(h, OFF_Entity_Common_m_origin), *to = &At<float>(from, OFF_Entity_Common_m_origin), *r = &At<float>(h, OFF_Entity_Common_m_left);
        const bool ok = end <= size * 8 && MoveDeployPosition(copy.data(), start, end, o, to[0], to[2], &At<float>(h, OFF_Entity_Common_m_quatRotation));
        Log("start position: troop %u (%.1f, %.1f) starts on its moved slot (%.1f, %.1f)%s", Id(h), o[0], o[2], to[0], to[2], ok ? "" : ", WARNING: not found in its announcement");
        float at[3] = {to[0], o[1], to[2]}; alignas(16) float m[12] = {}; for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) m[i * 3 + j] = r[j * 3 + i];
        ((void (*)(void*, const float*, const float*, float))(g_base + RVA_SetTransform))(h, at, m, At<float>(h, OFF_Entity_Common_m_scale));
        if (int own = ConnectedPlayers(gs) & Side(owner)) if (void* out = ((void* (*)(const void*, int, int))(g_base + RVA_AddReliableEvent))(h, 10, own)) ((void (*)(void*, const void*, int))(g_base + RVA_WriteBytes))(out, copy.data() + start, size - start);
    }
    if (owner == 1 && !g_npcMode && end <= size * 8 && BotWanted(gs)) {
        const float* o = &At<float>(h, OFF_Entity_Common_m_origin);
        g_deployed.push_back({At<const char*>(At<void*>(h, OFF_Entity_Common_m_pTemplate), OFF_Entity_Template_nameHash), {copy.begin() + start, copy.end()}, end - start * 8, {o[0], o[1], o[2]}});
    }
    static std::atomic<bool> good;
    if (end <= size * 8 && HideDeployPosition(copy.data(), start, end, &At<float>(h, OFF_Entity_Common_m_origin))) Once(good, "start position: removed from the announcement of a deployed troop to the other players");
    else Log("WARNING start position: not found in the announcement of troop %u, sent as it is", Id(h));
    int others = ConnectedPlayers(gs) & ~Side(owner); if (!others) return;
    void* out = ((void* (*)(const void*, int, int))(g_base + RVA_AddReliableEvent))(h, 10, others);   // EV_HUMAN_DEPLOYED
    if (out) ((void (*)(void*, const void*, int))(g_base + RVA_WriteBytes))(out, copy.data() + start, size - start);
}
// The bot's team in the modes without the map's enemies as a side: a copy of the host's troops on the slots of the second start area. Created the way
// GameServer::Net_OnDeployFinishedCommand creates a player's troops, right after the host's own. Returns how many.
static int DeployBotTeam(void* gs) {
    auto troops = std::move(g_deployed); g_deployed.clear();
    if (troops.empty() || g_npcMode || !BotWanted(gs)) return 0;
    if (!Zones(gs)) { Log("bot: no team, the map has no second start area"); return 0; }
    std::vector<ZoneSlot> slots; for (auto& z : g_zones.slots) if (SlotSide(z) == 1) slots.push_back(z);
    std::stable_sort(slots.begin(), slots.end(), [](const ZoneSlot& a, const ZoneSlot& b) { return a.open > b.open; });
    int made = 0;
    for (size_t i = 0; i < troops.size() && i < slots.size(); i++) {
        auto& t = troops[i]; const void* slot = EntityById(slots[i].id); if (!IsDeploySlot(slot)) slot = nullptr;
        size_t name = 0; while (name < t.data.size() && t.data[name]) name++;
        if (name >= 48 || name >= t.data.size()) { Log("WARNING bot: troop %d not copied, unknown data", (int)i + 1); continue; }
        char own[16]; int len = snprintf(own, sizeof own, "Bot %d", (int)i + 1);   // another name: these are not the host's soldiers
        std::vector<uint8_t> d(own, own + len); d.insert(d.end(), t.data.begin() + name, t.data.end());
        int end = t.endBit + (len - (int)name) * 8; static const float straight[4] = {0, 0, 0, 1};
        if (!MoveDeployPosition(d.data(), 0, end, t.origin, slots[i].x, slots[i].z, slot ? &At<float>(slot, OFF_Entity_Common_m_quatRotation) : straight)) { Log("WARNING bot: troop %d not copied, no position in its data", (int)i + 1); continue; }
        void* h = ((void* (*)(void*, const char*, const void*))(g_base + RVA_CreateRuntimeEntity))(gs, t.tmpl, nullptr);
        if (!IsHuman(h)) { Log("WARNING bot: troop %d cannot be created", (int)i + 1); continue; }
        At<int>(h, OFF_Human_Server_m_ownerMask) = 2; ((void (*)(void*))(*(void***)h)[0x38 / 8])(h);   // Init
        alignas(8) uint8_t bp[0x20] = {}; At<const uint8_t*>(bp, OFF_BitPacker_m_pData) = d.data(); At<int>(bp, OFF_BitPacker_m_dataSize) = (int)d.size();
        ((void (*)(void*, const void*))(g_base + RVA_DeployHuman))(h, bp);   // through the hook above, like any opponent's troop
        ((void (*)(void*))(*(void***)h)[0x60 / 8])(h);                       // PostInit
        const float *o = &At<float>(h, OFF_Entity_Common_m_origin), *f = &At<float>(h, OFF_Entity_Common_m_forward), *g = slot ? &At<float>(slot, OFF_Entity_Common_m_forward) : f;
        Log("bot: troop %u placed at (%.1f, %.1f), slot at (%.1f, %.1f)%s", Id(h), o[0], o[2], slots[i].x, slots[i].z, f[0] * g[0] + f[2] * g[2] < .9f ? ", WARNING it faces elsewhere" : "");
        made++;
    }
    return made;
}
static int WriteFirstHiddenState(void* h, uint8_t* out) {
    float* o = &At<float>(h, OFF_Entity_Common_m_origin); float x = o[0], z = o[2];
    o[0] = -MapHalf(true); o[2] = -MapHalf(false); int n = WriteHiddenState(h, out); o[0] = x; o[2] = z;
    return n;
}
static const uint8_t* CommandData(const uint8_t* cmd, int* len) {           // sNetworkCommand::stream, as written so far
    const uint8_t* s = cmd + OFF_sNetworkCommand_stream;
    *len = At<int>(s, OFF_BitPacker_m_cursor) + (At<int>(s, OFF_BitPacker_m_bitCursor) != 0);
    return At<const uint8_t*>(s, OFF_BitPacker_m_pData);
}
// An entity event starts with the entity id (MAX_ENTITIES_BITS) and the event (EV_BITS), packed from the lowest
// bit of the first byte; the event's own data starts at the next whole byte.
static bool EventHeader(const uint8_t* d, int len, unsigned* id, int* ev) {
    int eb = *(const int*)(g_base + RVA_MaxEntitiesBits), vb = *(const int*)(g_base + RVA_EvBits);
    if (!d || len < 3 || eb < 1 || vb < 1 || eb + vb > 24) return false;
    uint32_t v = d[0] | d[1] << 8 | d[2] << 16;
    *id = v & ((1u << eb) - 1); *ev = (int)(v >> eb) & ((1 << vb) - 1);
    return true;
}
// Empty paths this DLL queued itself to clear opposing paths (ClearOpposingPaths): let through, never withheld.
// 'pending' = clients whose queue may still hold it; an entry goes once no queue has it.
struct Resync { const uint8_t* cmd; unsigned id; int pending; };
static std::vector<Resync> g_resync;
static int ResyncIndex(const uint8_t* cmd, int bit) {
    for (size_t k = 0; k < g_resync.size(); k++) {
        if (g_resync[k].cmd != cmd || !(g_resync[k].pending & bit)) continue;
        int len; const uint8_t* d = CommandData(cmd, &len); unsigned id; int ev;   // same content, not a reused item
        if (At<int>(cmd, OFF_sNetworkCommand_type) == SCMD_ENTITY_EVENT && len == 4 && EventHeader(d, len, &id, &ev) &&
            id == g_resync[k].id && ev == EV_HUMAN_SET_WAYPOINTS && d[3] == 0) return (int)k;
    }
    return -1;
}
// 0 = client c gets this command; otherwise the reason it does not (also the log line's index).
static int Withheld(void* gs, int c, const uint8_t* cmd) {
    const int me = 1 << c; int len; const uint8_t* d = CommandData(cmd, &len);
    int type = At<int>(cmd, OFF_sNetworkCommand_type);
    if (type == SCMD_EXECUTE_GOCODE) return d && len >= 1 && !(d[0] & Side(me)) ? 3 : 0;   // [sender's mask][go code]
    if (type == SCMD_DRAW_STUFF) return d && len >= 1 && (d[0] > 3 || !(Side(me) >> d[0] & 1)) ? 4 : 0;   // [sender's index][drawing]
    unsigned id; int ev;
    if (type != SCMD_ENTITY_EVENT || !EventHeader(d, len, &id, &ev) || id >= MAXID) return 0;
    const void* e = (&At<void*>(gs, OFF_GameCommon_m_entityPool))[id];
    if (IsHuman(e)) return (ev == EV_HUMAN_SET_WAYPOINTS || ev == EV_HUMAN_PATH_MODIFY) && FoesTroop(e, me) ? 1 : 0;
    if (IsActionWP(e)) return FoesTroop(WaypointOwner(gs, e), me) ? 2 : 0;    // the client does not have it anyway
    return 0;
}
// Drops one client's reference, exactly as GameCommon::Net_SerializeAndClearCommands does for a finished command.
static void ReleaseCommand(void* gs, uint8_t* cmd) {
    if (--At<int>(cmd, OFF_sNetworkCommand_refcnt)) return;
    uint8_t*& custom = At<uint8_t*>(cmd, OFF_sNetworkCommand_pCustomData);
    if (custom) ((void (*)(void*))(g_base + RVA_DeleteArray))(custom);   // the game's operator delete[]
    custom = nullptr;
    void** item = (void**)(cmd - OFF_CommandPoolItem_userItem);          // pool item: next-free pointer, then the command
    void*& first = At<void*>(gs, OFF_GameCommon_m_commandPool + OFF_CommandPool_m_pFirstFree);
    *item = first; first = item;
}
static void FilterCommands(void* gs, int c, void* list) {
    static std::atomic<bool> once[5];
    static const char* why[5] = {"", "plans: an opposing troop's path is withheld from a player", "plans: an event of an opposing action waypoint is withheld from a player",
                                 "plans: an opponent's go-code is withheld from a player", "plans: an opponent's map drawing is withheld from a player"};
    uint8_t** a = At<uint8_t**>(list, 8); int n = At<int>(list, 16), m = 0; uint64_t found = 0;
    for (int i = 0; i < n; i++) {
        uint8_t* cmd = a[i]; int k = cmd ? ResyncIndex(cmd, 1 << c) : -1, r = 0;
        if (k >= 0 && k < 64) found |= 1ull << k;
        else if (cmd && (r = Withheld(gs, c, cmd))) { ReleaseCommand(gs, cmd); Once(once[r], why[r]); continue; }
        a[m++] = cmd;                                                    // the order of the rest is kept
    }
    At<int>(list, 16) = m;
    for (size_t k = 0; k < g_resync.size() && k < 64; k++) if (!(found >> k & 1)) g_resync[k].pending &= ~(1 << c);
    for (size_t k = g_resync.size(); k-- > 0;) if (!g_resync[k].pending) g_resync.erase(g_resync.begin() + k);
}
// Called for each client with its outgoing command queue, from GameServer::Net_SendClientUpdate (server thread).
static void (*oSerializeCommands)(void*, void*, unsigned, void*);
static void hSerializeCommands(void* gc, void* out, unsigned seq, void* list) {
    void* gs = Server();                                   // the queue must be one of the server's 4 client slots
    intptr_t d = gs && gc == gs ? (uint8_t*)list - ((uint8_t*)gs + OFF_GameServer_m_clients + OFF_sClient_outgoingCommands) : -1;
    if (d >= 0 && d % SIZE_sClient == 0 && d / SIZE_sClient < 4 && PlansPrivate(gs)) {
        unsigned c = At<unsigned>((uint8_t*)gs + OFF_GameServer_m_clients + d, OFF_sClient_index);
        if (c < 4) FilterCommands(gs, (int)c, list);
    }
    oSerializeCommands(gc, out, seq, list);
}
// Paths drawn or restored before the plans became private (during deploy, or before the solo test split the troops)
// are already on every screen. Each other player gets an empty path for each such troop: the same event the game
// sends when a path ends. The server keeps the real path, so the troop still follows it.
static void ClearOpposingPaths(void* gs) {
    g_resync.clear();
    int connected = 0, cleared = 0, eb = *(const int*)(g_base + RVA_MaxEntitiesBits);
    for (int i = 0; i < 4; i++) {
        uint8_t* cl = (uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient;
        if (At<int>(cl, OFF_sClient_state) != 0 && At<unsigned>(cl, OFF_sClient_index) < 4) connected |= 1 << At<unsigned>(cl, OFF_sClient_index);
    }
    auto add = (uint8_t* (*)(void*, bool, int, int, uint8_t*, int))(*(void***)gs)[0x18 / 8];  // GameServer::Net_AddNetworkCommand
    EachTroop(gs, [&](void* h) {
        int to = connected & ~Side(Owner(h));
        if (!OnePlayer(Owner(h)) || !to || eb < 1 || eb > 18 || Id(h) >= (1u << eb) || g_resync.size() >= 64) return;
        uint8_t* bp = add(gs, true, SCMD_ENTITY_EVENT, to, nullptr, 0);   // reliable, like the game's own path event
        uint8_t* d = At<uint8_t*>(bp, OFF_BitPacker_m_pData);
        if (!d || At<int>(bp, OFF_BitPacker_m_dataSize) < 4 || At<int>(bp, OFF_BitPacker_m_cursor) != 0) return;
        uint32_t v = Id(h) | (uint32_t)EV_HUMAN_SET_WAYPOINTS << eb;
        d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); d[2] = (uint8_t)(v >> 16); d[3] = 0; // header, then VarUInt 0: no points
        At<int>(bp, OFF_BitPacker_m_cursor) = 4; At<int>(bp, OFF_BitPacker_m_bitCursor) = 0; At<uint64_t>(bp, OFF_BitPacker_m_accumulator) = 0;
        g_resync.push_back({bp - OFF_sNetworkCommand_stream, Id(h), to});
        cleared++;
    });
    Log("plans: %d opposing paths cleared on the other players' screens (clients=%d)", cleared, connected);
}

// A troop this client has never seen gets a made-up position; one it loses sight of is frozen where it stood.
static int WriteFirstOrLast(void*, int c, void* h, uint8_t* out) {
    if (g_everSeen[c][Id(h) / 8] >> (Id(h) % 8) & 1) return WriteHiddenState(h, out);
    static std::atomic<bool> d; Once(d, "start position: a troop never seen by a player is sent without its position");
    return WriteFirstHiddenState(h, out);
}
// A charge somebody puts on a door shows its blast range to every player, and is drawn through the fog. An opponent gets
// it without the range (made from the equipment's name, sent as "none" here), and hidden unless a troop of theirs could
// see that spot. The blast itself is an event with its own data and is shown as before.
static bool IsCharge(const void* e); static bool BotSight(BotPoint a, BotPoint b);
static bool ForeignCharge(const void* e, int mask) { const void* o = IsCharge(e) ? At<void*>(e, OFF_ExplosiveCharge_Server_m_pOwner) : nullptr; return g_pvp && IsHuman(o) && FoesTroop(o, mask); }
static int WriteForeignCharge(void* gs, void* e, int mask, uint8_t* out) {
    const float *o = &At<float>(e, OFF_Entity_Common_m_origin), *f = &At<float>(e, OFF_Entity_Common_m_forward); BotPoint p{o[0] + f[0] * .35f, o[2] + f[2] * .35f}; bool seen = false;
    EachTroop(gs, [&](void* h) { if (seen || !OnePlayer(Owner(h)) || !(Side(mask) & Owner(h)) || Health(h) <= 0) return; const float* q = &At<float>(h, OFF_Entity_Common_m_origin); BotPoint a{q[0], q[2]}; seen = BotDist(a, p) < 25 && BotSight(a, p); });
    const void*& eq = At<const void*>(e, OFF_ExplosiveCharge_Server_m_pEquipment); const void* was = eq; eq = nullptr;
    alignas(8) uint8_t bp[0x20] = {}; At<uint8_t*>(bp, 0) = out; At<int>(bp, 8) = 0xff;
    t_forceHidden = seen ? nullptr : e; ((void (*)(const void*, void*))(*(void***)e)[0x28 / 8])(e, bp); t_forceHidden = nullptr;
    eq = was; return At<int>(bp, 0xc) + (At<int>(bp, 0x10) != 0);
}
static bool BuildMasked(void* gs, int c, const void* cur, Shadow& s, const Shadow* prev) {
    static uint8_t seen[MAXID]; memset(seen, 0, sizeof seen);
    const int mask = 1 << c, side = Side(mask); void** pool = &At<void*>(gs, OFF_GameCommon_m_entityPool);
    const bool plans = PlansPrivate(gs), fog = g_pvp || DeployFog(gs), zones = plans && (NpcRoles(gs) || g_zonesOn);
    EachTroop(gs, [&](void* h) {
        if (!OnePlayer(Owner(h)) || !(side & Owner(h)) || Health(h) <= 0) return;   // a team sees what any of its troops sees
        const void* list = (const uint8_t*)h + OFF_Human_Server_m_entitiesInView;
        const unsigned* ids = At<const unsigned*>(list, 8); int n = At<int>(list, 16);
        for (int i = 0; i < n; i++) if (ids[i] < MAXID) seen[ids[i]] = 1;
    });
    if (g_npcOwner && mask != g_npcOwner) EachSniperView([&](unsigned id) { seen[id] = 1; });
    auto hiddenHere = [&](const void* h) {
        return fog && IsHuman(h) && FoesTroop(h, mask) && Id(h) < MAXID && !seen[Id(h)];
    };
    // An opponent's marker is never this player's business, even with the troop in view; it is the opponent's Fire button.
    auto foreignMarker = [&](const void* h) { return g_pvp && IsHuman(h) && FoesTroop(h, mask) && !hiddenHere(h) && HasMarker(h); };
    auto leaksMarker = [&](const void* h) { return foreignMarker(h) || (IsHuman(h) && Type(h) == 0 && OnePlayer(Owner(h)) && (side & Owner(h)) && MarkerPointsAtHidden(h, hiddenHere)); };
    // Another player's action waypoint is left out: the client deletes it, and never learns of new ones.
    auto foreignPlan = [&](const void* e) { return plans && IsActionWP(e) && FoesTroop(WaypointOwner(gs, e), mask); };
    void* list = (uint8_t*)cur + OFF_Snapshot_entities; int n = At<int>(list, 16);
    bool any = false;
    for (int i = 0; i < n && !any; i++) {
        unsigned id = *(unsigned*)Entry(list, i); void* h = id < MAXID ? pool[id] : nullptr;
        any = h && ((zones && IsDeploySlot(h) && SlotBlocked(gs, h, c)) || hiddenHere(h) || leaksMarker(h) || foreignPlan(h) || ForeignCharge(h, mask));
    }
    if (!any) return false;
    s.buf.resize((size_t)n * SIZE_Snapshot_sEntityState); int m = 0;
    void* plist = prev ? (void*)(prev->snap + OFF_Snapshot_entities) : nullptr; int pn = plist ? At<int>(plist, 16) : 0;
    for (int i = 0; i < n; i++) {
        const uint8_t* src = Entry(list, i);
        unsigned id = *(const unsigned*)src; void* h = id < MAXID ? pool[id] : nullptr;
        if (h && foreignPlan(h)) {
            static std::atomic<bool> d; Once(d, "plans: an opposing action waypoint is left out of a player's snapshot");
            continue;
        }
        uint8_t* e = s.buf.data() + (size_t)m++ * SIZE_Snapshot_sEntityState;
        memcpy(e, src, SIZE_Snapshot_sEntityState);
        if (h && zones && IsDeploySlot(h) && SlotBlocked(gs, h, c)) {
            At<uint16_t>(e, OFF_Snapshot_sEntityState_dataSize) = (uint16_t)WriteBlockedSlot(h, e + OFF_Snapshot_sEntityState_data);
            static std::atomic<bool> d; Once(d, "start areas: another player's deploy slots are blocked for a player");
            continue;
        }
        if (h && ForeignCharge(h, mask)) {
            if (!(At<uint16_t>(e, OFF_Snapshot_sEntityState_flags) & 3)) At<uint16_t>(e, OFF_Snapshot_sEntityState_dataSize) = (uint16_t)WriteForeignCharge(gs, h, mask, e + OFF_Snapshot_sEntityState_data);
            static std::atomic<bool> d; Once(d, "fog: an opponent's charge is sent without its blast range"); continue;
        }
        if (h && leaksMarker(h) && !(At<uint16_t>(e, OFF_Snapshot_sEntityState_flags) & 3)) {   // state present
            At<uint16_t>(e, OFF_Snapshot_sEntityState_dataSize) = (uint16_t)WriteStateWithoutMarker(h, e + OFF_Snapshot_sEntityState_data);
            static std::atomic<bool> d, o;
            if (foreignMarker(h)) Once(o, "fog: a visible opposing troop's line-of-fire marker (Fire button) is removed");
            else Once(d, "fog: a troop's line-of-fire marker towards a hidden opponent is removed");
            continue;
        }
        if (!h || !hiddenHere(h)) {
            if (h && fog && IsHuman(h) && FoesTroop(h, mask)) g_everSeen[c][id / 8] |= 1 << (id % 8);
            continue;
        }
        { static std::atomic<bool> d; Once(d, "fog: an opposing troop is hidden from a player"); }
        At<uint16_t>(e, OFF_Snapshot_sEntityState_flags) = 8;        // our mark for "hidden from this client"
        bool kept = false;
        for (int k = 0; k < pn && !kept; k++) {                       // keep the state the client last saw
            uint8_t* p = Entry(plist, k);
            if (*(unsigned*)p != id || !(At<uint16_t>(p, OFF_Snapshot_sEntityState_flags) & 8)) continue;
            memcpy(e + OFF_Snapshot_sEntityState_dataSize, p + OFF_Snapshot_sEntityState_dataSize, SIZE_Snapshot_sEntityState - OFF_Snapshot_sEntityState_dataSize);
            kept = true;
        }
        if (!kept) At<uint16_t>(e, OFF_Snapshot_sEntityState_dataSize) = (uint16_t)WriteFirstOrLast(gs, c, h, e + OFF_Snapshot_sEntityState_data);
    }
    memcpy(s.snap, cur, SIZE_Snapshot);
    void* l = s.snap + OFF_Snapshot_entities;
    At<int>(l, 0) = n; At<uint8_t*>(l, 8) = s.buf.data(); At<int>(l, 16) = m; At<bool>(l, 20) = true; // user memory: never freed by the game
    return true;
}
static void ForgetSeen(int c) { memset(g_everSeen[c], 0, sizeof g_everSeen[c]); }
static void RefreshVis(void* gs);
static std::atomic<bool> g_tellMode{false}; static std::atomic<DWORD> g_clickedAt{0}; static void AnnounceMode(void* gs);
static void (*oSendClientUpdate)(void*, void*, const void*);
static void hSendClientUpdate(void* gs, void* client, const void* snap) {
    unsigned i = At<unsigned>(client, OFF_sClient_index);
    UpdateSides(gs); if (i == 0) Zones(gs);
    if (g_tellMode && GetTickCount() - g_clickedAt > 1200 && g_tellMode.exchange(false)) AnnounceMode(gs);   // one line for several clicks
    if (g_pvp) RefreshVis(gs);                                     // notes when troops vanish from each player (events)
    t_client = i < 4 ? (int)i : -1; oSendClientUpdate(gs, client, snap); t_client = -1;
}
static void (*oWriteDelta)(const void*, void*, void*);
static void hWriteDelta(const void* base, void* cur, void* packer) {
    void* gs = Server(); int c = t_client;
    if (c < 0 || !gs) return oWriteDelta(base, cur, packer);
    int bs = SlotOf(gs, base), cs = SlotOf(gs, cur);
    if (bs >= 0 && g_shadow[c][bs].used && g_shadow[c][bs].time == At<uint32_t>(base, 0)) base = g_shadow[c][bs].snap;
    if (cs >= 0) {
        Shadow& s = g_shadow[c][cs]; uint32_t t = At<uint32_t>(cur, 0);
        if (!(s.used && s.time == t)) {                               // same snapshot sent again: reuse what we sent
            int ls = g_lastSlot[c]; const Shadow* prev = ls >= 0 && ls != cs && g_shadow[c][ls].used ? &g_shadow[c][ls] : nullptr;
            s.used = PlansPrivate(gs) && BuildMasked(gs, c, cur, s, prev); s.time = t; g_lastSlot[c] = cs; // PlansPrivate includes g_pvp
        }
        if (s.used) cur = s.snap;
    }
    oWriteDelta(base, cur, packer);
}

// --- Per-player events: what a player hears and sees of opposing troops hidden from them.
// Entity events (Entity_Common::Net_AddUnreliableEvent) and noise rings (AI::EmitAudible -> server command 9,
// SCMD_SHOW_AUDIBLE_SOUND_RANGE) end up in GameServer::Net_AddNetworkCommand, which queues a command only for the
// clients in its eNetworkMask (bit = 1 << sClient::index); with no client left it writes into a 512-byte scratch packer.
// So an event can be kept from the players who cannot see its troop, with the rule BuildMasked uses for the snapshot:
// an opposing troop that none of the player's living troops has in m_entitiesInView.
// Withheld from those players: damage, sounds, empty magazine, shots, voice lines, reloads, progress wheels, footsteps,
// and the noise ring. A shot is still heard, as the game plays shots fired in the fog, but from the centre of a grid cell
// (shotsoundcell= in the ini, metres, default 8; 0 = silent) and with no tracer, muzzle flash or impacts. Right after a
// troop vanishes the client still draws it as a fading ghost (up to 3 s) and would draw the tracer from the ghost, so for
// GHOST_MS a shot is withheld entirely. State events (inventory, deploy, waypoints, STOP_SOUND) are left as they are.
constexpr DWORD GHOST_MS = 4000;
static int g_shotCell = 8;
static struct Vis {
    void* gs = nullptr; int time = 0; DWORD tick = 0;
    uint8_t seen[4][MAXID];      // seen[c][id]: a living troop of client c's side has entity id in view
    DWORD since[4][MAXID];       // tick at which troop id was first found hidden from client c, 0 while it is not
} g_vis;
static std::vector<void*> g_troops;
// Server thread only (event hooks and Net_SendClientUpdate). Recomputed once per game tick, or after 100 ms.
static void RefreshVis(void* gs) {
    int t = At<int>(gs, OFF_GameCommon_m_gameTime); DWORD now = GetTickCount();
    if (gs == g_vis.gs && t == g_vis.time && now - g_vis.tick < 100) return;
    if (gs != g_vis.gs || t < g_vis.time) memset(g_vis.since, 0, sizeof g_vis.since);   // another mission
    g_vis.gs = gs; g_vis.time = t; g_vis.tick = now;
    memset(g_vis.seen, 0, sizeof g_vis.seen); g_troops.clear();
    EachTroop(gs, [](void* h) {
        if (!OnePlayer(Owner(h)) || Id(h) >= MAXID) return;
        g_troops.push_back(h);
        if (Health(h) <= 0) return;
        const int side = Side(Owner(h));
        const void* list = (const uint8_t*)h + OFF_Human_Server_m_entitiesInView;
        const unsigned* ids = At<const unsigned*>(list, 8); int n = At<int>(list, 16);
        for (int c = 0; c < 4; c++) if (side >> c & 1) for (int i = 0; i < n; i++) if (ids[i] < MAXID) g_vis.seen[c][ids[i]] = 1;
    });
    if (g_npcOwner) EachSniperView([](unsigned id) { for (int c = 0; c < 4; c++) if (1 << c != g_npcOwner) g_vis.seen[c][id] = 1; });
    for (void* h : g_troops) for (int c = 0; c < 4; c++) {
        DWORD& s = g_vis.since[c][Id(h)];
        if ((Side(Owner(h)) >> c & 1) || g_vis.seen[c][Id(h)]) s = 0; else if (!s) s = now | 1;
    }
}
static bool OnServer(void* gs) { return gs && *(void**)(g_base + RVA_pGameCommon) == gs; } // the game's code is running as server
static int Connected(void* gs) {                                    // the clients Net_AddNetworkCommand would queue for
    int m = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t* cl = (const uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient;
        unsigned k = At<unsigned>(cl, OFF_sClient_index);
        if (At<int>(cl, OFF_sClient_state) != 0 && k < 4) m |= 1 << k;
    }
    return m;
}
// Connected clients from which troop h is hidden right now (0 for anything that is not a player's troop).
static int HiddenFrom(void* gs, const void* h) {
    if (!IsHuman(h) || Type(h) != 0 || !OnePlayer(Owner(h)) || Id(h) >= MAXID) return 0;
    RefreshVis(gs);
    int m = 0;
    for (int c = 0; c < 4; c++) if (!(Side(Owner(h)) >> c & 1) && !g_vis.seen[c][Id(h)]) m |= 1 << c;
    return m & Connected(gs);
}
static const char* WithheldEvent(int ev) {        // Entity_Common::eEntityEvent values kept from players who cannot see the troop
    switch (ev) {
    case 0: return "TAKE_DAMAGE"; case 1: return "PLAY_SOUND"; case 5: return "OUT_OF_BULLETS"; case 6: return "FIREARM_SHOT";
    case 7: return "PLAY_VOICELINE"; case 8: return "FIREARM_RELOAD"; case 9: return "PROGRESS_WHEEL"; case 12: return "FOOTSTEP_SOUND";
    }
    return nullptr;
}
static std::atomic<uint32_t> g_evLogged;
static void* (*oAddUnreliableEvent)(const void*, int, int);
static void* hAddUnreliableEvent(const void* e, int ev, int mask) {
    void* gs = Server(); const char* name = WithheldEvent(ev);
    if (!g_pvp || !name || !OnServer(gs)) return oAddUnreliableEvent(e, ev, mask);
    int hidden = HiddenFrom(gs, e) & mask;
    if (hidden) {
        static std::atomic<bool> d; Once(d, "events: an event of a hidden opponent is withheld from a player");
        if (!(g_evLogged.fetch_or(1u << ev) & 1u << ev)) Log("events: %s of troop %u withheld from clients %#x", name, Id(e), hidden);
    }
    return oAddUnreliableEvent(e, ev, mask & ~hidden);
}
// The event body Firearm::SendNetShootEvent and Firearm::Fire write, for one bullet that changes nothing on screen:
// explicit position (what the server sends for a shooter hidden in the game's own fog), weapon, one bullet that "hits"
// where it starts, unit vector (sign + 2 x 16 bits), hit info 1 (the client skips the impact effect for 1).
// With the shooter hidden on the client, OnFirearmShotEvent then draws no tracer and no flash and plays the weapon's
// sound at that position.
static void WriteHeardShot(void* bp, const float* p, uint32_t weapon) {
    auto w = [bp](uint32_t v, int n) { ((void (*)(void*, int, int))(g_base + RVA_WriteBits))(bp, (int)v, n); };
    auto f = [](float x) { uint32_t u; memcpy(&u, &x, 4); return u; };
    w(1, 1); w(f(p[0]), 32); w(f(p[1]), 32); w(f(p[2]), 32);
    w(weapon, 32); w(1, 8);
    w(f(p[0]), 32); w(f(p[1]), 32); w(f(p[2]), 32);
    w(0, 1); w(0, 16); w(0, 16);
    w(1, 2); w(1, 8);
}
static void* (*oSendNetShoot)(const void*, const float*, int);
static void* hSendNetShoot(const void* fa, const float* pos, int count) {
    void* r = oSendNetShoot(fa, pos, count);          // its event already left out the players who cannot see the shooter
    void* gs = Server();
    if (!g_pvp || !r || !OnServer(gs)) return r;
    unsigned oid = At<unsigned>(fa, OFF_Equipment_m_ownerId);
    const void* h = oid < MAXID ? (&At<void*>(gs, OFF_GameCommon_m_entityPool))[oid] : nullptr;
    BotHear(h, pos);
    int hidden = HiddenFrom(gs, h);
    if (!hidden) return r;
    DWORD now = GetTickCount(); int ghost = 0;
    for (int c = 0; c < 4; c++) { DWORD s = g_vis.since[c][Id(h)]; if (hidden >> c & 1 && (!s || now - s < GHOST_MS)) ghost |= 1 << c; }
    if (ghost) { static std::atomic<bool> d; Once(d, "events: a shot fired just after its troop vanished is withheld entirely (fading ghost)"); }
    int heard = g_shotCell > 0 ? hidden & ~ghost : 0;
    if (!heard) return r;
    const float cell = (float)g_shotCell;
    const float p[3] = {(floorf(pos[0] / cell) + 0.5f) * cell, pos[1], (floorf(pos[2] / cell) + 0.5f) * cell};
    const void* tpl = At<void*>(fa, OFF_Equipment_m_pTemplate);
    uint32_t weapon = tpl ? At<uint32_t>(tpl, OFF_Equipment_Template_name + OFF_HashedString_m_hash) : 0;
    WriteHeardShot(oAddUnreliableEvent(h, 6, heard), p, weapon);   // the trampoline: this one is meant for them
    static std::atomic<bool> d;
    if (!d.exchange(true)) {
        Log("first time: events: a hidden opponent's shot reaches a player as sound only, at an approximate position");
        Log("events: shot of troop %u heard by clients %#x at (%.1f, %.1f) instead of (%.1f, %.1f)", Id(h), heard, p[0], p[2], pos[0], pos[2]);
    }
    return r;
}
// The AI hears the noise as before. The ring the clients draw at the exact spot goes only to players who can see the
// emitter, written as EmitAudible writes it (map coordinates, then the radius over +-map diagonal, step 0.006).
static void (*oEmitAudible)(void*, float, bool);
static void hEmitAudible(void* ev, float radius, bool send) {
    void* gs = Server();
    if (!send || radius == 0.0f || !g_pvp || !OnServer(gs)) return oEmitAudible(ev, radius, send);
    int hidden = HiddenFrom(gs, At<void*>(ev, OFF_AI_sAwarenessEvent_emitter));
    if (!hidden) return oEmitAudible(ev, radius, send);
    oEmitAudible(ev, radius, false);
    static std::atomic<bool> d; Once(d, "events: the noise ring of a hidden opponent is withheld from a player");
    int mask = Connected(gs) & ~hidden;
    if (!mask) return;
    void* bp = ((void* (*)(void*, bool, int, int, void*, int))(*(void***)gs)[0x18 / 8])(gs, false, 9, mask, nullptr, 0);
    const void* gc = *(void**)(g_base + RVA_pGameCommon); const void* map = At<void*>(gc, OFF_GameCommon_m_pMap);
    float w = (float)At<int>(map, OFF_Map_m_widthMeters), hgt = (float)At<int>(map, OFF_Map_m_heightMeters), diag = sqrtf(w * w + hgt * hgt);
    ((void (*)(const void*, void*, const void*))(g_base + RVA_WriteMapCoords))(gc, bp, (const uint8_t*)ev + OFF_AI_sAwarenessEvent_location);
    ((void (*)(void*, float, float, float, float))(g_base + RVA_WriteFloatCompressed))(bp, radius, -diag, diag, 0.006f);
}

static void SetPvp(bool on) { g_pvp = on; g_clientPvp = on || (Server() && PlansPrivate(Server())); }   // host only
static int PlayerNumber(int mask) { return mask == 1 ? 1 : mask == 2 ? 2 : mask == 4 ? 3 : 4; }
static int g_loggedAlive = -1;                                     // last outcome written to the log, per match
// --- Version check over the game's own chat. Nothing is shown unless a player's mod is missing or differs.
// The server writes a chat line to every player, shown as if the host had typed it, so players without the mod see it
// too. Each PC with the mod (pvp=1) sends HELLO as a chat line right before it reports a map as loaded; the host's DLL
// takes that line out (HelloFromClient) and knows who has which version. A line holds 63 characters.
constexpr int SCMD_CHAT_MSG = 11, CCMD_MAP_LOAD_FINISHED = 1, CCMD_CHAT_MSG = 13;
#define HELLO "PvP mod v" DK2PVP_VERSION " is on"
static void WriteText(uint8_t* bp, const char* t) { ((void (*)(void*, const void*, int))(g_base + RVA_WriteBytes))(bp, t, (int)strlen(t) + 1); }
static uint8_t* NewCommand(void* game, int type) {                    // GameServer / GameClient::Net_AddNetworkCommand, reliable, to everyone
    return ((uint8_t* (*)(void*, bool, int, int, uint8_t*, int))(*(void***)game)[0x18 / 8])(game, true, type, 0xf, nullptr, 0);
}
static void Announce(void* gs, const char* f, ...) {
    char t[64]; va_list a; va_start(a, f); bool cut = vsnprintf(t, sizeof t, f, a) >= (int)sizeof t; va_end(a);
    for (int k = 62; cut && k >= 0 && (t[k] & 0x80);) { bool lead = (t[k] & 0x40) != 0; t[k--] = 0; if (lead) break; }   // no half UTF-8 character
    uint8_t* bp = NewCommand(gs, SCMD_CHAT_MSG); if (!bp) return;
    ((void (*)(void*, int, int))(g_base + RVA_WriteBits))(bp, 0, 8);   // written by player 0, the host
    WriteText(bp, t);
}
// Runs before GameClient::Net_AddNetworkCommand hands out the packer of a command, on the client's thread.
static bool SendHello(void* gc, bool, int cmd) {
    if (cmd == CCMD_MAP_LOAD_FINISHED) g_clientPvp = false;             // normal rules until the host says otherwise (OnServerCommand; on the host NewMap)
    if (cmd == CCMD_MAP_LOAD_FINISHED && g_pvpMode) if (uint8_t* bp = NewCommand(gc, CCMD_CHAT_MSG)) WriteText(bp, HELLO);
    return false;
}
// Every PC, before GameClient::Net_ProcessCommand handles a command of the server. The host's mode line in the chat also
// tells a joining player's mod whether the other players are opponents. A host without the mod never sends it, so there
// the joining player gets the game's own co-op, teammates' field of view included.
static void OnServerCommand(void*, int cmd, unsigned, const void* bp) {
    if (cmd != SCMD_CHAT_MSG || !g_pvpMode || !bp) return;
    alignas(8) uint8_t peek[0x20]; memcpy(peek, bp, sizeof peek);        // read as the game does: the author, then the text from the next whole byte
    int author = ((int (*)(const void*, int))(g_base + RVA_ReadBits))(peek, 8) & 0xff;
    int at = At<int>(peek, OFF_BitPacker_m_cursor) + (At<int>(peek, OFF_BitPacker_m_bitCursor) != 0); const char* d = At<const char*>(peek, OFF_BitPacker_m_pData); bool pvp;
    int team[PLAYERS], t[16];
    if (!d || at < 0 || !ModeFromChat(author, d + at, At<int>(peek, OFF_BitPacker_m_dataSize) - at, &pvp, team)) return;
    MakeSides(t, team); for (int m = 0; m < 16; m++) g_clientSide[m] = t[m];
    if (g_clientPvp.exchange(pvp) != pvp) Log("mode on this PC: %s", pvp ? "PvP" : "co-op, the other players are teammates");
}
static bool HelloFromClient(unsigned c, const void* bp) {             // true: the line was for us, do not show it
    const char* d = At<const char*>(bp, OFF_BitPacker_m_pData); int at = At<int>(bp, OFF_BitPacker_m_cursor), n = At<int>(bp, OFF_BitPacker_m_dataSize) - at;
    char t[64]; if (!d || at < 0 || n <= 0 || c > 3) return false;
    if (n > 63) n = 63;
    memcpy(t, d + at, n); t[n] = 0;
    char v[16]; int end = 0; if (sscanf(t, "PvP mod v%15[0-9.] is on%n", v, &end) != 1 || !end || t[end]) return false;
    strcpy(g_peerVersion[c], v); Log("version: player %u has v%s", c + 1, v); return true;
}
static void PlayerName(const uint8_t* cl, char (&name)[17]) {           // at most 16 bytes, "player N" when empty
    bool cut = snprintf(name, sizeof name, "%.127s", (const char*)cl + OFF_sClient_name) > 16;
    for (int k = 15; cut && k >= 0 && (name[k] & 0x80);) { bool lead = (name[k] & 0x40) != 0; name[k--] = 0; if (lead) break; }   // no half UTF-8 character
    if (!name[0]) snprintf(name, sizeof name, "player %u", At<unsigned>(cl, OFF_sClient_index) + 1);
}
static void NameOf(void* gs, int p, char (&name)[17]) {                // p = a client index
    snprintf(name, sizeof name, p && BotWanted(gs) ? "BOT" : p ? "player %d" : "host", p + 1);
    for (int i = 0; i < 4; i++) {
        const uint8_t* cl = (uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient;
        if (At<int>(cl, OFF_sClient_state) != 0 && At<unsigned>(cl, OFF_sClient_index) == (unsigned)p) PlayerName(cl, name);
    }
}
static void TerroristName(void* gs, char (&name)[17]) { NameOf(gs, Terrorist(gs), name); }
static void AnnounceMode(void* gs) {
    if (!ModeChoice(gs)) return;
    if (g_coop) { Announce(gs, MODE_LINE MODE_COOP " against the enemies of the map"); return; }
    if (TeamsOn(gs)) {                                                  // the first line is also read by the other PCs (OnServerCommand)
        const int players = Players(gs); int side[2]; char who[2][16]; { Choice lock; for (int t = 0; t < 2; t++) side[t] = TeamMask(g_team, players, t); }
        for (int t = 0; t < 2; t++) PlayersText(who[t], side[t]);
        Announce(gs, MODE_LINE MODE_TEAMS "%s vs %s", who[0], who[1]);
        for (int t = 0; t < 2; t++) {
            std::string names; for (int p = 0; p < PLAYERS; p++) if (side[t] >> p & 1) { char name[17]; NameOf(gs, p, name); names += names.empty() ? "" : ", "; names += name; }
            Announce(gs, "Team %c: %s", 'A' + t, names.c_str());
        }
        return;
    }
    if (!g_npcMode) { Announce(gs, g_tvt ? MODE_LINE MODE_TVT : MODE_LINE MODE_FFA); if (BotWanted(gs)) Announce(gs, "Your opponent is a bot with a copy of your team"); return; }
    char name[17]; TerroristName(gs, name); Announce(gs, MODE_LINE "Terrorists. %s commands the enemies", name);
    if (BotWanted(gs) && !Terrorist(gs)) Announce(gs, "The troops you place now belong to the bot, it attacks");
}
// Tells everyone when another player's mod is missing or differs from the host's.
static void CheckVersion(void* gs, int i) {
    const uint8_t* cl = (uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient; unsigned c = At<unsigned>(cl, OFF_sClient_index);
    if (At<int>(cl, OFF_sClient_state) == 0 || c < 1 || c > 3 || !strcmp(g_peerVersion[c], DK2PVP_VERSION)) return;
    char name[17]; PlayerName(cl, name);
    if (g_peerVersion[c][0]) Announce(gs, "WARNING: %s has PvP mod v%s, host has v" DK2PVP_VERSION, name, g_peerVersion[c]);
    else Announce(gs, "WARNING: %s has no PvP mod (or an old one)", name);
    Log("version: WARNING player %u has %s, host has v" DK2PVP_VERSION, c + 1, g_peerVersion[c][0] ? g_peerVersion[c] : "no mod or an old one");
}
static void CheckVersions(void* gs) { for (int i = 0; i < 4; i++) CheckVersion(gs, i); }

// --- NPC mode (npcmode=1): the one player who deploys nothing takes over every enemy of the map.
// An enemy becomes a troop of that player on the server: human type GOODGUY, one owner, controllable, and the brain of a
// player's troop instead of the AI's. From then on all the PvP rules above (threats, fog, plans, victory) hold for it.
// The template it was made from is shared and stays as it is; only the owner's PC needs more, see hClientNewState.
static void* NewPlayerBrain(void* h) {                                 // as Human_Server::Init does for a player's troop
    uint8_t* b = ((uint8_t* (*)(size_t))(g_base + RVA_OperatorNew))(SIZE_AI_BrainPlayer); if (!b) return nullptr;
    memset(b, 0, SIZE_AI_BrainPlayer);
    ((void* (*)(void*, void*))(g_base + RVA_BrainCtor))(b, h);
    ((void* (*)(void*))(g_base + RVA_FirearmTargetCtor))(b + OFF_AI_BrainPlayer_m_currentTarget);
    At<int>(b, 0x38) = At<int>(b, 0x3c) = -100000; At<int>(b, 0x40) = -10000;   // last yell, last threat event, last engagement: long ago
    At<int>(b, OFF_AI_Brain_m_eBrainType) = 2;
    At<const void*>(b, 0) = g_base + RVA_BrainPlayerVT;
    return b;
}
static bool TakeOver(void* h, int owner) {
    void* brain = NewPlayerBrain(h); if (!brain) return false;
    // The AI brain is left alone, not freed: activities or other brains may still point to it (400 bytes per enemy).
    At<void*>(h, OFF_Human_Server_m_pBrain) = brain;
    At<int>(h, OFF_Human_Server_m_humanType) = 0; At<int>(h, OFF_Human_Server_m_ownerMask) = owner;
    At<bool>(h, OFF_Human_Server_m_isControlable) = true; At<int>(h, OFF_Entity_Server_m_fogVisibility) = 0;   // as PostInit does for controllable troops
    // Its patrol path ends here; it stands still until its player gives it a path.
    uint8_t* w = (uint8_t*)h + OFF_Human_Server_m_waypoints;
    At<int>(w, OFF_Waypoints_m_vPoints + 16) = At<int>(w, OFF_Waypoints_m_vParams + 16) = 0;
    At<int>(w, OFF_Waypoints_m_iCurrentIndex) = At<int>(w, OFF_Waypoints_m_waitTime) = 0; At<bool>(w, OFF_Waypoints_m_bLoopable) = false;
    // Firearms remember the type of the human who carries them (friendly fire, near misses).
    void** eq = &At<void*>(h, OFF_Human_Server_m_inventory);
    for (unsigned i = 0; i < SIZE_Inventory_Server / 8; i++) {
        const void* t = eq[i] ? At<void*>(eq[i], OFF_Equipment_m_pTemplate) : nullptr;
        if (t && At<int>(t, OFF_Equipment_Template_type) == 0) At<int>(eq[i], OFF_Firearm_m_ownerHumanType) = 0;
    }
    // Some enemies start the map sitting on a chair or busy with an object, with nothing in their hands; the AI ends that
    // when it gets up (Activity_IdleRelaxed::CleanUp). Without it they slide around in that pose. Same two calls here.
    const void* held = At<void*>(h, OFF_Human_Server_m_pEquippedItem); unsigned busy = At<unsigned>(h, OFF_Human_Server_m_interactionEntityID);
    ((void (*)(void*))(g_base + RVA_InteractStop))(h);
    if (!held) ((void (*)(void*))(g_base + RVA_ReadyFirearm))(h);
    if (!held || busy) Log("npc mode: id=%u gets up (busy with %u), main weapon=%d, second weapon=%d", Id(h), busy, eq[1] != nullptr, eq[5] != nullptr);   // slots as in Human_Server::PostInit
    return true;
}
static int TakeOverEnemies(void* gs, int owner) {
    void** pool = &At<void*>(gs, OFF_GameCommon_m_entityPool); int n = 0;
    for (int i = 0; i < MAXID; i++) {
        void* h = pool[i];
        if (IsHuman(h) && Type(h) == 1 && Health(h) > 0 && !At<bool>(h, OFF_Human_Server_m_isSurrendered) && !At<bool>(h, OFF_Human_Server_m_isArrested)) n += TakeOver(h, owner);
    }
    return n;
}
static void TakeOverLateEnemies(void* gs) {                            // reinforcements; once per second, from the scenario tick
    static DWORD last = 0; DWORD t = GetTickCount();
    if (!g_pvp || !g_npcOwner || t - last < 1000) return;
    last = t; int n = TakeOverEnemies(gs, g_npcOwner);
    if (n) Log("npc mode: %d enemies that came later taken over by player %d", n, PlayerNumber(g_npcOwner));
}
// Some enemies have no weapon at all; the AI sends them to the nearest one lying on the map (AI::sPickup::Update). Here
// the player walks the enemy there: one without a weapon that stands still within reach of a weapon it can see takes it,
// with the commands the AI queues. The game claims, removes and shows the weapon itself.
constexpr float PICKUP_REACH = 1.6f; constexpr int PICKUP_RETRY = 5000;
static bool StandsStill(const void* h) {                               // no path, or at its end
    const uint8_t* w = (const uint8_t*)h + OFF_Human_Server_m_waypoints; int n = At<int>(w, OFF_Waypoints_m_vPoints + 16);
    return !n || At<int>(w, OFF_Waypoints_m_iCurrentIndex) >= n;
}
static void TakeWeapons(void* gs) {                                    // from the scenario tick, a few times per second
    static DWORD last = 0; DWORD t = GetTickCount();
    if (!g_pvp || !g_npcOwner || t - last < 250) return;
    last = t; int now = At<int>(gs, OFF_GameCommon_m_gameTime);
    EachTroop(gs, [&](void* h) {
        if (Owner(h) != g_npcOwner || Health(h) <= 0 || !StandsStill(h)) return;
        void** eq = &At<void*>(h, OFF_Human_Server_m_inventory); if (eq[1] || eq[5]) return;   // primary, secondary
        const float* o = &At<float>(h, OFF_Entity_Common_m_origin); float me[2] = {o[0], o[2]}, best = PICKUP_REACH; void* found = nullptr; bool waiting = false;
        uint8_t* head = g_base + RVA_PickupList; uint8_t* node = At<uint8_t*>(head, 8);
        for (int i = 0; node && node != head && i < 1000; i++) {
            void* e = At<void*>(node, 0x18); if (!e) break;
            node = At<uint8_t*>(e, OFF_EquipmentPickup_Server_linkType + 8);
            if (At<unsigned>(e, OFF_Entity_Common_m_flags) & 1) continue;   // being deleted
            unsigned by = At<unsigned>(e, OFF_EquipmentPickup_Server_m_claimedByEntity);
            if (by == Id(h) && now - At<int>(e, OFF_EquipmentPickup_Server_m_claimedAtTime) < PICKUP_RETRY) waiting = true;   // already on it
            const void* other = by && by != Id(h) ? EntityById(by) : nullptr;
            if (IsHuman(other) && Health(other) > 0) continue;
            const float* p = &At<float>(e, OFF_Entity_Common_m_origin); float at[2] = {p[0], p[2]}, d = hypotf(at[0] - me[0], at[1] - me[1]);
            if (d < best && ((bool (*)(const float*, const float*))(g_base + RVA_CanSee2D))(me, at)) { best = d; found = e; }
        }
        if (!found || waiting) return;
        auto queue = (uint8_t* (*)(void*, int, const void*, const void*))(g_base + RVA_QueueCommand);
        At<unsigned>(h, OFF_Human_Server_m_moveFlags) |= 1;             // stand until the last command below
        At<unsigned>(queue(h, 9, g_base + RVA_CmdPickup, nullptr), OFF_Human_Server_sCommand_target) = Id(found);
        At<unsigned>(found, OFF_EquipmentPickup_Server_m_claimedByEntity) = Id(h); At<int>(found, OFF_EquipmentPickup_Server_m_claimedAtTime) = now;
        At<int>(queue(h, 17, g_base + RVA_CmdMovementToggle, nullptr), OFF_Human_Server_sCommand_i1) = 1;
        Log("npc mode: id=%u has no weapon and takes the one lying %.1f m away (id=%u)", Id(h), best, Id(found));
    });
}
// --- The bot: player 2 when nobody else is connected (bot=1). Its troops are ordinary troops of a player: they aim, shoot
// and see by the game's own rules, and they are hidden from the host like a real opponent's. The bot only says where they
// go and look (bot.h), and the game's own AI navigation (AI::sGoto, what every enemy walks with) finds the way and opens doors.
// It knows only what a player in its place would: what its troops see, shots as roughly as a player hears them
// (shotsoundcell), and the map with its start areas. Server thread only.
static std::vector<ZoneSlot> g_mapSlots;                             // every deploy slot of the map, as loaded
static struct Bot {
    enum Phase { GATHER, PICK, PLANT, CLEAR, SYNC, GO, OPENING, WATCH, THROW, ENTER, SCAN };
    struct Entry { bool on = false, wall = false, lethal = false, flew = false, expected = false, open = false; int way = WAY_WATCH; BotDoor d{}; unsigned door = 0, target = 0, planter = 0, thrower = 0, charge = 0; int phase = GATHER, since = 0, chargeSlot = 0, grenadeSlot = 0, toolSlot = 0; unsigned picker = 0; bool picking = false; std::vector<BotPoint> spots; };
    struct Squad { BotPoint goal{0, 0}; bool has = false; int since = 0, next = 0; Entry entry; unsigned skipDoor = 0; int skipUntil = 0, waitUntil = 0, waitAgain = 0; BotNerve nerve; };
    struct Troop { unsigned id; bool guard; int squad, order; alignas(8) uint8_t go[SIZE_AI_sGoto]; BotContact contact; BotWound wound; bool visible = false, going = false, gone = false, counted = false; BotPoint to{0, 0}; unsigned chase = 0; BotPoint was{0, 0}, aim{0, 0}, watch{0, 0}, idle{0, 0}; int wasAt = 0, tries = 0, foes = 0, postAgain = 0, postUntil = 0, glance = 0, hideUntil = 0, hideAgain = 0, dodgeAgain = 0, idleAt = 0, suppressAgain = 0, suppressEnd = 0; };
    bool on = false; void* gs = nullptr; int now = 0, thought = 0, looked = 0, late = 0, thrown = 0, blown = -100000; BotPoint rival{0, 0};
    struct Opening { unsigned id; BotDoor d; }; std::vector<Opening> openings;   // every door as it was when shut: it stays an opening when it is open or blown away
    BotRooms rooms; BotMemory memory; BotRandom rnd; std::vector<Squad> squads; std::vector<Troop> troops;
    struct Trial { BotPoint at; int way; bool known; int until, kills, losses; }; std::vector<Trial> trials;   // entries whose result is still coming in
    int role = 0, own = 0, foes = 0, killed = 0, chosen[HABITS] = {}, how[LOSSES] = {};
} g_botState;
constexpr int BOT_OWNER = 2;
static BotLearned g_learned;                                          // dk2bot.txt beside the DLL; delete it and the bot starts from nothing
static float Habit(int h) { return BotHabitInfo(h).value[g_botState.chosen[h]]; }
static void BotFile(wchar_t (&p)[MAX_PATH + 32], const wchar_t* ext) { swprintf(p, MAX_PATH + 32, L"%ls\\dk2bot.%ls", g_dir, ext); }
static void BotLoad() {
    wchar_t p[MAX_PATH + 32]; BotFile(p, L"txt"); FILE* f = _wfopen(p, L"rb"); if (!f) return;
    std::string t(65536, 0); t.resize(fread(&t[0], 1, t.size(), f)); fclose(f);
    if (g_learned.read(t.c_str())) Log("bot: remembers %d matches", g_learned.matches); else Log("bot: dk2bot.txt is from another version or damaged, it starts from nothing");
}
static void BotSave() {                                                // written beside, then swapped in: never half a file
    wchar_t p[MAX_PATH + 32], n[MAX_PATH + 32]; BotFile(p, L"txt"); BotFile(n, L"new"); std::string t = g_learned.write(); FILE* f = _wfopen(n, L"wb");
    bool ok = f && fwrite(t.data(), 1, t.size(), f) == t.size(); if (f) ok = !fclose(f) && ok;
    if (!ok || !MoveFileExW(n, p, MOVEFILE_REPLACE_EXISTING)) Log("WARNING bot: dk2bot.txt cannot be written");
}
static BotPoint Where(const void* h) { const float* o = &At<float>(h, OFF_Entity_Common_m_origin); return {o[0], o[2]}; }
static bool OutOfFight(const void* h) { return Health(h) <= 0 || At<bool>(h, OFF_Human_Server_m_isSurrendered) || At<bool>(h, OFF_Human_Server_m_isArrested); }
static bool Armed(const void* h) { void* const* eq = &At<void*>(h, OFF_Human_Server_m_inventory); return eq[1] || eq[5]; }   // primary, secondary
static bool BotSight(BotPoint a, BotPoint b) { float p[2] = {a.x, a.z}, q[2] = {b.x, b.z}; return ((bool (*)(const float*, const float*))(g_base + RVA_CanSee2D))(p, q); }
static void BotStop(Bot::Troop& t) { ((void (*)(void*, int))(g_base + RVA_GotoStop))(t.go, 2); t.going = false; }
static bool BotGo(Bot::Troop& t, BotPoint to, bool run = false) {                          // false: no way there
    uint64_t v; float f[2] = {to.x, to.z}; memcpy(&v, f, 8);
    ((void (*)(void*, uint64_t, bool, bool))(g_base + RVA_GotoSetDestination))(t.go, v, run, false);
    t.to = to; t.going = At<bool>(t.go, OFF_AI_sGoto_isMoving); t.wasAt = 0;
    return t.going || At<int>(t.go, OFF_AI_sGoto_status) != 1;
}
static void BotAdd(void* h, bool guard, int squad, int order) {
    auto& b = g_botState; Bot::Troop t{}; t.id = Id(h); t.guard = guard; t.squad = squad; t.order = order; t.contact = BotContact(); memset(t.go, 0, sizeof t.go);
    At<void*>(t.go, OFF_AI_sGoto_pHuman) = h; At<int>(t.go, OFF_AI_sGoto_lastClearCheckMS) = -5000; At<int>(t.go, OFF_AI_sGoto_waitStartTimeMS) = -1;   // as in Human_Server::Init
    At<bool>(t.go, OFF_AI_sGoto_stoppedThisFrame) = At<bool>(t.go, OFF_AI_sGoto_canKickDoorsOpen) = true;   // doors stay open behind it; a locked one takes a tool or a charge, as for a player
    At<uint16_t>(h, OFF_Human_Server_m_roe) = 0;                       // fire at will: nobody presses the Fire button for it
    b.troops.push_back(t);
}
static void BotMap(void* gs, const std::vector<void*>& mine);
static void BotStart(void* gs) {
    auto& b = g_botState; b = Bot(); b.gs = gs; b.now = At<int>(gs, OFF_GameCommon_m_gameTime); b.rnd.s = GetTickCount() | 1;
    std::vector<void*> mine, hunters; int rivals = 0;
    EachTroop(gs, [&](void* h) {
        if (OutOfFight(h)) return;
        if (Owner(h) == BOT_OWNER) mine.push_back(h); else if (OnePlayer(Owner(h))) rivals++;
    });
    if (mine.empty() || !rivals) return;
    bool enemies = g_npcOwner == BOT_OWNER;                              // it commands the enemies of the map: most stay at their posts
    // Where the others probably are: their start area, or the middle of the map when they hold it.
    int n = 0; for (auto& z : g_npcOwner && g_zones.slots.size() != g_mapSlots.size() ? g_mapSlots : g_zones.slots) if (enemies || (!g_npcOwner && SlotSide(z) == 0)) { b.rival.x += z.x; b.rival.z += z.z; n++; }
    if (n) { b.rival.x /= n; b.rival.z /= n; }
    for (void* h : mine) if (Armed(h)) hunters.push_back(h);
    if (enemies) {
        for (size_t i = hunters.size(); i > 1; i--) std::swap(hunters[i - 1], hunters[b.rnd.next() % i]);
        hunters.resize(BotHunters((int)hunters.size()));
    }
    for (void* h : mine) if (std::find(hunters.begin(), hunters.end(), h) == hunters.end()) BotAdd(h, true, -1, 0);
    for (size_t i = 0; i < hunters.size(); i++) {
        if (enemies || i % 2 == 0) { Bot::Squad q; q.next = b.now + (enemies ? 6000 + (int)(b.rnd.unit() * 9000) : 1000 + (int)(b.rnd.unit() * 1500)); b.squads.push_back(q); }
        BotAdd(hunters[i], false, (int)b.squads.size() - 1, enemies ? 0 : (int)i % 2);
    }
    BotMap(gs, mine);
    b.on = true; b.role = enemies; b.own = (int)mine.size(); b.foes = rivals; std::string habits;
    for (int h = 0; h < HABITS; h++) { char x[64]; b.chosen[h] = g_learned.chooseHabit(b.role, h, b.rnd); snprintf(x, sizeof x, "%s%s %.0f", h ? ", " : "", BotHabitInfo(h).name, Habit(h)); habits += x; }
    Log("bot: this match it %s", habits.c_str());
    Log("BOT ON: it commands %d troops as player 2 (%d go looking in %d groups, %d stay at their posts) against %d", (int)mine.size(), (int)hunters.size(), (int)b.squads.size(), (int)(mine.size() - hunters.size()), rivals);
}
static bool BotFoe(const void* me, const void* e) { return IsHuman(e) && !OutOfFight(e) && (Opponents(me, e) || Type(e) == 1); }
static void BotHear(const void* by, const float* at) {                   // a shot, from the middle of a cell as a player hears it
    auto& b = g_botState; if (!b.on || !g_pvp || g_shotCell <= 0 || !IsHuman(by) || Type(by) != 0 || !OnePlayer(Owner(by)) || Owner(by) == BOT_OWNER) return;
    for (auto& e : b.memory.list) if (e.id == Id(by) && b.now - e.time < 2000) return;   // seen a moment ago: it knows better
    float c = (float)g_shotCell; b.memory.add(Id(by), {(floorf(at[0] / c) + .5f) * c, (floorf(at[2] / c) + .5f) * c}, b.now);
}
// --- What the bot's troops do with their equipment: the same commands an action waypoint of a player queues
// (ActionWP_Server::ActionGrenade, ActionPlantExplosives, ActionDoorBreach), so the game does the rest: animation, time,
// use of the item, sounds, network.
static bool Busy(const void* h) { const uint8_t* q = (const uint8_t*)h + OFF_Human_Server_m_commandsQueue; return At<unsigned>(q, OFF_CommandQueue_head) != At<unsigned>(q, OFF_CommandQueue_tail); }
static uint8_t* Queue(void* h, int type, uint32_t rva) { return ((uint8_t* (*)(void*, int, const void*, const void*))(g_base + RVA_QueueCommand))(h, type, g_base + rva, nullptr); }
static void QueueMove(void* h, int on) { At<int>(Queue(h, 17, RVA_CmdMovementToggle), OFF_Human_Server_sCommand_i1) = on; }
static void QueueEquip(void* h, int slot) { At<int>(Queue(h, 0, RVA_CmdItemEquip), OFF_Human_Server_sCommand_inventoryItem) = slot; }
static void* const* Items(const void* h) { return &At<void*>(h, OFF_Human_Server_m_inventory); }
static int InHand(const void* h) { const void* e = At<void*>(h, OFF_Human_Server_m_pEquippedItem); for (int i = 1; e && i < (int)SIZE_Inventory_Server / 8; i++) if (Items(h)[i] == e) return i; return Items(h)[1] ? 1 : 5; }
static const void* ItemTemplate(const void* h, int slot, int type) {     // nullptr: not that type, or used up
    const void* e = slot > 0 && slot < (int)SIZE_Inventory_Server / 8 ? Items(h)[slot] : nullptr; const void* t = e ? At<void*>(e, OFF_Equipment_m_pTemplate) : nullptr;
    return t && At<int>(t, OFF_Equipment_Template_type) == type && At<int>(e, OFF_Equipment_m_quantity) > 0 ? t : nullptr;
}
static BotGrenade GrenadeKind(const void* tmpl, float* radius) {
    const uint8_t* p = (const uint8_t*)tmpl + OFF_EqpGrenade_Template_projectileParams; int n = std::clamp(At<int>(p, OFF_ProjectileParams_numEffectRanges), 0, 4), dmg = 0, stun = 0, smoke = 0, fire = 0; *radius = 0;
    for (int i = 0; i < n; i++) {
        const uint8_t* r = p + OFF_ProjectileParams_effectRanges + i * SIZE_ProjectileParams_sEffectRange; *radius = std::max(*radius, At<float>(r, OFF_ProjectileParams_sEffectRange_radiusMeters));
        if (At<int>(r, OFF_ProjectileParams_sEffectRange_damage) > 0) dmg = std::max(dmg, At<int>(r, OFF_ProjectileParams_sEffectRange_damage + 4));   // chance, damage
        if (At<int>(r, OFF_ProjectileParams_sEffectRange_stun) > 0) stun = std::max(stun, At<int>(r, OFF_ProjectileParams_sEffectRange_stun + 4));       // chance, time
        smoke = std::max(smoke, At<int>(r, OFF_ProjectileParams_sEffectRange_smoke)); fire = std::max(fire, At<int>(r, OFF_ProjectileParams_sEffectRange_fire));
    }
    return BotGrenadeKind(dmg, stun, smoke, fire);
}
static int FindGrenade(const void* h, BotGrenade kind, float* radius) {
    for (int i = 1; i < (int)SIZE_Inventory_Server / 8; i++) if (const void* t = ItemTemplate(h, i, 3)) if (GrenadeKind(t, radius) == kind) return i;
    return 0;
}
static bool BoundTo(const void* tmpl, const void* target) {              // may this charge be put on that door or wall? (ActionPlantExplosives)
    if (!target) return false;
    unsigned what = At<unsigned>(At<void*>(target, OFF_Entity_Common_m_pTemplate), OFF_Entity_Template_nameHash + OFF_HashedString_m_hash), h = 0x811c9dc5;
    for (const char* c = "ExplosiveCharge"; *c; c++) h = ((unsigned char)*c ^ h) * 0x1000193;
    struct { const char* s = nullptr; unsigned hash = 0, pad = 0; } any; any.hash = h; const void* lib = *(void**)(g_base + RVA_pObjectLibrary);
    for (const void* key : {(const void*)&any, (const void*)((const uint8_t*)tmpl + OFF_Equipment_Template_name)}) {
        const void* l = ((const void* (*)(const void*, const void*))(g_base + RVA_EquipmentBindings))(lib, key); if (!l) continue;
        const unsigned* d = At<const unsigned*>(l, 8); for (int i = 0; d && i < At<int>(l, 16); i++) if (d[i] == what) return true;
    }
    return false;
}
static int FindCharge(const void* h, const void* target) { for (int i = 1; i < (int)SIZE_Inventory_Server / 8; i++) if (const void* t = ItemTemplate(h, i, 5)) if (BoundTo(t, target)) return i; return 0; }
static bool IsDoor(const void* e) { return e && EntityType(e) == *(void**)(g_base + RVA_DoorType); }
static bool DoorShut(const void* d) { int s = At<int>(d, OFF_Door_Server_m_eDoorState); return Health(d) > 0 && (s == 1 || s == 3); }
static bool IsCharge(const void* e) { return e && EntityType(e) == *(void**)(g_base + RVA_ChargeType); }
static bool IsWall(const void* e) { return e && EntityType(e) == *(void**)(g_base + RVA_WallType); }
template <class F> static void EachLinked(uint32_t list, uint32_t link, F f) {   // a class's typeList, as in EachDeploySlot
    uint8_t* head = g_base + list; uint8_t* node = At<uint8_t*>(head, 8);
    for (int i = 0; node && node != head && i < 2000; i++) { void* e = At<void*>(node, 0x18); if (!e) break; f(e); node = At<uint8_t*>(e, link + 8); }
}
static BotDoor DoorAt(const void* d, BotPoint from) {                    // measured while it is shut; the thin side of the leaf is the way through
    const float *a = &At<float>(d, OFF_Entity_Common_m_minWorld), *b = &At<float>(d, OFF_Entity_Common_m_maxWorld), *lo = &At<float>(d, OFF_Entity_Common_m_min), *hi = &At<float>(d, OFF_Entity_Common_m_max);
    float wide = std::max(hi[0] - lo[0], hi[2] - lo[2]); const float* n = &At<float>(d, hi[0] - lo[0] > hi[2] - lo[2] ? OFF_Entity_Common_m_forward : OFF_Entity_Common_m_left);
    BotDoor r{{(a[0] + b[0]) / 2, (a[2] + b[2]) / 2}, {n[0], n[2]}, std::clamp(wide / 2, .4f, 2.f)};
    float l = std::max(.01f, hypotf(r.n.x, r.n.z)), side = (from.x - r.c.x) * r.n.x + (from.z - r.c.z) * r.n.z < 0 ? -l : l; r.n.x /= side; r.n.z /= side;
    return r;
}
static bool CanStand(const void* h, BotPoint p) { float v[3] = {p.x, .4f, p.z}; return ((bool (*)(unsigned, const float*, unsigned))(g_base + RVA_CanBeAt))(At<unsigned>(h, OFF_Entity_Common_m_collisionEntityIndex), v, 4); }
static void BotThrow(void* h, int slot, BotPoint from, BotPoint to, unsigned door) {
    int back = InHand(h); QueueMove(h, 0); QueueEquip(h, slot);
    uint8_t* c = Queue(h, 2, RVA_CmdGrenadeThrow); float d = BotDist(from, to);
    float* o = &At<float>(c, OFF_Human_Server_sCommand_v1); o[0] = from.x; o[1] = 1.2f; o[2] = from.z;
    float* t = &At<float>(c, OFF_Human_Server_sCommand_v2); t[0] = to.x; t[1] = .1f; t[2] = to.z;
    At<float>(c, OFF_Human_Server_sCommand_f1) = d < 5 ? 25.f : 45.f; At<int>(c, OFF_Human_Server_sCommand_inventoryItem) = slot; At<unsigned>(c, OFF_Human_Server_sCommand_target) = door;   // the door opens with the throw
    QueueEquip(h, back); QueueMove(h, 1);
}
// ActionWP_Server::TryCreatingExplosives and ActionPlantExplosives. The charge faces the troop, it blows the other way.
static unsigned BotPlant(void* gs, void* h, int slot, unsigned target, BotPoint at, BotPoint n) {
    const void* t = ItemTemplate(h, slot, 5); if (!t) return 0;
    void* e = ((void* (*)(void*, const char*, const void*))(g_base + RVA_CreateRuntimeEntity))(gs, At<const char*>(t, OFF_EqpExplosiveCharge_Template_body), nullptr);
    if (!IsCharge(e)) { Log("WARNING bot: the charge cannot be created"); return 0; }
    float f[3] = {n.x, 0, n.z}, p[3] = {at.x, 1.1f, at.z}; alignas(16) float m[12] = {};
    ((void* (*)(float*, const float*))(g_base + RVA_MatrixFromForward))(m, f);
    ((void (*)(void*, const float*, const float*, float))(g_base + RVA_SetTransform))(e, p, m, At<float>(e, OFF_Entity_Common_m_scale));
    At<void*>(e, OFF_ExplosiveCharge_Server_m_pOwner) = h; At<const void*>(e, OFF_ExplosiveCharge_Server_m_pEquipment) = t;
    ((void (*)(void*, unsigned))(g_base + RVA_AddTarget))(e, target); ((void (*)(void*))(*(void***)e)[0x38 / 8])(e);   // Init
    int back = InHand(h); QueueMove(h, 0); QueueEquip(h, slot);
    uint8_t* c = Queue(h, 11, RVA_CmdPlantExplosives); At<int>(c, OFF_Human_Server_sCommand_inventoryItem) = slot; At<unsigned>(c, OFF_Human_Server_sCommand_target) = Id(e);
    memcpy(&At<float>(c, OFF_Human_Server_sCommand_v1), p, 12); memcpy(&At<float>(c, OFF_Human_Server_sCommand_v2), f, 12);
    QueueEquip(h, back); QueueMove(h, 1); return Id(e);
}
// The rooms of the map, once at the start: walls as the game's pathfinder knows them (bit 4, what no path crosses).
static void BotMap(void* gs, const std::vector<void*>& mine) {
    auto& b = g_botState; LARGE_INTEGER f, t0, t1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) { if (DoorShut(d)) b.openings.push_back({Id(d), DoorAt(d, {0, 0})}); });
    std::vector<BotDoor> doors; for (auto& o : b.openings) doors.push_back(o.d); std::vector<BotPoint> starts; for (void* h : mine) starts.push_back(Where(h));
    const void* pf = At<void*>(gs, OFF_GameCommon_m_pPathfinder);
    b.rooms.init(MapHalf(true), MapHalf(false), doors, starts, [&](BotPoint x, BotPoint y) { uint64_t u, v; memcpy(&u, &x, 8); memcpy(&v, &y, 8); return !((bool (*)(const void*, uint64_t, uint64_t, unsigned))(g_base + RVA_LineHitsAny))(pf, u, v, 4); });
    int cells = 0, in = 0; for (size_t i = 0; i < b.rooms.size.size(); i++) { cells += b.rooms.size[i]; in += !b.rooms.outdoor[i]; } cells = (int)(cells * BotRooms::CELL * BotRooms::CELL); int through = 0; for (auto& d : doors) through += b.rooms.room[b.rooms.standing(BotAt(d.c, d.n, .8f, 0))] >= 0 && b.rooms.room[b.rooms.standing(BotAt(d.c, d.n, -.8f, 0))] >= 0;
    QueryPerformanceCounter(&t1); Log("%sbot: the map has %d rooms and %d open areas, %d of %d doors lead somewhere, %d m2 to walk on (%.1f ms)", cells < 30 || through * 2 < (int)doors.size() ? "WARNING " : "", in, (int)b.rooms.size.size() - in, through, (int)doors.size(), cells, (t1.QuadPart - t0.QuadPart) * 1000. / f.QuadPart);
}
static BotDoor Facing(BotDoor d, BotPoint from) { if ((from.x - d.c.x) * d.n.x + (from.z - d.c.z) * d.n.z < 0) { d.n.x = -d.n.x; d.n.z = -d.n.z; } return d; }
static BotPoint LooksTo(const void* h) { const float* v = &At<float>(h, OFF_Human_Server_m_lookDirection); return {v[3], v[5]}; }
// Turns a troop towards a place, unless it is turned there already (every call starts the turn anew).
static void LookAt(void* h, BotPoint at) {
    BotPoint p = Where(h); float x = at.x - p.x, z = at.z - p.z, l = hypotf(x, z); if (l < .3f) return;
    float d[3] = {x / l, 0, z / l}; const float* v = &At<float>(h, OFF_Human_Server_m_lookDirection);   // from, now, wanted
    if (d[0] * v[3] + d[2] * v[5] > .97f || (At<unsigned>(h, OFF_Human_Server_m_moveFlags) & 2 && d[0] * v[6] + d[2] * v[8] > .97f)) return;
    ((void (*)(void*, const float*))(g_base + RVA_CmdLookInDirection))(h, d);
}
static BotPoint DoorMiddle(const void* d) { const float *a = &At<float>(d, OFF_Entity_Common_m_minWorld), *c = &At<float>(d, OFF_Entity_Common_m_maxWorld); return {(a[0] + c[0]) / 2, (a[2] + c[2]) / 2}; }
// A troop that stands watches where somebody was last seen or heard, otherwise the doors around it in turn.
static bool Corner(void* h, float reach) { auto& b = g_botState; BotPoint p = Where(h); int k = b.rooms.corner(p, reach, b.now, [&](BotPoint q) { return BotSight(p, q); }); if (k >= 0) LookAt(h, b.rooms.at(k)); return k >= 0; }
static void Watch(void* h, Bot::Troop& t) {
    auto& b = g_botState; BotPoint p = Where(h); if (auto* e = b.memory.nearest(p, 30)) return LookAt(h, e->p);
    if (Corner(h, 9)) return;
    if (b.now - t.glance > 2500 || !t.glance) {
        t.glance = b.now; std::vector<BotPoint> ways;
        EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) { BotPoint m = DoorMiddle(d); float x = BotDist(p, m); if (x > 1 && x < 9 && BotSight(p, {m.x + (p.x - m.x) * .7f / x, m.z + (p.z - m.z) * .7f / x})) ways.push_back(m); });
        t.watch = ways.empty() ? b.rival : ways[b.rnd.next() % ways.size()];
    }
    LookAt(h, t.watch);
}
// On the move: the nearest place in sight not looked at yet; without one the first looks ahead and the second behind them.
static void Eyes(void* h, Bot::Troop& t) {
    auto& b = g_botState; BotPoint p = Where(h); auto* e = b.memory.nearest(p, 15); if (e && b.now - e->time < 5000 && BotSight(p, e->p)) return LookAt(h, e->p);
    if (Corner(h, 7)) return;
    const uint8_t* w = (const uint8_t*)h + OFF_Human_Server_m_waypoints; const float* v = At<const float*>(w, OFF_Waypoints_m_vPoints + 8); int i = At<int>(w, OFF_Waypoints_m_iCurrentIndex); if (!v || i < 0 || i >= At<int>(w, OFF_Waypoints_m_vPoints + 16)) return;
    BotPoint n{v[i * 3], v[i * 3 + 2]}; if (t.order) n = {2 * p.x - n.x, 2 * p.z - n.z};
    LookAt(h, n);
}
// Bot troops by their squad, those able to act.
static std::vector<Bot::Troop*> Members(int squad) { std::vector<Bot::Troop*> r; for (auto& t : g_botState.troops) if (!t.gone && t.squad == squad) r.push_back(&t); return r; }
static void* Man(const Bot::Troop& t) { return (void*)EntityById(t.id); }
// --- Entering a room: the squad gathers beside a shut door, waits a moment for another squad at another door, then goes in
// at once behind a charge, a grenade or a kicked door. With a charge that cuts walls it may make its own door instead.
static void EntryEnd(Bot::Squad& q, const char* why) {
    if (void* e = (void*)EntityById(q.entry.charge); q.entry.charge && IsCharge(e)) At<unsigned>(e, OFF_Entity_Common_m_flags) |= 1;   // not blown: taken away
    if (why) Log("bot: entry at (%.1f, %.1f) given up, %s", q.entry.d.c.x, q.entry.d.c.z, why);
    q.skipDoor = q.entry.door; q.skipUntil = g_botState.now + 20000; q.entry = Bot::Entry(); q.since = g_botState.now;
}
static int FindTool(const void* h) { for (int i = 1; i < (int)SIZE_Inventory_Server / 8; i++) if (Items(h)[i] && (ItemTemplate(h, i, 6) || ItemTemplate(h, i, 7) || ItemTemplate(h, i, 8))) return i; return 0; }   // lockpick, its machine, crowbar
// Leads the way a troop has just been given through a locked door that its squad cannot open?
static bool WayLocked(const Bot::Troop& t) {
    const void* h = Man(t); const uint8_t* w = (const uint8_t*)h + OFF_Human_Server_m_waypoints; const float* v = At<const float*>(w, OFF_Waypoints_m_vPoints + 8); int n = At<int>(w, OFF_Waypoints_m_vPoints + 16); bool locked = false; BotPoint p = Where(h);
    EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) {
        if (locked || !DoorShut(d) || !At<bool>(d, OFF_Door_Server_m_bLocked)) return;
        BotDoor g = DoorAt(d, p); BotPoint a = p; bool on = false; for (int i = 0; v && i < n && !on; i++) { BotPoint c{v[i * 3], v[i * 3 + 2]}; on = BotCrosses(a, c, g); a = c; }
        if (!on) return;
        locked = !FindTool(h) && !FindCharge(h, d); if (t.squad >= 0) for (auto* m : Members(t.squad)) locked = locked && !FindTool(Man(*m)) && !FindCharge(Man(*m), d);
    });
    return locked;
}
static void EntryPlan(int squad, Bot::Troop& lead) {                    // the lead walks towards the squad's goal
    auto& b = g_botState; auto& q = b.squads[squad]; const void* h = Man(lead); BotPoint p = Where(h);
    const uint8_t* w = (const uint8_t*)h + OFF_Human_Server_m_waypoints; const float* v = At<const float*>(w, OFF_Waypoints_m_vPoints + 8); int n = At<int>(w, OFF_Waypoints_m_vPoints + 16);
    const Bot::Opening* hole_ = nullptr; BotPoint a = p; float way = 0;
    for (int i = std::max(0, At<int>(w, OFF_Waypoints_m_iCurrentIndex)); v && i < n && !hole_ && way < 6; i++) {
        BotPoint c{v[i * 3], v[i * 3 + 2]}; float near_ = 1e9f;
        for (auto& o : b.openings) if (BotDist(p, o.d.c) < std::min(7.f, near_) && BotCrosses(a, c, o.d)) { near_ = BotDist(p, o.d.c); hole_ = &o; }
        way += BotDist(a, c); a = c;
    }
    if (!hole_ || (q.skipDoor == hole_->id && b.now < q.skipUntil)) return;
    const void* found = EntityById(hole_->id); if (!IsDoor(found) || !DoorShut(found)) found = nullptr;   // open or gone: still a way in
    Bot::Entry e; e.d = Facing(hole_->d, p); e.door = hole_->id; e.open = !found; BotPoint beyond = BotAt(e.d.c, e.d.n, -2.5f, 0);
    int room = b.rooms.room[b.rooms.cell(beyond)]; if (room < 0) room = b.rooms.room[b.rooms.cell(BotAt(e.d.c, e.d.n, -1.2f, 0))];
    bool clean = room >= 0 && b.rooms.left(room, e.d.c, 9, b.now) < 8, yard = room >= 0 && b.rooms.outdoor[room], known = b.memory.nearest(beyond, 7) != nullptr;
    bool locked = found && At<bool>(found, OFF_Door_Server_m_bLocked);
    if (!known && !locked && (clean || (yard && e.open))) return;        // looked into from here already, or the way out
    auto men = Members(squad); men.erase(std::remove_if(men.begin(), men.end(), [&](Bot::Troop* t) { return BotDist(Where(Man(*t)), e.d.c) > 12; }), men.end());
    auto stand = [&](BotPoint x) { return CanStand(h, x); };
    float radius = 0;
    struct { int slot = 0; unsigned man = 0; } charge, stun, frag, tool;  // who has what
    for (auto* t : men) {
        const void* m = Man(*t); if (!Armed(m)) continue;
        auto has = [&](auto& x, int slot) { if (slot && !x.slot) { x.slot = slot; x.man = t->id; } };
        has(charge, FindCharge(m, found)); has(stun, FindGrenade(m, BOT_STUN, &radius)); has(frag, FindGrenade(m, BOT_LETHAL, &radius)); if (locked) has(tool, FindTool(m));
    }
    // A charge takes six seconds beside the door and is heard: for a lock nobody can pick, or for several of them inside.
    int inside = 0; for (auto& m : b.memory.list) inside += BotDist(m.p, beyond) < 7;
    if (!(locked && !tool.slot) && !(inside > 1 && b.now - b.blown > 40000)) charge = {};
    bool pass = !locked || tool.slot; unsigned can = 0; auto may = [&](int w, bool ok) { if (ok) can |= 1u << w; };
    may(WAY_WATCH, pass); may(WAY_KICK, pass && !e.open); may(WAY_STUN, pass && stun.slot); may(WAY_FRAG, pass && frag.slot && known); may(WAY_CHARGE, charge.slot); may(WAY_CHARGE_GRENADE, charge.slot && stun.slot);
    if (!can) return;                                                   // locked, and nothing to open it with
    e.way = g_learned.chooseWay(b.role, known, can, b.rnd);
    if (e.way >= WAY_CHARGE) { e.chargeSlot = charge.slot; e.planter = charge.man; } else if (locked) { e.toolSlot = tool.slot; e.picker = tool.man; }
    if (e.way == WAY_STUN || e.way == WAY_CHARGE_GRENADE) { e.grenadeSlot = stun.slot; e.thrower = stun.man; }
    if (e.way == WAY_FRAG) { e.grenadeSlot = frag.slot; e.thrower = frag.man; e.lethal = true; }
    if (e.chargeSlot) e.toolSlot = 0;
    e.expected = known;
    // A wall can only be cut by some charges: which entity it is, and whether it can be, shows when the planter stands there.
    BotDoor hole; if (e.way >= WAY_CHARGE && (known || b.rnd.unit() < .5f) && BotBreach(e.d, stand, BotSight, &hole)) for (auto* t : men) {
        void* m = Man(*t); BotPoint x = BotAt(hole.c, hole.n, .0f, 0); float aim[3] = {x.x, 1.1f, x.z}; if (!Armed(m) || !BotSight(Where(m), BotAt(hole.c, hole.n, .5f, 0))) continue;
        struct { int state; int pad; const void* solid; } los{}; ((void* (*)(void*, const void*, const float*))(g_base + RVA_GetLOS))(&los, m, aim);
        if (!IsWall(los.solid)) continue;
        if (int s = FindCharge(m, los.solid)) { e.chargeSlot = s; e.planter = t->id; e.d = hole; e.target = Id(los.solid); e.wall = true; break; }
    }
    if (!e.wall) e.target = e.door; else e.toolSlot = 0;
    e.spots = BotStack(e.d, (int)men.size(), stand, BotSight);
    if (e.spots.empty()) { q.skipDoor = e.door; q.skipUntil = b.now + 20000; return; }
    e.on = true; e.since = b.now; q.entry = e;
    Log("bot: %d troops gather at %s (%.1f, %.1f)%s%s%s", (int)men.size(), e.wall ? "a wall to breach" : e.open ? "an open doorway" : "a door", e.d.c.x, e.d.c.z, e.chargeSlot ? ", with a charge" : e.toolSlot ? ", to open the lock" : "", e.grenadeSlot ? e.lethal ? ", with a frag" : ", with a flashbang" : "", known ? ", somebody is inside" : "");
}
static void EntryStep(void* gs, int squad) {
    auto& b = g_botState; auto& q = b.squads[squad]; auto& e = q.entry; int now = b.now, waited = now - e.since; auto men = Members(squad);
    auto phase = [&](int p) { e.phase = p; e.since = now; };
    auto trial = [&](int way) { b.trials.push_back({e.d.c, way, e.expected, now + 10000, 0, 0}); };   // from here on it counts
    if (men.empty()) return EntryEnd(q, "nobody left");
    if (e.phase != Bot::ENTER && e.phase != Bot::THROW) for (auto* t : men) if (t->visible) return EntryEnd(q, "a fight started");
    const void* door = EntityById(e.door); bool shut = !e.wall && IsDoor(door) && DoorShut(door);
    if (!e.wall && !e.open && !shut && e.phase < Bot::GO) { if (e.phase == Bot::GATHER || !e.charge) { e.chargeSlot = 0; if (!e.grenadeSlot) return EntryEnd(q, "the door is open"); } else return EntryEnd(q, "the door is open"); }
    void* planter = e.chargeSlot ? (void*)EntityById(e.planter) : nullptr; if (planter && (!IsHuman(planter) || OutOfFight(planter))) return EntryEnd(q, "the one with the charge is down");
    auto go = [&](Bot::Troop* t, BotPoint to, bool run) {                 // true: there
        void* h = Man(*t); if (BotDist(Where(h), to) < .6f) { if (t->going) BotStop(*t); return true; }
        if (Busy(h)) return false;
        if (t->going && BotDist(t->to, to) < .1f && !At<bool>(t->go, OFF_AI_sGoto_isMoving)) { t->going = false; return true; }   // as near as it gets
        if (!t->going || BotDist(t->to, to) > .1f) { t->chase = 0; BotGo(*t, to, run); }
        return false;
    };
    auto stack = [&] { int i = 0, there = 0; for (auto* t : men) { bool ok = i >= (int)e.spots.size() || go(t, e.spots[i], false); there += ok; i++; } return there == (int)men.size(); };
    if (e.phase < Bot::ENTER) for (auto* t : men) if (!t->going && !t->visible && !Busy(Man(*t))) LookAt(Man(*t), e.d.c);   // eyes on the door
    bool locked = shut && At<bool>(door, OFF_Door_Server_m_bLocked);
    switch (e.phase) {
    case Bot::GATHER: {
        bool there = true; int i = 0;
        for (auto* t : men) { BotPoint to = (t->id == e.planter && e.chargeSlot) || (t->id == e.picker && e.toolSlot) ? BotAt(e.d.c, e.d.n, .75f, 0) : i < (int)e.spots.size() ? e.spots[i] : Where(Man(*t)); there = go(t, to, false) && there; i++; }
        if (there || waited > 9000) phase(e.toolSlot ? Bot::PICK : e.chargeSlot ? Bot::PLANT : Bot::SYNC);
        break; }
    case Bot::PICK: {                                                    // ActionWP_Server::ActionDoorBreach
        void* h = (void*)EntityById(e.picker); if (!IsHuman(h) || OutOfFight(h)) return EntryEnd(q, "the one with the tool is down");
        if (!locked) { e.toolSlot = 0; Log("bot: the lock is open"); phase(Bot::CLEAR); break; }
        if (!e.picking) {
            if (Busy(h)) break;
            if (BotDist(Where(h), e.d.c) > 1.6f) return EntryEnd(q, "the lock is out of reach");
            int back = InHand(h); QueueMove(h, 0); QueueEquip(h, e.toolSlot);
            uint8_t* c = Queue(h, 12, RVA_CmdDoorBreach); At<int>(c, OFF_Human_Server_sCommand_inventoryItem) = e.toolSlot; At<unsigned>(c, OFF_Human_Server_sCommand_target) = e.door;
            QueueEquip(h, back); QueueMove(h, 1); e.picking = true;
        } else if (waited > 25000 || (waited > 2500 && !Busy(h))) return EntryEnd(q, "the lock holds");
        break; }
    case Bot::PLANT:
        if (!e.charge) {
            if (BotDist(Where(planter), e.d.c) > 1.6f) { e.chargeSlot = 0; phase(Bot::SYNC); break; }
            if (Busy(planter)) break;
            BotPoint at = BotAt(e.d.c, e.d.n, e.wall ? .14f : .06f, 0); if (!(e.charge = BotPlant(gs, planter, e.chargeSlot, e.target, at, e.d.n))) { e.chargeSlot = 0; phase(Bot::SYNC); }
        } else {
            const void* c = EntityById(e.charge);
            if (!IsCharge(c)) { e.charge = 0; return EntryEnd(q, "the charge is gone"); }
            if (At<bool>(c, OFF_ExplosiveCharge_Server_m_ready) && !Busy(planter)) { Log("bot: the charge is ready"); phase(Bot::CLEAR); }
            else if (waited > 16000 || (waited > 2500 && !Busy(planter) && !At<bool>(c, OFF_ExplosiveCharge_Server_m_ready))) return EntryEnd(q, "the charge was not placed");
        }
        break;
    case Bot::CLEAR: if (stack() || waited > 3500) phase(Bot::SYNC); break;
    case Bot::SYNC: {
        bool wait = false; for (auto& o : b.squads) wait = wait || (&o != &q && o.entry.on && o.entry.phase < Bot::SYNC && BotDist(o.entry.d.c, e.d.c) < 14);
        if (wait && waited < 6000) break;
        for (auto* t : men) if (Busy(Man(*t)) && waited < 8000) return;
        phase(Bot::GO); }
        [[fallthrough]];
    case Bot::GO: {
        if (e.wall && !e.charge) return EntryEnd(q, "the wall still stands");
        void* thrower = e.grenadeSlot ? (void*)EntityById(e.thrower) : nullptr; if (thrower && (!IsHuman(thrower) || OutOfFight(thrower) || !ItemTemplate(thrower, e.grenadeSlot, 3))) thrower = nullptr;
        if (locked && !e.charge) return EntryEnd(q, "it is locked");
        BotPoint in = BotAt(e.d.c, e.d.n, e.lethal ? -4.f : -2.8f, 0);
        bool blown = false;
        if (e.charge) {
            void* c = (void*)EntityById(e.charge); if (!IsCharge(c)) { e.charge = 0; return EntryEnd(q, "the charge is gone"); }
            ((void (*)(void*))(g_base + RVA_DetonateCharge))(c); e.charge = 0; e.chargeSlot = 0; b.blown = now; blown = true; Log("bot: charge blown at (%.1f, %.1f)", e.d.c.x, e.d.c.z);
            if (thrower && !e.lethal) in = BotAt(e.d.c, e.d.n, -2.f, 0);
            if (!thrower || e.lethal) { trial(WAY_CHARGE); phase(Bot::ENTER); break; }
        }
        if (thrower) {
            trial(e.lethal ? WAY_FRAG : blown ? WAY_CHARGE_GRENADE : WAY_STUN);
            BotPoint p = Where(thrower); float side = (p.x - e.d.c.x) * -e.d.n.z + (p.z - e.d.c.z) * e.d.n.x;
            for (auto& t : b.troops) if (t.id == e.thrower) BotStop(t);
            BotThrow(thrower, e.grenadeSlot, BotAt(e.d.c, e.d.n, .3f, std::clamp(side, -.35f, .35f)), in, shut && !e.wall ? e.door : 0);
            Log("bot: %s through the door at (%.1f, %.1f)", e.lethal ? "frag" : "flashbang", e.d.c.x, e.d.c.z); phase(Bot::THROW); break;
        }
        trial(e.way == WAY_KICK ? WAY_KICK : WAY_WATCH);
        if (shut) { void* h = Man(*men[0]); BotStop(*men[0]); ((void (*)(void*, void*, bool))(g_base + RVA_CmdQueueDoorOpen))(h, (void*)door, e.way == WAY_KICK); phase(Bot::OPENING); } else phase(e.open ? Bot::WATCH : Bot::ENTER);
        break; }
    case Bot::OPENING: if (!shut || waited > 3000) phase(e.way == WAY_KICK ? Bot::ENTER : Bot::WATCH); break;
    case Bot::WATCH: if (stack() && waited > Habit(HABIT_WATCH) * (e.open ? .4f : 1.f)) phase(Bot::ENTER); else if (waited > Habit(HABIT_WATCH) + 2300) phase(Bot::ENTER); break;   // without a grenade: let them come to the door first
    case Bot::THROW: {
        bool flying = false; EachLinked(RVA_ProjectileList, OFF_Projectile_Server_linkType, [&](void* p) { flying = flying || (At<unsigned>(p, OFF_Projectile_Server_m_ownerId) == e.thrower && !(At<unsigned>(p, OFF_Entity_Common_m_flags) & 1)); });
        if (flying) e.flew = true;
        for (size_t i = 0; i < men.size(); i++) {                         // nobody stands where they can see him until it goes off
            auto* t = men[i]; void* h = Man(*t); BotPoint p = Where(h), c; const auto* foe = b.memory.nearest(p, 25); if (Busy(h)) continue;
            if (t->visible && foe && now > t->postAgain && BotCover(p, foe->p, [&](BotPoint x) { return CanStand(h, x); }, BotSight, &c)) { t->postAgain = now + 1000; t->postUntil = now + 2500; BotGo(*t, c); }
            else if (now > t->postUntil && i < e.spots.size()) go(t, e.spots[i], false);
        }
        if ((e.flew && !flying) || waited > 5000) phase(Bot::ENTER);
        break; }
    case Bot::ENTER: {
        bool there = true, fight = false; int i = 0;
        for (auto* t : men) {
            float s = (i & 1 ? -1.f : 1.f) * (e.d.half + .5f); BotPoint to = BotAt(e.d.c, e.d.n, -1.6f - (i / 2) * 1.2f, s); if (!CanStand(Man(*t), to)) to = BotAt(e.d.c, e.d.n, -1.8f - i * .8f, 0);
            fight = fight || t->visible; there = go(t, to, false) && there; i++; if (!t->visible) Corner(Man(*t), 9);                        // walking: a troop that sprints does not shoot
        }
        int foes = 0; for (auto& m : b.memory.list) { const void* f = EntityById(m.id); foes += now - m.time < 1500 && IsHuman(f) && At<int>(f, OFF_Human_Server_m_stunnedUntil) < now; }
        if (fight && waited > 500 && BotOutnumbered((int)men.size(), foes, 0) && now >= q.nerve.again) { Log("bot: %d of them at the entry (%.1f, %.1f), back out and wait", foes, e.d.c.x, e.d.c.z); EntryEnd(q, nullptr); q.nerve.wait(now, (int)Habit(HABIT_AMBUSH)); return; }
        if (!fight && (there || waited > 5000)) { phase(Bot::SCAN); break; }
        if (waited > 5000 || (fight && waited > 3000)) { Log("bot: the entry at (%.1f, %.1f) is done%s", e.d.c.x, e.d.c.z, fight ? ", contact" : ""); EntryEnd(q, nullptr); }
        break; }
    case Bot::SCAN: {                                                    // both look into every corner they can see before anybody goes on
        bool left = false; for (auto* t : men) { if (t->going) BotStop(*t); left = Corner(Man(*t), 9) || left; }
        if ((!left && waited > 600) || waited > 4500) { Log("bot: the room behind (%.1f, %.1f) is %s", e.d.c.x, e.d.c.z, left ? "not all in sight, goes on looking" : "clear"); EntryEnd(q, nullptr); q.has = false; q.next = now; }
        break; }
    }
}
// Every death in a match with the bot, before the game handles it: how one of its own was lost, what an entry brought.
static void BotDied(const void* h) {
    auto& b = g_botState; if (!b.on || !g_pvp || Server() != b.gs) return;
    BotPoint p = Where(h); bool own = Owner(h) == BOT_OWNER && Type(h) == 0; if (!own && !(Type(h) == 1 || (Type(h) == 0 && OnePlayer(Owner(h))))) return;
    if (own) {
        Bot::Troop* t = nullptr; for (auto& x : b.troops) if (x.id == Id(h)) t = &x; if (!t || t->counted) return;
        t->counted = true; int able = 1, alive = 0, awake = 0; float mate = 99; bool door = false;
        for (auto& o : b.troops) { const void* m = &o == t || o.gone ? nullptr : EntityById(o.id); if (!IsHuman(m) || OutOfFight(m) || o.guard != t->guard) continue; alive++; float d = BotDist(p, Where(m)); mate = std::min(mate, d); able += d < 10 && Health(m) >= 45; }
        for (auto& e : b.memory.list) awake += b.now - e.time < 2500 && BotDist(e.p, p) < 25;
        EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) { door = door || BotDist(DoorMiddle(d), p) < .9f; });
        int l = door ? LOST_DOOR : BotOutnumbered(able, awake, 0) && awake > 1 ? LOST_OUTNUMBERED : b.now < t->hideUntil ? LOST_FALLING_BACK : alive && mate > 10 && !t->guard ? LOST_ALONE : !t->visible ? LOST_UNSEEN : LOST_OPEN;
        b.how[l]++; Log("bot: lost troop %u %s", Id(h), BotLossName(l));
    } else if (Type(h) == 0) b.killed++;
    for (auto& x : b.trials) if (b.now <= x.until && BotDist(x.at, p) < 9) (own ? x.losses : x.kills)++;
}
static void BotTrials(bool all) {
    auto& b = g_botState;
    for (size_t i = b.trials.size(); i-- > 0;) { auto x = b.trials[i]; if (!all && b.now <= x.until) continue;
        g_learned.entered(b.role, x.known, x.way, x.kills, x.losses); Log("bot: learns, entry with %s%s: %d killed, %d lost", BotWayName(x.way), x.known ? " (somebody inside)" : "", x.kills, x.losses); b.trials.erase(b.trials.begin() + i); }
}
static void BotEnd(int alive) {                                        // the match is decided; a restart before that teaches nothing
    auto& b = g_botState; if (!b.on || Server() != b.gs) return;
    int left = 0; for (auto& t : b.troops) { const void* h = EntityById(t.id); left += IsHuman(h) && Owner(h) == BOT_OWNER && !OutOfFight(h); }
    BotTrials(true); float better = g_learned.ended(b.role, b.own, std::min(left, b.own), b.foes, std::min(b.killed, b.foes), alive == BOT_OWNER, b.chosen, b.how); BotSave(); b.on = false;
    Log("bot: learns from match %d: %d of %d killed, %d of %d left, %+.2f against its usual result", g_learned.matches, std::min(b.killed, b.foes), b.foes, left, b.own, better);
}
static void BotTick(void* gs) {                                          // from the scenario tick
    auto& b = g_botState; if (!b.on) return;
    int now = At<int>(gs, OFF_GameCommon_m_gameTime);
    if (gs != b.gs || !g_pvp || now < b.now) { b.on = false; return; }   // another mission: its troops are gone
    if (SomeoneElseConnected(gs)) { Log("BOT OFF: another player connected"); for (auto& t : b.troops) if (!t.gone && IsHuman(EntityById(t.id))) BotStop(t); b.on = false; return; }
    if (now == b.now) return;                                            // paused
    b.now = now; BotTrials(false);
    for (auto& t : b.troops) {
        if (t.gone) continue;
        void* h = (void*)EntityById(t.id);
        if (!IsHuman(h) || h != At<void*>(t.go, OFF_AI_sGoto_pHuman) || Owner(h) != BOT_OWNER) { t.gone = true; continue; }
        if (OutOfFight(h)) { BotStop(t); t.gone = true; continue; }       // also lets go of the doors it was using
        ((void (*)(void*))(g_base + RVA_GotoUpdate))(t.go);               // has its own 150 ms rhythm
    }
    if (now - b.thought < 200) return;
    b.thought = now; b.memory.age(now); void** pool = &At<void*>(gs, OFF_GameCommon_m_entityPool);
    if (now - b.late > 1000) {                                          // reinforcements: they go looking too
        b.late = now;
        EachTroop(gs, [&](void* h) {
            if (Owner(h) != BOT_OWNER || OutOfFight(h)) return;
            for (auto& t : b.troops) if (t.id == Id(h) && !t.gone) return;
            bool armed = Armed(h); if (armed) { Bot::Squad q; q.next = now + 1500; b.squads.push_back(q); }
            BotAdd(h, !armed, armed ? (int)b.squads.size() - 1 : -1, 0); Log("bot: troop %u joins", Id(h));
        });
    }
    for (auto& t : b.troops) {
        if (t.gone) continue;
        const void* h = EntityById(t.id); t.visible = false; t.foes = 0;
        const void* list = (const uint8_t*)h + OFF_Human_Server_m_entitiesInView; const unsigned* ids = At<const unsigned*>(list, 8); int n = At<int>(list, 16);
        for (int i = 0; i < n; i++) { const void* e = ids[i] < MAXID ? pool[ids[i]] : nullptr; if (BotFoe(h, e)) { t.visible = true; t.foes++; b.memory.add(ids[i], Where(e), now); } }
    }
    for (size_t i = b.memory.list.size(); i-- > 0;) { const void* e = EntityById(b.memory.list[i].id); if (!IsHuman(e) || OutOfFight(e)) b.memory.drop(b.memory.list[i].id); }
    for (auto& t : b.troops) if (!t.gone && !t.guard) {                  // with the troop's own field of view
        const void* h = Man(t); BotPoint p = Where(h); const uint8_t* fov = (const uint8_t*)h + OFF_Human_Server_m_fovParams;
        b.rooms.look(p, LooksTo(h), cosf(std::clamp(At<float>(fov, OFF_sFOV_Template_degrees) * .5f, 15.f, 80.f) * .01745329f), std::clamp(At<float>(fov, OFF_sFOV_Template_distance), 5.f, 12.f), now, [&](BotPoint q) { return BotSight(p, q); });
    }
    for (size_t i = 0; i < b.squads.size(); i++) if (b.squads[i].entry.on) EntryStep(gs, (int)i);
    std::vector<BotPoint> own; for (auto& t : b.troops) if (!t.gone) own.push_back(Where(Man(t)));
    int paths = 2;                                                     // searches per round: a long one costs time
    for (auto& t : b.troops) {
        if (t.gone) continue;
        void* h = Man(t); BotPoint p = Where(h); bool armed = Armed(h); auto stand = [&](BotPoint x) { return CanStand(h, x); };
        Bot::Squad* q = t.squad >= 0 ? &b.squads[t.squad] : nullptr;
        if (t.suppressEnd && (now > t.suppressEnd || !Busy(h))) {        // left alone it would empty the magazine
            if (void* c = ((void* (*)(void*, int))(g_base + RVA_FindCommand))(h, 4)) ((void (*)(void*, void*))(g_base + RVA_RemoveCommand))(h, c);
            t.suppressEnd = 0;
        }
        // Whatever the reason: nobody stands about for more than eleven seconds with nobody in sight.
        bool working = Busy(h) || (q && (q->entry.phase == Bot::PICK || q->entry.phase == Bot::PLANT) && q->entry.on);
        if (!t.idleAt || t.visible || working || t.guard || BotDist(p, t.idle) > 1) { t.idle = p; t.idleAt = now; }
        else if (now - t.idleAt > 11000 && q) {
            Log("bot: troop %u stood still at (%.1f, %.1f) for 11 s (entry=%d phase=%d waiting=%d hiding=%d going=%d chase=%u known=%d), goes on", t.id, p.x, p.z, q->entry.on, q->entry.phase, q->nerve.waiting(now), now < t.hideUntil, t.going, t.chase, (int)b.memory.list.size());
            if (q->entry.on) EntryEnd(*q, nullptr);
            q->nerve.until = now; q->has = false; q->next = now; q->waitUntil = 0; t.hideUntil = t.postUntil = 0; t.chase = 0; t.idleAt = now; if (t.going) BotStop(t);
            if (auto* m = b.memory.nearest(p, 25)) b.memory.drop(m->id);
        }
        if ((q && q->entry.on) || Busy(h)) { if (t.wasAt && !t.tries) t.wasAt = 0; continue; }     // the entry moves it, or it is using something
        const BotMemory::Entry* close = b.memory.nearest(p, 25);
        // Badly hurt: out of sight for a few seconds, behind smoke if it has some and the foe is not on top of it.
        if (t.visible && close && armed && now > t.hideAgain && paths > 0 && t.wound.fallBack(Health(h), Habit(HABIT_HIDE))) {
            BotPoint c, foe = close->p; float radius; int s = BotDist(p, foe) > 6 ? FindGrenade(h, BOT_SMOKE, &radius) : 0; t.hideAgain = now + 1000;
            if (s) { BotStop(t); BotThrow(h, s, p, {p.x + (foe.x - p.x) * .5f, p.z + (foe.z - p.z) * .5f}, 0); t.hideAgain = now + 1200; Log("bot: troop %u covers itself with smoke", t.id); continue; }
            if (BotCover(p, foe, stand, BotSight, &c)) { paths--; BotGo(t, c, true); t.chase = 0; t.hideUntil = now + BotWound::REST; Log("bot: troop %u falls back, health %.0f", t.id, Health(h)); }
        }
        if (now < t.hideUntil) { if (t.going && !At<bool>(t.go, OFF_AI_sGoto_isMoving)) t.going = false; if (!t.going && !t.visible) Watch(h, t); continue; }   // only the one who is hurt; the others go on
        std::vector<BotPoint> fresh; int awake = 0, stunned = 0;           // the foes it knows of right now
        for (auto& e : b.memory.list) if (now - e.time < 2500 && BotDist(e.p, p) < 25) { const void* f = EntityById(e.id); bool s = IsHuman(f) && At<int>(f, OFF_Human_Server_m_stunnedUntil) > now && now - e.time < 400; fresh.push_back(e.p); s ? stunned++ : awake++; }
        int able = 0; for (auto& o : b.troops) able += !o.gone && !o.guard && BotDist(Where(Man(o)), p) < 10 && Health(Man(o)) >= 45;
        bool ambush = q && q->nerve.waiting(now);
        if (q && !ambush && !t.guard && BotOutnumbered(std::max(able, 1), awake, (int)Habit(HABIT_MARGIN)) && now >= q->nerve.again) { q->nerve.wait(now, (int)Habit(HABIT_AMBUSH)); ambush = true; Log("bot: troop %u and its group wait for them (%d against %d)", t.id, able, awake); }
        if (armed && t.visible && now > t.postAgain && (awake > 1 || ambush) && paths > 0) {   // a better place to fight from, walking and shooting
            auto crowd = [&](BotPoint x) { float c = 0; for (auto& o : b.troops) if (&o != &t && !o.gone && BotDist(Where(Man(o)), x) < .9f) c += 3; EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) { if (Health(d) > 0 && BotDist(DoorMiddle(d), x) < .9f) c += 3; }); return c; };
            BotPoint c; t.postAgain = now + 1200;
            if ((ambush && close && BotCover(p, close->p, stand, BotSight, &c)) || BotPost(p, fresh, stand, BotSight, crowd, &c)) { paths--; BotGo(t, c); t.chase = 0; t.postUntil = now + 1500; Log("bot: troop %u takes a better place (%.1f, %.1f), %d in sight", t.id, c.x, c.z, t.foes); }
        }
        if (now < t.postUntil && t.going && At<bool>(t.go, OFF_AI_sGoto_isMoving)) { t.contact.hold(t.visible, now); if (!t.visible) Watch(h, t); continue; }
        // Somebody's grenade lies or lands near by, in sight: away from it at once.
        if (now > t.dodgeAgain) {
            BotPoint at{}, c; bool danger = false; EachLinked(RVA_ProjectileList, OFF_Projectile_Server_linkType, [&](void* o) {
                if (danger || (At<unsigned>(o, OFF_Entity_Common_m_flags) & 1)) return; const void* by = EntityById(At<unsigned>(o, OFF_Projectile_Server_m_ownerId)); if (IsHuman(by) && Type(by) == 0 && Owner(by) == BOT_OWNER) return;
                BotPoint x = Where(o); if (BotDist(x, p) < 5 && BotSight(p, x)) { danger = true; at = x; } });
            if (danger && BotCover(p, at, stand, BotSight, &c)) { t.dodgeAgain = now + 1500; t.postUntil = now + 2000; t.chase = 0; BotGo(t, c, true); Log("bot: troop %u runs from a grenade", t.id); continue; }
        }
        // Grenades in a fight: at somebody just out of sight, or at two or more together.
        if (armed && close && now - b.thrown > 4000 && !t.guard && !stunned) {   // whoever is blind now is to be shot, not blinded again
            BotPoint at = close->p; int age = now - close->time, group = 0; for (auto& e : b.memory.list) group += now - e.time < 1500 && BotDist(e.p, at) < 3; float radius; bool hidden = !t.visible && age > 600 && age < 6000;
            if ((hidden || (t.visible && group > 1 && BotDist(p, at) > 6)) && BotSight(p, at)) for (BotGrenade k : {BOT_LETHAL, BOT_STUN}) {
                int s = FindGrenade(h, k, &radius); if (!s || !BotSafeThrow(k, at, p, own, radius)) continue;
                b.thrown = now; BotStop(t); BotThrow(h, s, p, at, 0); Log("bot: troop %u throws a %s at (%.1f, %.1f)", t.id, k == BOT_LETHAL ? "frag" : "flashbang", at.x, at.z); break;
            }
            // Behind a doorway: a flashbang just through it, then in after it.
            if (!Busy(h) && !t.visible && age < 9000 && !BotSight(p, at)) if (int s = FindGrenade(h, BOT_STUN, &radius)) {
                BotPoint to{}; bool way = false; EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) {
                    BotPoint m = DoorMiddle(d); float x = BotDist(m, at); if (way || DoorShut(d) || x > 6 || x < .5f || BotDist(p, m) < 2 || BotDist(p, m) > 11) return;
                    BotPoint in{m.x + (at.x - m.x) / x * 1.5f, m.z + (at.z - m.z) / x * 1.5f}; if (BotSight(p, in) && BotSight(in, at) && BotSafeThrow(BOT_STUN, in, p, own, radius)) { way = true; to = in; } });
                if (way) { b.thrown = now; BotStop(t); BotThrow(h, s, p, to, 0); Log("bot: troop %u throws a flashbang through a doorway at (%.1f, %.1f)", t.id, to.x, to.z); }
            }
            if (Busy(h)) continue;
        }
        if (armed && t.contact.hold(t.visible, now)) { if (At<bool>(t.go, OFF_AI_sGoto_isMoving)) BotStop(t); t.going = false; if (!t.visible) Watch(h, t); continue; }
        if (ambush) {                                                     // out of sight of where they are, eyes on it
            BotPoint c; if (t.going && !At<bool>(t.go, OFF_AI_sGoto_isMoving)) t.going = false;
            if (t.chase || (t.going && now > t.postUntil + 3000)) { t.chase = 0; BotStop(t); }
            if (!t.going) { if (close && BotSight(p, close->p) && paths > 0 && now > t.postAgain && BotCover(p, close->p, stand, BotSight, &c)) { paths--; t.postAgain = now + 2500; t.postUntil = now; BotGo(t, c); } else Watch(h, t); }
            continue;
        }
        if (t.going && !At<bool>(t.go, OFF_AI_sGoto_isMoving)) {         // arrived, or as near as it gets
            t.going = false;
            if (t.chase) { b.memory.drop(t.chase); t.chase = 0; } else if (q && q->has && BotDist(q->goal, t.to) < .1f) { b.rooms.seen[b.rooms.cell(q->goal)] = now; q->has = false; q->next = now + 300 + (int)(b.rnd.unit() * 700); }
        }
        if (t.going) {                                                    // no progress for 6 s: something is in the way
            if (!t.wasAt || BotDist(p, t.was) > .5f) { t.was = p; t.wasAt = now; t.tries = 0; }
            else if (now - t.wasAt > 1500 && t.tries == 0) {              // first a fresh start: StopMoving also forgets the doors it has dealt with
                void* door = nullptr; float near_ = 1.6f, man = 99; unsigned who = 0;
                EachLinked(RVA_DoorList, OFF_Door_Server_linkType, [&](void* d) { const float *a = &At<float>(d, OFF_Entity_Common_m_minWorld), *c = &At<float>(d, OFF_Entity_Common_m_maxWorld); float x = BotDist(p, {(a[0] + c[0]) / 2, (a[2] + c[2]) / 2}); if (Health(d) > 0 && x < near_) { near_ = x; door = d; } });
                for (int i = 0; i < MAXID; i++) if (void* e = pool[i]; e && e != h && IsHuman(e) && Health(e) > 0 && BotDist(p, Where(e)) < man) { man = BotDist(p, Where(e)); who = Id(e); }
                Log("bot: troop %u held up at (%.1f, %.1f) on its way to (%.1f, %.1f): door %u state=%d %.1f m, nearest man %u %.1f m, flags=%x", t.id, p.x, p.z, t.to.x, t.to.z, door ? Id(door) : 0, door ? At<int>(door, OFF_Door_Server_m_eDoorState) : -1, door ? near_ : 0.f, who, man, At<unsigned>(h, OFF_Human_Server_m_moveFlags));
                BotPoint to = t.to; int since = t.wasAt; BotStop(t);
                if (door && DoorShut(door) && !At<bool>(door, OFF_Door_Server_m_bLocked)) ((void (*)(void*, void*, bool))(g_base + RVA_CmdQueueDoorOpen))(h, door, false);
                BotGo(t, to); t.wasAt = since; t.tries = 1; continue;
            }
            else if (now - t.wasAt > 6000) {
                b.rooms.seen[b.rooms.cell(t.to)] = now; BotStop(t); if (t.chase) b.memory.drop(t.chase); else if (q) { q->has = false; q->next = now + 300; }
                t.chase = 0; Log("bot: troop %u is stuck at (%.1f, %.1f), takes another way", t.id, p.x, p.z); continue;
            }
        }
        const BotMemory::Entry* e = armed && !t.visible ? b.memory.nearest(p, t.guard ? 10.f : Habit(HABIT_CHASE)) : armed ? b.memory.nearest(p, 60) : nullptr;
        if (e && BotDist(p, e->p) < 1.5f && !t.visible) { b.memory.drop(e->id); e = nullptr; }   // nobody here any more
        if (e) {
            unsigned id = e->id; BotPoint foe = e->p, to = foe; const Bot::Troop* mate = nullptr;
            for (auto& o : b.troops) if (&o != &t && !o.gone && now - o.contact.last < 2500 && BotDist(Where(Man(o)), foe) < 20) mate = &o;
            // While a mate holds the foe's attention the others come from another side; the one who lost sight of it keeps it down.
            if (mate && now - t.contact.last < 3000 && now > t.suppressAgain && !t.guard && BotSight(p, foe)) {
                t.suppressAgain = now + 8000; float v[3] = {foe.x, 1, foe.z}; BotStop(t); ((void (*)(void*, const float*))(g_base + RVA_CmdSuppressArea))(h, v);
                if (Busy(h)) { t.suppressEnd = now + 2500; Log("bot: troop %u suppresses (%.1f, %.1f)", t.id, foe.x, foe.z); continue; }
            }
            if ((!t.going || t.chase != id || BotDist(t.aim, foe) > 2) && paths > 0) {
                bool flank = mate && !t.guard && !t.visible && BotFlank(p, Where(Man(*mate)), foe, stand, BotSight, &to) && BotDist(p, to) > 1; if (!flank) to = foe;
                paths--; t.aim = foe; bool fresh = t.chase != id;
                bool way = BotGo(t, to) && !WayLocked(t);
                if (way && flank) {                                      // a long way round leaves the mate alone: straight to him instead
                    const uint8_t* w = (const uint8_t*)h + OFF_Human_Server_m_waypoints; const float* v = At<const float*>(w, OFF_Waypoints_m_vPoints + 8); float len = 0; BotPoint a = p;
                    for (int i = 0, n = At<int>(w, OFF_Waypoints_m_vPoints + 16); v && i < n; i++) { BotPoint c{v[i * 3], v[i * 3 + 2]}; len += BotDist(a, c); a = c; }
                    if (len > 10 || len > BotDist(p, foe) * 1.6f + 3) { flank = false; way = BotGo(t, foe) && !WayLocked(t); }
                }
                if (way) { t.chase = t.going ? id : 0; if (flank && fresh) Log("bot: troop %u goes round to (%.1f, %.1f)", t.id, to.x, to.z); } else { if (t.going) BotStop(t); t.chase = 0; b.memory.drop(id); }
            }
            if (q && armed && t.going && !t.visible) EntryPlan(t.squad, t);   // a shut door on the way to somebody
            continue;
        }
        if (t.chase) { t.chase = 0; if (t.going) BotStop(t); }
        if (!q) { if (!t.going && b.memory.nearest(p, 30)) Watch(h, t); continue; }   // a guard: as the map placed it, unless there is something to look at
        bool hot = false; for (auto* m : Members(t.squad)) hot = hot || now - m->contact.last < 2500;   // after a fight: look, reload, then go on together
        if (hot) { if (t.going) BotStop(t); Watch(h, t); continue; }
        if (q->has && (now - q->since > 45000 || !b.rooms.unknown(b.rooms.cell(q->goal), now))) { q->has = false; q->next = now; }   // seen from here: no need to go there
        if (!q->has && now >= q->next && paths > 0) {
            std::vector<BotPoint> taken; for (auto& o : b.squads) if (&o != q && o.has) taken.push_back(o.goal);
            int i = b.rooms.pick(p, b.rival, taken, now, b.rnd);
            if (i < 0) { for (int& s : b.rooms.seen) if (s >= 0 && now - s > 10000) s = -1; q->next = now + 1500;   // everything is checked: they moved, so all over again
                if (b.openings.empty() || now - t.idleAt < 4000) { Watch(h, t); continue; }
                auto& o = b.openings[b.rnd.next() % b.openings.size()].d; q->goal = BotAt(o.c, o.n, b.rnd.unit() < .5f ? 1.2f : -1.2f, 0); q->has = true; q->since = now;   // and if the map was not understood: through any door
                if (!BotGo(t, q->goal)) q->has = false;
                continue; }
            q->goal = b.rooms.at(i); q->has = true; q->since = now;
        }
        // The squad stays together: the first one waits a moment when the others fall behind.
        auto men = Members(t.squad); bool first = !men.empty() && men[0] == &t; float gap = 0; for (auto* m : men) gap = std::max(gap, BotDist(p, Where(Man(*m))));
        if (first && q->has && gap > Habit(HABIT_GAP) && now > q->waitAgain) { q->waitUntil = now + 2500; q->waitAgain = now + 9000; }
        if (first && now < q->waitUntil && gap > Habit(HABIT_GAP) * .5f) { if (t.going) BotStop(t); Watch(h, t); continue; }
        if (q->has && now - q->since >= t.order * 700 && paths > 0 && (!t.going || BotDist(t.to, q->goal) > .1f)) {
            if (BotDist(p, q->goal) < 1) { b.rooms.seen[b.rooms.cell(q->goal)] = now; q->has = false; q->next = now + 500; continue; }
            paths--; At<int>(t.go, OFF_AI_sGoto_walkSpeed) = -20;         // a careful pace, a fifth slower than a troop walks
            bool ok = BotGo(t, q->goal), shut = ok && WayLocked(t); At<int>(t.go, OFF_AI_sGoto_walkSpeed) = 0;
            if (!ok || shut) { if (t.going) BotStop(t); int c = b.rooms.cell(q->goal), room = b.rooms.room[c]; b.rooms.seen[c] = now; if (shut) for (size_t i = 0; i < b.rooms.room.size(); i++) if (b.rooms.room[i] == room) b.rooms.seen[i] = now; q->has = false; q->next = now + 100; }
        }
        if (first && armed && t.going && q->has) EntryPlan(t.squad, t);
        if (!q->entry.on) { if (t.going) Eyes(h, t); else Watch(h, t); }
    }
}
// Client side. The game lets a player select and command only humans whose template says GOODGUY. On the PC of the player
// who owns a taken-over enemy, that enemy gets a copy of its template with that type. On the other PCs it stays an enemy,
// and is not marked as controllable: the game would light up the fog around it.
static const void* PlayerTemplate(const void* t) {
    static std::vector<std::pair<const void*, uint8_t*>> made;             // client thread only; as many as enemy types
    uint8_t* c = nullptr; for (auto& m : made) if (m.first == t) c = m.second;
    if (!c) { c = (uint8_t*)HeapAlloc(GetProcessHeap(), 0, SIZE_Human_Template); if (!c) return t; made.push_back({t, c}); }
    memcpy(c, t, SIZE_Human_Template); At<int>(c, OFF_Human_Template_type) = 0;   // copied again: the game may have reloaded it
    return c;
}
// Human_Client::Init gives a path to draw and edit only to humans whose template says GOODGUY at that moment. Without one
// every order is dropped. Same buffers and sizes here (checked by tools/gen_offsets.py), once per enemy.
static void MakePath(void* h) {
    uint8_t* first = (uint8_t*)h + OFF_Human_Client_m_path;
    if (At<void*>(first, OFF_Path_m_waypointsRenderObject)) return;
    for (int k = 0; k < 2; k++) {
        uint8_t* p = k ? (uint8_t*)h + OFF_Human_Client_m_pathBranch : first; int points = k ? 1850 : 7400;
        At<int>(p, OFF_Path_m_maxPoints) = points;
        for (int g = 0; g < 2; g++) (&At<void*>(p, OFF_Path_m_waypointsRenderObject))[g] = ((void* (*)(void*, int))(g_base + RVA_CreatePathGeometry))(nullptr, points);   // uses the global renderer
        ((void (*)(void*, int))(g_base + RVA_WaypointsResize))(p, points / 2);
        At<int>(p, OFF_Waypoints_m_vPoints + 16) = At<int>(p, OFF_Waypoints_m_vParams + 16) = 0;
        At<int>(p, OFF_Waypoints_m_iCurrentIndex) = At<int>(p, OFF_Waypoints_m_waitTime) = 0; At<bool>(p, OFF_Waypoints_m_bLoopable) = false;
    }
    int& color = At<int>(h, OFF_Human_Client_m_assignedColorIndex); if (!color) color = ++At<int>(g_base, RVA_ColoredPaths);
}
// The sniper button, its aiming, its line and the part of the map it lights up all start from the client's list of
// snipers. On the PC of the player who commands the enemies they are taken out of it, as if the map had none.
static void HideSnipers() {
    uint8_t* head = g_base + RVA_SniperClientList; uint8_t* node = At<uint8_t*>(head, 8); int n = 0;
    for (; node && node != head && n < 64; n++) {
        uint8_t* next = At<uint8_t*>(node, 8); uint8_t* prev = At<uint8_t*>(node, 16); if (!next || !prev) break;
        At<uint8_t*>(next, 16) = prev; At<uint8_t*>(prev, 8) = next;
        At<uint8_t*>(node, 0) = At<uint8_t*>(node, 8) = At<uint8_t*>(node, 16) = node;   // alone, as after the game's own Remove
        node = next;
    }
    if (n) Log("npc mode: %d snipers hidden on this PC, they belong to the other side", n);
}
static void (*oClientNewState)(void*, const void*);
static void hClientNewState(void* h, const void* state) {                 // the owner has just been read from the same snapshot
    const void*& t = At<const void*>(h, OFF_Entity_Common_m_pTemplate); int owner = At<int>(h, OFF_Human_Client_m_ownerMask);
    void* gc = *(void**)(g_base + RVA_pGameClient);
    if (!g_clientPvp || !gc || !t || !OnePlayer(owner) || At<int>(t, OFF_Human_Template_type) != 1 || !At<bool>(state, OFF_sHumanState_controlable)) return oClientNewState(h, state);
    if (owner >> At<int>(gc, OFF_GameClient_m_server + OFF_GameClient_Server_clientIndex) & 1) {
        t = PlayerTemplate(t); At<bool>(h, OFF_Human_Client_m_isControlable) = true;   // already set: no "VIP activated" voice and effect
        MakePath(h); HideSnipers();
        static std::atomic<bool> d; Once(d, "npc mode: an enemy can be commanded on this PC");
        return oClientNewState(h, state);
    }
    alignas(8) uint8_t copy[SIZE_sHumanState]; memcpy(copy, state, sizeof copy); At<bool>(copy, OFF_sHumanState_controlable) = false;
    oClientNewState(h, copy);
}
// The "ready" button without any troop placed: for the player who has no slot to use, because the enemies are theirs.
static bool AllowEmptyDeploy() {
    if (!g_pvpMode || !g_allBlocked) return false;
    Log("ready: sent without troops, every deploy slot belongs to the other players"); return true;
}

// --- The host's setup panel on the deploy screen: the mode, the players with their team or part, and the start areas,
// which are shown on the map while the panel is open. The host drags an area to where it should be, or clicks it to give
// it to the next side. All of it are items of the game's own GUI, made with its XML loader inside #HUD_Deploy, so they
// come and go with that screen. The other players read the mode and the teams in the chat. Everything can change until
// somebody is ready.
enum { B_OPEN, B_CLOSE, B_MODE, B_LEFT = B_MODE + 4, B_RIGHT = B_LEFT + PLAYERS, B_RESET = B_RIGHT + PLAYERS, B_AREA, B_COUNT = B_AREA + MAX_AREAS };
enum { T_ABOUT, T_AREAS, T_NAME, T_NOTE = T_NAME + PLAYERS, T_COUNT = T_NOTE + PLAYERS };
constexpr int MODE_AT[4] = {0, 3, 1, 2}, MAX_MARKS = 80;                // the mode of each button, as npcmode in the ini; marks: slots the host cannot see
constexpr float PANEL_W = 740, PANEL_H = 1000;
static std::string UiName(const char* what, int i) { return "PVP_" + std::string(what) + std::to_string(i); }
static std::string ButtonXml(const std::string& name, float x, float y, int w, int h, const char* text, const char* extra = "") {
    char b[1200]; auto face = [&](const char* back, const char* front) {
        char f[420]; snprintf(f, sizeof f, "<RenderObject2D texture=\"data/textures/gui/square.tga\" color=\"%s\" sizeX=\"%d\" sizeY=\"%d\"/><ButtonText origin=\"0 0\" text=\"%s\" align=\"c\" font=\"header_5\" textColor=\"%s\"/>", back, w, h, text, front); return std::string(f); };
    snprintf(b, sizeof b, "<Button name=\"%s\" origin=\"%g %g\"%s>%s<OnHover>%s</OnHover></Button>", name.c_str(), x, y, extra, face("211e1de6", "f97b03").c_str(), face("f97b03", "211e1d").c_str()); return b;
}
static std::string TextXml(const std::string& name, float x, float y, const char* font, const char* color, const char* text, const char* extra = "") {
    char b[400]; snprintf(b, sizeof b, "<StaticText name=\"%s\" origin=\"%g %g\" align=\"l\" text=\"%s\" font=\"%s\" textColor=\"%s\"%s/>", name.c_str(), x, y, text, font, color, extra); return b;
}
static std::string ImageXml(const std::string& name, float x, float y, float w, float h, const char* color, const char* extra = "") {
    char b[400]; snprintf(b, sizeof b, "<StaticImage name=\"%s\" origin=\"%g %g\"%s><RenderObject2D texture=\"data/textures/gui/square.tga\" color=\"%s\" sizeX=\"%g\" sizeY=\"%g\"/></StaticImage>", name.c_str(), x, y, extra, color, w, h); return b;
}
static std::string PanelXml() {                                        // later items lie on top; inside the panel 0 0 is its top left corner
    std::string x = "<Item name=\"PVP_Marks\" hidden=\"true\">"; for (int i = 0; i < MAX_MARKS; i++) x += ImageXml(UiName("Mark", i), 0, 0, 26, 26, "ffffffc0", " hidden=\"true\""); x += "</Item>";
    for (int i = 0; i < MAX_AREAS; i++) x += ButtonXml(UiName("Button", B_AREA + i), 0, 0, (int)LABEL_W, (int)LABEL_H, "-", " hidden=\"true\" tooltip=\"@pvp_area\"");
    x += ButtonXml(UiName("Button", B_OPEN), 0, 0, (int)PANEL_W, 56, "-");
    x += "<Item name=\"PVP_Panel\" origin=\"0 0\" hidden=\"true\">" + ImageXml("PVP_Back", PANEL_W / 2, -PANEL_H / 2, PANEL_W, PANEL_H, "141210f2", " stealFocus=\"true\"") + ImageXml("PVP_Line", PANEL_W / 2, -3, PANEL_W, 6, "f97b03");
    x += TextXml("PVP_Title", 24, -52, "header_4", "f97b03", "PVP SETUP") + ButtonXml(UiName("Button", B_CLOSE), 630, -50, 180, 52, "DONE");
    x += TextXml("PVP_Head1", 24, -116, "header_5", "f0e3cc", "MODE");
    static const char* const mode[4] = {"FREE FOR ALL", "TEAM VS TEAM", "TERRORISTS", "CO-OP"};
    for (int i = 0; i < 4; i++) x += ButtonXml(UiName("Button", B_MODE + i), i % 2 ? 547 : 193, i / 2 ? -238 : -172, 338, 56, mode[i]);
    x += TextXml(UiName("Text", T_ABOUT), 24, -306, "paragraph_2", "cec3b0", "-", " wordWrap=\"true\" sizeX=\"690\" sizeY=\"70\"");
    x += TextXml("PVP_Head2", 24, -372, "header_5", "f0e3cc", "PLAYERS");
    for (int p = 0; p < PLAYERS; p++) {
        const float y = -430.f - 64 * p;
        x += ImageXml(UiName("Row", p), PANEL_W / 2, y, 692, 56, "2b2623e6", " hidden=\"true\"") + ImageXml(UiName("Chip", p), 30, y, 12, 56, "ffffff", " hidden=\"true\"");
        x += TextXml(UiName("Text", T_NAME + p), 54, y, "header_5", "f0e3cc", "-") + TextXml(UiName("Text", T_NOTE + p), 420, y, "paragraph_2", "cec3b0", "-");
        x += ButtonXml(UiName("Button", B_LEFT + p), 482, y, 150, 48, "-") + ButtonXml(UiName("Button", B_RIGHT + p), 638, y, 150, 48, "-");
    }
    x += TextXml("PVP_Head3", 24, -696, "header_5", "f0e3cc", "START AREAS");
    x += TextXml("PVP_Help", 24, -762, "paragraph_2", "cec3b0", "Drag an area on the map to move it.&#xA;Click it to give it to the next player or team.", " wordWrap=\"true\" sizeX=\"690\" sizeY=\"76\"");
    x += TextXml(UiName("Text", T_AREAS), 24, -852, "paragraph_2", "f0e3cc", "-", " wordWrap=\"true\" sizeX=\"690\" sizeY=\"76\"");
    return x + ButtonXml(UiName("Button", B_RESET), 193, -946, 338, 56, "RESET AREAS") + "</Item>";
}
static void* FindItem(const char* name) { return ((void* (*)(void*, const char*))(g_base + RVA_FindItem))(nullptr, name); }   // uses the global manager
static void* FindIn(void* parent, const char* name) {                  // GUI::Item::FindChild; a HashedString is its text and its FNV-1a hash
    struct { const char* text; uint32_t hash; } h{nullptr, 0x811c9dc5}; for (const char* c = name; *c; c++) h.hash = (h.hash ^ (uint8_t)*c) * 0x1000193;
    return ((void* (*)(void*, const void*))(g_base + RVA_FindChild))(parent, &h);
}
template <class F> static void EachChild(void* item, F f) {            // in the order of the XML; f returns false to stop
    uint8_t* head = (uint8_t*)item + OFF_GUI_Item_m_children; uint8_t* node = At<uint8_t*>(head, 8);
    for (int i = 0; node && node != head && i < 1000; i++) { void* c = At<void*>(node, 0x18); if (!c || !f(c)) break; node = At<uint8_t*>(c, 8 + 8); }
}
static bool MakePanel() {
    uint8_t* parent = (uint8_t*)FindItem("#HUD_Deploy"); if (!parent) return false;
    const std::string xml = PanelXml(); alignas(16) uint8_t doc[SIZE_tinyxml2_XMLDocument];
    ((void* (*)(void*, bool, int))(g_base + RVA_XmlCtor))(doc, true, 0);
    char* text = ((char* (*)(size_t))(g_base + RVA_OperatorNewArray))(xml.size() + 1); memcpy(text, xml.c_str(), xml.size() + 1);   // the document frees it
    bool ok = ((int (*)(void*, char*, int))(g_base + RVA_XmlLoad))(doc, text, (int)xml.size()) == 0;
    void* first = ok ? At<void*>(doc, 0x38) : nullptr;                 // the items are the document's own children
    if (first) ((int (*)(void*, void*, void*))(g_base + RVA_MergeItems))(first, parent + OFF_GUI_Item_m_children, parent);
    ((void (*)(void*))(g_base + RVA_XmlDtor))(doc);
    return first != nullptr;
}
static bool ModeOpen(void* gs) {                                       // everybody connected is still deploying
    int m = ConnectedPlayers(gs); return m && (int)(At<unsigned>(gs, OFF_GameCommon_m_gameFlags) >> 9 & 0xf & m) == m;
}
// Colours are RGBA bytes, as in the game's files.
constexpr uint32_t Rgba(uint32_t rgb, uint32_t a = 0xff) { return (rgb >> 16 & 0xff) | (rgb & 0xff00) | (rgb & 0xff) << 16 | a << 24; }
constexpr uint32_t ORANGE = 0xf97b03, DARK = 0x1a1716, NOBODY = 0x9a9287, SIDE_COLOR[PLAYERS] = {0x4db3ff, 0xff5f4a, 0x6fdc5a, 0xffd23c};
static void Paint(void* render, uint32_t c) { for (int i = 0; i < 4; i++) At<uint32_t>(render, OFF_RenderObject2D_quad + i * SIZE_Render_Vertex3D + OFF_Render_Vertex3D_color) = c; }
static void PaintButton(void* b, bool chosen, uint32_t rgb) {           // chosen: filled with its colour, as every button is under the cursor
    for (int state = 0; state < 3; state++) {
        const bool full = state || chosen; Paint((uint8_t*)b + OFF_GUI_Button_m_renderObjects + state * SIZE_RenderObject2D, full ? Rgba(rgb) : Rgba(0x211e1d, 0xe6));
        if (void* t = At<void*>(b, OFF_GUI_Button_m_pStaticText + state * 8)) At<uint32_t>(t, OFF_GUI_StaticText_m_textRenderObject + OFF_GUI_sTextRenderObject_color) = full ? Rgba(DARK) : Rgba(rgb);
    }
}
static void PaintImage(void* i, uint32_t c) { Paint((uint8_t*)i + OFF_GUI_StaticImage_m_renderObject, c); }
static void PlaceItem(void* item, float x, float y) { const float to[2] = {x, y}; uint64_t q; memcpy(&q, to, 8); ((void (*)(void*, uint64_t))(g_base + RVA_SetLocalOrigin))(item, q); }
static void Show(void* item, bool on) { if (item && At<bool>(item, OFF_GUI_Item_m_hidden) == on) SetVisible(item, on); }
// npcmode in the ini: 0 = free for all, 1 = terrorists, 2 = co-op, 3 = team vs team.
static int Mode() { return g_npcMode ? 1 : g_coop ? 2 : g_tvt ? 3 : 0; }
static void* g_button[B_COUNT];                                       // only ever compared or used right after FindIn
static bool g_panel = true;                                           // the panel is open; from here to OnButton client thread only
static struct { int area = -1, serial = 0, version = 0; bool moved = false; float at[2] = {}, label[2] = {}; Spot from{}, middle{}; } g_drag;
static Spot MapUnder(void* gui, const float* cursor) { float v[3] = {}; ((void* (*)(void*, float*, float, float))(g_base + RVA_GUIToMap))(gui, v, cursor[0], cursor[1]); return {v[0], v[2]}; }
// The area whose label the host holds down follows the cursor. The server's thread moves the slots, as far as the ground allows.
static void DragArea(void* gui, const AreaView& v) {
    auto& d = g_drag; const float* c = &At<float>(*(void**)(g_base + RVA_pGUIManager), OFF_GUIManager_m_cursor); int held = -1;
    for (int a = 0; v.on && a < (int)v.areas.size() && a < MAX_AREAS; a++) if (void* b = g_button[B_AREA + a]) if (!At<bool>(b, OFF_GUI_Item_m_hidden) && At<bool>(b, OFF_GUI_Button_m_hasFocus)) held = a;
    if (held < 0 || (d.area >= 0 && (held != d.area || d.version != v.version))) { if (d.area >= 0 && d.moved) Log("start areas: area %d moved to (%.1f, %.1f)%s, %.1f m between sides", d.area + 1, d.area < (int)v.areas.size() ? v.areas[d.area].x : 0, d.area < (int)v.areas.size() ? v.areas[d.area].z : 0, v.noRoom ? ", the last place had no room" : "", v.apart); d.area = -1; return; }
    if (d.area < 0) {
        d.area = held; d.serial++; d.version = v.version; d.moved = false; d.at[0] = c[0]; d.at[1] = c[1]; d.from = MapUnder(gui, c); d.middle = AreaMiddle(v.slots, held);
        memcpy(d.label, &At<float>(g_button[B_AREA + held], OFF_GUI_Item_m_globalOrigin), 8); return;
    }
    if (!d.moved && hypotf(c[0] - d.at[0], c[1] - d.at[1]) < 12) return;   // still a click
    d.moved = true; const Spot now = MapUnder(gui, c); Choice lock;
    g_areaMove.area = d.area; g_areaMove.serial = d.serial; g_areaMove.version = d.version; g_areaMove.to = {d.middle.x + now.x - d.from.x, d.middle.z + now.z - d.from.z};
}
// Puts the label of every area next to its slots, where the map shows them now, and a mark on every slot this PC does not show.
static void PlaceAreaLabels(void* gui, void* parent, const AreaView& v, bool allMine) {
    const float* base = &At<float>(parent, OFF_GUI_Item_m_globalOrigin); const void* m = *(void**)(g_base + RVA_pGUIManager);
    const float w = At<int>(m, OFF_GUIManager_m_width) * .5f, h = At<int>(m, OFF_GUIManager_m_height) * .5f;   // the middle of the screen is 0 0
    auto at = [&](float x, float z) { const float p[3] = {x, 0, z}; std::pair<float, float> g; ((void* (*)(void*, float*, const float*))(g_base + RVA_MapToGUI))(gui, &g.first, p); return g; };
    std::vector<LabelSlot> slots; for (auto& s : v.slots) { auto g = at(s.x, s.z); slots.push_back({g.first, g.second, s.zone}); }
    const auto o = at(0, 0), one = at(1, 0); const float metre = hypotf(one.first - o.first, one.second - o.second), big = 1e6f;
    // The panel, the start button, the troops on the right and the edges of the screen stay free.
    const std::vector<LabelBox> keep{{-w, -h, -w + PANEL_W + 30, base[1] + 50 + PANEL_H}, {-60, -h, 60, base[1] + 60}, {w - 420, -big, big, big}, {-big, -big, -w + 6, big}, {-big, -big, big, -h + 6}, {-big, h - 6, big, big}};
    const float* c = &At<float>(m, OFF_GUIManager_m_cursor);
    for (auto l : PlaceLabels(slots, std::min((int)v.areas.size(), MAX_AREAS), metre * .55f, keep)) if (void* b = g_button[B_AREA + l.area]) {
        if (g_drag.moved && g_drag.area == l.area) { l.x = g_drag.label[0] + c[0] - g_drag.at[0]; l.y = g_drag.label[1] + c[1] - g_drag.at[1]; }   // in the hand
        PlaceItem(b, l.x - base[0], l.y - base[1]);
    }
    void* marks = FindIn(parent, "PVP_Marks"); if (!marks) return;
    size_t i = 0;
    EachChild(marks, [&](void* mark) {
        const int side = i < slots.size() && slots[i].area >= 0 && slots[i].area < (int)v.areas.size() ? v.areas[slots[i].area].side : -1; const bool on = i < slots.size() && !allMine && !(side >= 0 && v.side[side] & 1);
        if (on) { PlaceItem(mark, slots[i].x - base[0], slots[i].y - base[1]); PaintImage(mark, Rgba(side < 0 ? NOBODY : SIDE_COLOR[v.teams ? side : __builtin_ctz(v.side[side])], 0xd0)); }
        Show(mark, on); i++; return true;
    });
}
static void UpdatePanel(void* gui) {                                    // client thread, every frame of the deploy screen
    static char shown[B_COUNT + T_COUNT][160]; static bool failed = false;
    void* gs = Server(); const bool host = gs && ModeChoice(gs) && !failed;
    for (auto& b : g_button) b = nullptr;
    void* parent = FindItem("#HUD_Deploy"); if (!parent) return;
    void* panel = FindIn(parent, "PVP_Panel");
    if (!panel && host) {
        if (!MakePanel() || !(panel = FindIn(parent, "PVP_Panel"))) { failed = true; Log("WARNING setup panel: cannot be made, use npcmode in the ini"); return; }
        for (auto& t : shown) t[0] = 0;
        Log("setup panel: made");
    }
    if (!panel) return;
    const bool open = host && ModeOpen(gs), full = open && g_panel;      // nothing can change once somebody is ready
    for (int i = 0; i < B_COUNT; i++) g_button[i] = FindIn(i == B_OPEN || i >= B_AREA ? parent : panel, UiName("Button", i).c_str());
    char text[B_COUNT + T_COUNT][160] = {}; auto label = [&](int t) -> char* { return text[B_COUNT + t]; };
    uint32_t color[B_COUNT]; bool chosen[B_COUNT] = {}, row[PLAYERS] = {}; uint32_t chip[PLAYERS] = {}; for (auto& c : color) c = ORANGE;
    AreaView view; const int mode = Mode();
    static const char* const name_[4] = {"FREE FOR ALL", "TERRORISTS", "CO-OP", "TEAM VS TEAM"};
    if (host && !full) snprintf(text[B_OPEN], 160, open ? "PVP SETUP: %s" : "%s, SOMEBODY IS READY", name_[mode]);
    if (full) {
        const bool teams = TeamsOn(gs) && !g_npcMode && !g_coop, alone = !SomeoneElseConnected(gs) && !g_pretend; int players = Players(gs), team[PLAYERS]; char name[17];
        { Choice lock; memcpy(team, g_team, sizeof team); if (!g_coop) view = g_areaView; }
        static const char* const about[4] = {"Everyone for themselves: the last player with troops standing wins.", "One player commands every enemy of the map, the others attack.", "The game's own co-op: everybody together against the enemies of the map.",
            "Two teams: teammates share what they see and their plans, and win together."};
        strcpy(label(T_ABOUT), about[mode]); strcpy(text[B_CLOSE], "DONE"); if (view.moved) strcpy(text[B_RESET], "RESET AREAS");
        for (int i = 0; i < 4; i++) { strcpy(text[B_MODE + i], name_[MODE_AT[i]]); chosen[B_MODE + i] = MODE_AT[i] == mode; }
        for (int p = 0; p < PLAYERS; p++) {
            row[p] = players >> p & 1 || (alone && p == 1); if (!row[p]) continue;
            NameOf(gs, p, name); strcpy(label(T_NAME + p), alone && p == 1 && !g_npcMode ? "OPPONENT" : name); chip[p] = SIDE_COLOR[teams ? team[p] : p];
            int areas = 0, slots = 0; for (auto& a : view.areas) if (a.side >= 0 && view.side[a.side] >> p & 1) { areas++; slots += a.slots; }
            if (g_npcMode) { const bool t = Terrorist(gs) == p; strcpy(text[B_RIGHT + p], t ? "TERRORIST" : "ATTACKER"); chosen[B_RIGHT + p] = t; }
            else if (teams) for (int t = 0; t < 2; t++) { const int i = (t ? B_RIGHT : B_LEFT) + p; snprintf(text[i], 160, "TEAM %c", 'A' + t); chosen[i] = team[p] == t; color[i] = SIDE_COLOR[t]; }
            else if (alone && p == 1) { if (!g_coop) { strcpy(text[B_LEFT + p], "BOT"); chosen[B_LEFT + p] = g_bot; strcpy(text[B_RIGHT + p], "NONE"); chosen[B_RIGHT + p] = !g_bot; } else row[p] = false, label(T_NAME + p)[0] = 0; }
            else if (view.on && !g_coop) snprintf(label(T_NOTE + p), 160, "%d area%s, %d troops", areas, areas == 1 ? "" : "s", slots);
        }
        if (view.noRoom && g_drag.area >= 0) strcpy(label(T_AREAS), "No room there: a wall, or no way to walk to it.");
        else if (view.on && view.attack) snprintf(label(T_AREAS), 160, "The attackers may use all %d places.", (int)view.slots.size());
        else if (view.on) snprintf(label(T_AREAS), 160, "%d areas for %d troops. Closest opponents: %.0f m apart.", (int)view.areas.size(), (int)view.slots.size(), view.apart);
        else strcpy(label(T_AREAS), g_coop ? "Co-op uses the places of the map." : __builtin_popcount(players) < 2 ? "They appear when there is an opponent." : "This map has too few places for so many sides: everybody may use all of them.");
        for (int a = 0; view.on && a < (int)view.areas.size() && a < MAX_AREAS; a++) {
            const auto& v = view.areas[a]; const int i = B_AREA + a; if (v.side < 0) { strcpy(name, "nobody"); color[i] = NOBODY; }
            else if (view.attack) { strcpy(name, "ATTACKERS"); color[i] = ORANGE; }
            else if (view.teams) { snprintf(name, sizeof name, "TEAM %c", 'A' + v.side); color[i] = SIDE_COLOR[v.side]; }   // neither team is ever empty, so a side is a team
            else { const int p = __builtin_ctz(view.side[v.side]); NameOf(gs, p, name); color[i] = SIDE_COLOR[p]; }
            if (view.noRoom && g_drag.area == a) color[i] = 0xff2a1a;
            snprintf(text[i], 160, "%s (%d)", name, v.slots);
        }
    }
    const void* m = *(void**)(g_base + RVA_pGUIManager); const float* base = &At<float>(parent, OFF_GUI_Item_m_globalOrigin); const float left = -At<int>(m, OFF_GUIManager_m_width) * .5f + 24;
    PlaceItem(panel, left - base[0], 28 + PANEL_H - 60); if (g_button[B_OPEN]) PlaceItem(g_button[B_OPEN], left + PANEL_W / 2 - base[0], 0);
    Show(panel, full); Show(FindIn(parent, "PVP_Marks"), full && view.on);
    for (int i = 0; i < B_COUNT + T_COUNT; i++) {
        void* it = i < B_COUNT ? g_button[i] : FindIn(panel, UiName("Text", i - B_COUNT).c_str()); if (!it) continue;
        if (text[i][0] && strcmp(shown[i], text[i])) { strcpy(shown[i], text[i]); ((void (*)(void*, const char*))(g_base + (i < B_COUNT ? RVA_ButtonText : RVA_StaticTextSet)))(it, text[i]); }
        if (i < B_COUNT) PaintButton(it, chosen[i], color[i]);
        Show(it, text[i][0] != 0);
    }
    for (int p = 0; p < PLAYERS; p++) { void *r = FindIn(panel, UiName("Row", p).c_str()), *c = FindIn(panel, UiName("Chip", p).c_str()); Show(r, row[p]); Show(c, row[p]); if (c && row[p]) PaintImage(c, Rgba(chip[p])); }
    DragArea(gui, view); if (view.on) PlaceAreaLabels(gui, parent, view, g_solo && g_pretend && !g_zoneTest);
}
static void SetIni(const wchar_t* key, int v) {
    wchar_t p[MAX_PATH + 32], t[16]; swprintf(p, MAX_PATH + 32, L"%ls\\dk2pvp.ini", g_dir); swprintf(t, 16, L"%d", v); WritePrivateProfileStringW(L"dk2pvp", key, t, p);
}
static void SetMode(int m) { g_npcMode = m == 1; g_coop = m == 2; g_tvt = m == 3; }
static void OnButton(int i) {
    void* gs = Server(); if (!gs || !ModeChoice(gs)) return;
    if (!ModeOpen(gs)) { Log("setup panel: locked, somebody is ready"); return; }
    if (i == B_OPEN || i == B_CLOSE) { g_panel = i == B_OPEN; return; }
    if (i == B_RESET) { Choice lock; g_areaReset = true; return; }        // the server's thread does it, and hands an area over
    if (i >= B_AREA) { if (g_drag.moved && g_drag.area == i - B_AREA) return; Choice lock; if (g_areaClicks.size() < 32) g_areaClicks.push_back(i - B_AREA); return; }   // let go after moving it
    const int p = i >= B_RIGHT ? i - B_RIGHT : i - B_LEFT, right = i >= B_RIGHT;
    if (i < B_LEFT) { SetMode(MODE_AT[i - B_MODE]); SetIni(L"npcmode", MODE_AT[i - B_MODE]); }
    else if (g_npcMode) g_terrorist = p;
    else if (TeamsOn(gs) && !g_coop) {
        char who[2][16]; { Choice lock; if (g_team[p] != right) ToggleTeam(g_team, Players(gs), p); for (int t = 0; t < 2; t++) PlayersText(who[t], TeamMask(g_team, Players(gs), t)); }
        Log("mode: teams %s vs %s", who[0], who[1]);
    } else {                                                             // alone without the map's enemies as a side: a bot, or the game's normal rules
        if (g_coop || g_pretend || SomeoneElseConnected(gs)) return;
        g_bot = !right; Log("mode: opponent %s", g_bot ? "bot" : "none"); SetIni(L"bot", g_bot);
    }
    if (g_npcMode) Log("mode: terrorists, terrorist=player %d", Terrorist(gs) + 1); else Log("mode: %s", g_coop ? "co-op" : g_tvt ? "team vs team" : "free for all");
    g_clickedAt = GetTickCount(); g_tellMode = true;                    // written by the server's thread
}
static void (*oButtonUp)(void*, uint64_t);
static void hButtonUp(void* b, uint64_t cursor) {                      // GUI::Button::OnCursorUp; the cursor is a Vector2 in one register
    int mine = -1; for (int i = 0; b && i < B_COUNT; i++) if (b == g_button[i]) mine = i;
    bool click = mine >= 0 && At<bool>(b, OFF_GUI_Button_m_hasFocus) && ((bool (*)(const void*, uint64_t))(*(void***)b)[0xa0 / 8])(b, cursor);   // IsGlobalPointInside
    oButtonUp(b, cursor);
    if (click) OnButton(mine);
}
static uint8_t* BuildEmptyDeployPatch() {
    uint8_t* mem = AllocNear(g_base + RVA_EmptyDeploy, 0x1000); if (!mem) return nullptr;
    uint8_t* end = EmitOrDecision(mem, SIG_EmptyDeploy, 3, 5, g_base + RVA_EmptyDeploySend, g_base + RVA_EmptyDeployRefuse, (void*)AllowEmptyDeploy, [](uint8_t*&) {});
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return nullptr;
    FlushInstructionCache(GetCurrentProcess(), mem, end - mem);
    return mem;
}
// The chosen player gets the enemies (Terrorist). Alone with solotest=1 the other side stands still: the troops the host
// deployed when the host commands the enemies, the enemies when the host attacks. True: the match is on.
static bool StartNpcMatch(void* gs) {
    int owners = 0, troops = 0;
    EachTroop(gs, [&](void* h) { if (At<bool>(h, OFF_Human_Server_m_isControlable) && OnePlayer(Owner(h)) && Health(h) > 0) { owners |= Owner(h); troops++; } });
    int npc = 1 << Terrorist(gs); bool bot = owners == 1 && BotWanted(gs), solo = bot || (g_solo && owners == 1 && !SomeoneElseConnected(gs));
    if (!owners || (!solo && (!g_pvpMode || !(owners & ~npc) || !SomeoneElseConnected(gs)))) { Log("npc mode: off, nobody deployed troops against the enemies (with troops=%d, terrorist=%d)", owners, npc); return false; }
    int n = TakeOverEnemies(gs, npc);
    if (!n) { Log("npc mode: off, the map has no enemies"); return false; }
    if (solo && npc == 1) EachTroop(gs, [](void* h) { if (Owner(h) == 1 && At<int>(At<void*>(h, OFF_Entity_Common_m_pTemplate), OFF_Human_Template_type) == 0) At<int>(h, OFF_Human_Server_m_ownerMask) = 2; });
    g_npcOwner = npc; g_soloSplit = solo && !bot; SetPvp(true);
    Log("NPC MODE ON%s: player %d commands %d enemies against %d troops (owners=%d)", bot ? " (against a bot)" : solo ? " (solo test)" : "", PlayerNumber(npc), n, troops, solo && npc == 1 ? 2 : owners);
    ClearOpposingPaths(gs);
    if (bot) BotStart(gs);
    if (!solo) CheckVersions(gs);
    return true;
}

// After deploy. Real PvP (pvp=1): the players who deployed troops are the sides, in team vs team together with their team; it needs at least two of them.
// Otherwise, solo test (solotest=N, nobody else connected): the host's troops are divided among N players (1 means 2).
static void StartMatch(void* gs) {
    if (g_tellMode.exchange(false)) AnnounceMode(gs);                    // the last click may still wait
    SetPvp(false); g_soloSplit = false; g_npcOwner = 0; g_loggedAlive = -1; g_botState.on = false;
    memset(g_attackedAt, 0, sizeof g_attackedAt);
    g_vis.gs = nullptr;                                               // events: forget who vanished when in the last match
    if (!g_pvpMode && !g_solo) return;
    if (At<bool>(gs, OFF_GameServer_m_isCampaignMap)) { Log("pvp/solo test skipped: campaign mission"); return; }
    if (g_coop) {                                                     // vision, plans, pauses, win and lose are all the game's own
        int troops[5] = {}; EachTroop(gs, [&](void* h) { if (OnePlayer(Owner(h)) && Health(h) > 0) troops[PlayerNumber(Owner(h))]++; });
        Log("CO-OP ON: normal rules, troops per player 1:%d 2:%d 3:%d 4:%d", troops[1], troops[2], troops[3], troops[4]); return;
    }
    if (g_npcMode && StartNpcMatch(gs)) return;
    if (g_pvpMode) {
        int owners = 0, troops[5] = {};
        EachTroop(gs, [&](void* h) {
            if (!At<bool>(h, OFF_Human_Server_m_isControlable) || !OnePlayer(Owner(h)) || Health(h) <= 0) return;
            owners |= Owner(h); troops[PlayerNumber(Owner(h))]++;
        });
        if (owners && !OneSide(owners)) {
            char who[2][16] = {}; int first = Side(owners & -owners); PlayersText(who[0], first); PlayersText(who[1], owners & ~first);
            SetPvp(true);
            Log("PVP ON (%s): troops per player 1:%d 2:%d 3:%d 4:%d; %s against %s", TeamsOn(gs) ? "team vs team" : "free for all", troops[1], troops[2], troops[3], troops[4], who[0], who[1]);
            ClearOpposingPaths(gs);
            if (owners == (1 | BOT_OWNER) && BotWanted(gs)) BotStart(gs); else CheckVersions(gs);
            return;
        }
        Log("pvp mode: only one side deployed troops (owners=%d), normal rules", owners);
    }
    if (!g_solo) return;
    if (SomeoneElseConnected(gs)) { Log("solo test skipped: another player is connected"); return; }
    auto mine = [](void* h) { return Owner(h) == 1 && At<bool>(h, OFF_Human_Server_m_isControlable); };
    int count[4] = {}; const bool zones = g_pretend && !g_zones.areas.empty() && !g_npcMode;
    // Every troop goes to the side that owns the area it stands in, and there to the player with the fewest; when that
    // leaves only one side with troops, to the players in turn. solotest=1: two players, and the areas of the map cut in two.
    auto& slots = zones ? g_zones.slots : g_soloSlots; bool areas = zones || MakeZones(slots, 2).distance >= 4; int used = 0;
    const int players = g_pretend ? (1 << g_pretend) - 1 : 3;
    auto owners = [&](void* h) {
        const float* o = &At<float>(h, OFF_Entity_Common_m_origin); float best = 1e9f; int m = 0;
        for (auto& s : slots) { float d = hypotf(s.x - o[0], s.z - o[2]); if (d < best) { best = d; int k = zones ? SlotSide(s) : s.zone; m = k < 0 ? 0 : zones ? g_zones.side[k] : 1 << k; } }
        return m & players ? m & players : players;
    };
    if (areas) EachTroop(gs, [&](void* h) { if (mine(h)) used |= owners(h); });
    areas = used && !OneSide(used);
    std::vector<void*> troops; EachTroop(gs, [&](void* h) { if (mine(h)) troops.push_back(h); });
    for (void* h : troops) {
        int m = areas ? owners(h) : players, to = -1; for (int p = 0; p < 4; p++) if (m >> p & 1 && (to < 0 || count[p] < count[to])) to = p;
        count[to]++; At<int>(h, OFF_Human_Server_m_ownerMask) = 1 << to;
    }
    int all = 0; for (int p = 0; p < 4; p++) if (count[p]) all |= 1 << p;
    if (!all || OneSide(all)) {
        for (void* h : troops) At<int>(h, OFF_Human_Server_m_ownerMask) = 1;
        Log("solo test skipped: deploy at least 2 troops, for two sides"); return;
    }
    g_soloSplit = true; SetPvp(true); Log("SOLO TEST ON: %d troops for player 1, %d for player 2, %d for player 3, %d for player 4 (%s, %s)", count[0], count[1], count[2], count[3], areas ? "by start area" : "in turn", TeamsOn(gs) ? "team vs team" : "free for all");
    ClearOpposingPaths(gs);
}
static void (*oOnDeployFinished)(void*);
static void hOnDeployFinished(void* gs) { DeployBotTeam(gs); oOnDeployFinished(gs); StartMatch(gs); DumpHumans("mission start"); }

static void (*oOnClientConnected)(void*, void*, const char*);
static void hOnClientConnected(void* gs, void* c, const char* name) {
    unsigned i = At<unsigned>(c, OFF_sClient_index);
    if (i < 4) { ForgetClient((int)i); g_peerVersion[i][0] = 0; }
    if (i != 0 && g_soloSplit) {                                   // the solo split never runs with someone else in
        g_soloSplit = false; SetPvp(false);
        EachTroop(gs, [](void* h) { if (OnePlayer(Owner(h))) At<int>(h, OFF_Human_Server_m_ownerMask) = 1; });
        Log("SOLO TEST OFF: another player connected, troops restored");
    }
    oOnClientConnected(gs, c, name);
    Log("client connected: index=%u state=%d", i, At<int>(c, OFF_sClient_state)); // no player name on purpose
}
// Win rule in PvP: the mission goes on while troops of at least two sides are alive, whatever the map's own
// objectives say; it ends when one side is left or nobody is (a draw, state 2 for everyone). With one side left the
// result depends on who looks at it: the end of the mission runs once per group of clients (see hEvaluateWinLose),
// and t_endPhase says which group this run is for. Outside such a run (it never happens in PvP, but just in case)
// the winner's result goes to everyone, as before.
enum { END_ALL, END_DEFEAT, END_VICTORY };
static thread_local int t_endPhase = END_ALL;
static int AliveSides(void* gs) {                                      // one bit per player who still has troops up
    int alive = 0;
    EachTroop(gs, [&](void* h) { if (OnePlayer(Owner(h)) && Health(h) > 0) alive |= Owner(h); });
    return alive;
}
static int PvpOutcome(void* gs, const char** reason, const char** voice) {
    int alive = AliveSides(gs);
    if (alive && !OneSide(alive)) return 0;                              // two or more sides still standing
    if (g_loggedAlive != alive) {
        g_loggedAlive = alive; char who[16]; PlayersText(who, OneSide(alive));
        if (alive) Log("PVP: player %s wins (last side standing)", who); else Log("PVP: draw, no troops left");
        BotEnd(alive);
    }
    bool win = alive && t_endPhase != END_DEFEAT;
    *reason = !alive ? "@pvp_draw" : win ? "@pvp_victory" : "@pvp_defeat";
    *voice = win ? "VOX_CMDR_GOODJOB" : "VOX_CMDR_FAIL_WIPED";
    return win ? 1 : 2;
}

// --- Per-player end screen.
// GameServer::EvaluateWinLoseConditions ends the mission: it takes the state from Scenario_Server::Evaluate, plays the
// commander's line (network command 8), fills m_mapStats (Scenario_Server::GatherStatistics: stars, challenges, per-troop
// stats) and sends it, with the reason key and a map position, as command 5 to all clients (mask 15). The client
// (GameClient::OnMapEnd) shows MISSION COMPLETED when stats[0], the stars, is above 0, otherwise MISSION LOST, and the
// stars are 0 exactly when the state is 2. So one message cannot give two players different results.
// When one side is left, the function runs once for the other clients with a defeat, then once more for the winner
// with a victory. A raw patch at the entry of GameServer::Net_AddNetworkCommand narrows the recipient mask of every
// command queued meanwhile by this thread, so each connected client gets exactly one result and one voice line.
// A group with no connected client is skipped (the solo test has only the host, client 0 = player 1).
static void (*oEvaluateWinLose)(void*);
static int ConnectedClients(void* gs) {                                // same test as Net_AddNetworkCommand
    int m = 0;
    for (int i = 0; i < 4; i++) {
        const uint8_t* c = (const uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient;
        unsigned idx = At<unsigned>(c, OFF_sClient_index);
        if (At<int>(c, OFF_sClient_state) != 0 && idx < 4) m |= 1 << idx;
    }
    return m;
}
static const char* ClientList(int m, char* buf) {                      // "0,2" or "none"; bit n = client n (0 = host)
    char* p = buf;
    for (int i = 0; i < 4; i++) if (m >> i & 1) p += sprintf(p, p == buf ? "%d" : ",%d", i);
    if (p == buf) strcpy(buf, "none");
    return buf;
}
static void RunEndPhase(void* gs, int phase, int clients) {
    t_endPhase = phase; g_netMask.mask = clients; g_netMask.thread = GetCurrentThreadId();
    oEvaluateWinLose(gs);
    g_netMask.thread = 0; t_endPhase = END_ALL;
}
static void hEvaluateWinLose(void* gs) {
    int& state = At<int>(gs, OFF_GameCommon_m_gameState);            // 1 = mission running, 2 = ended
    if (!g_pvp || state != 1 || At<int>(gs, OFF_GameServer_m_forceFinishMap) != 0) return oEvaluateWinLose(gs);
    int won = OneSide(AliveSides(gs));
    if (!won) return oEvaluateWinLose(gs);                            // still fighting, or a draw (the same for all)
    int clients = ConnectedClients(gs), winners = clients & won, losers = clients & ~won;   // a team wins with its dead players too
    if (!clients) { Log("ERROR end screen: no connected client found, everybody gets the winner's screen"); return oEvaluateWinLose(gs); }
    // GatherStatistics counts the mission into every troop's stats (a counter and a flag per number of stars), so a
    // second run would count it twice: the troop stats are put back as they were before the first run.
    uint8_t* list = (uint8_t*)gs + OFF_GameCommon_m_mapStats + OFF_MapStats_humanStats;   // List: data at +8, count at +16
    uint8_t* data = At<uint8_t*>(list, 8); int n = At<int>(list, 16);
    std::vector<uint8_t> saved;
    if (winners && losers && data && n > 0) saved.assign(data, data + (size_t)n * SIZE_MapStats_HumanStats);
    if (losers) {                                                      // defeat first: the server keeps the winner's stats
        RunEndPhase(gs, END_DEFEAT, losers);
        if (state != 2) { Log("ERROR end screen: the mission did not end (state=%d), victory not sent", state); return; }
    }
    if (winners) {
        if (losers) {
            if (At<uint8_t*>(list, 8) == data && At<int>(list, 16) == n) { if (!saved.empty()) memcpy(data, saved.data(), saved.size()); }
            else Log("WARNING end screen: troop stats moved between the two runs, not restored");
            state = 1;                                                 // so the original runs again
        }
        RunEndPhase(gs, END_VICTORY, winners);
    }
    char w[16], l[16], who[16]; PlayersText(who, won);
    Log("PVP end screen: player %s wins; victory -> clients %s, defeat -> clients %s (state=%d)", who, ClientList(winners, w), ClientList(losers, l), state);
}

// Raw patch at the entry of GameServer::Net_AddNetworkCommand(this, bool reliable, int type, eNetworkMask mask, data,
// size): while g_netMask.thread is the calling thread, mask &= g_netMask.mask. Then the original prologue, and back.
// At the entry rax and r10 are free: the function writes both before reading them.
static uint8_t* BuildNetMaskPatch() {
    uint8_t* mem = AllocNear(g_base + RVA_AddNetCmd, 0x1000); if (!mem) return nullptr;
    uint8_t* p = mem;
    EMIT(0x65, 0x8b, 0x04, 0x25, 0x48, 0x00, 0x00, 0x00);             // mov eax, gs:[0x48]  (TEB: current thread id)
    EMIT(0x49, 0xba); Put64(p, (const void*)&g_netMask);               // mov r10, &g_netMask
    EMIT(0x41, 0x3b, 0x02);                                            // cmp eax, [r10]      (.thread)
    EMIT(0x75, 0x04);                                                  // jne +4
    EMIT(0x45, 0x23, 0x4a, 0x04);                                      // and r9d, [r10+4]    (.mask)
    memcpy(p, SIG_AddNetCmd, sizeof SIG_AddNetCmd); p += sizeof SIG_AddNetCmd; // push rbx; push r12; push r14 (original)
    EMIT(0xff, 0x25, 0, 0, 0, 0); Put64(p, g_base + RVA_AddNetCmd + sizeof SIG_AddNetCmd);
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return nullptr;
    FlushInstructionCache(GetCurrentProcess(), mem, p - mem);
    return mem;
}

// --- PvP texts. The end screen shows the reason key through Loca::GetTextForId (StaticText::ChangeText falls back to
// the raw key when it is missing). Keys starting with @pvp_ come from the game's tables when a mod provides them
// (e.g. a translation in <mod>/localization/*.txt), otherwise from here. Runs on every PC that has the DLL.
static const char* PvpText(const char* key) {
    static const struct { const char *key, *text; } t[] = {
        {"@pvp_victory", "Victory \xE2\x80\x94 last side standing"},
        {"@pvp_defeat",  "Defeat \xE2\x80\x94 your team was eliminated"},
        {"@pvp_draw",    "Draw \xE2\x80\x94 no one survived"},
        {"@pvp_area",    "Drag to move this start area, click to give it to the next side"}};
    for (auto& e : t) if (!strcmp(key, e.key)) return e.text;
    return nullptr;
}
static const char* (*oGetText)(const char*, uintptr_t, uintptr_t);
static const char* hGetText(const char* key, uintptr_t logMissing, uintptr_t other) {
    const char* own = key && !strncmp(key, "@pvp_", 5) ? PvpText(key) : nullptr;
    if (!own) return oGetText(key, logMissing, other);
    const char* r = oGetText(key, 0, other);                          // 0: no "missing key" error in the game's log
    return r ? r : own;
}

// Client side, on every PC with the DLL: what this player's end screen shows.
static void (*oClientMapEnd)(void*, const void*);
static void hClientMapEnd(void* gc, const void* bp) {
    oClientMapEnd(gc, bp);
    int stars = At<int>(gc, OFF_GameCommon_m_mapStats + OFF_MapStats_stats);
    Log("end screen on this PC: %s (stars=%d) reason=%.63s", stars > 0 ? "MISSION COMPLETED" : "MISSION LOST", stars, (const char*)gc + OFF_GameClient_m_mapEndReason);
}
static int (*oEvaluate)(const char**, void*, const char**);
static int hEvaluate(const char** a, void* b, const char** c) {
    static int last = 0; int r = oEvaluate(a, b, c);
    if (Server()) { TakeOverLateEnemies(Server()); TakeWeapons(Server()); BotTick(Server()); }
    if (g_pvp && Server()) r = PvpOutcome(Server(), a, c);
    if (g_pvp) NearMissLog();                                           // last near-miss candidate of this tick
    static std::atomic<DWORD> lastDump; void* gs = Server();
    if (g_pvp && gs && Every(lastDump)) EachTroop(gs, [gs](void* h) {
        const void* eq = At<void*>(h, OFF_Human_Server_m_pEquippedItem);
        const void* list = (const uint8_t*)h + OFF_Human_Server_m_entitiesInView;
        const unsigned* ids = At<const unsigned*>(list, 8); int n = At<int>(list, 16), opp = 0;
        void** pool = &At<void*>(gs, OFF_GameCommon_m_entityPool);
        for (int i = 0; i < n; i++) { void* e = ids[i] < 12000 ? pool[ids[i]] : nullptr; if (IsHuman(e) && Opponents(h, e)) opp = Id(e); }
        Log("diag troop: id=%u owner=%d hp=%.0f ctrl=%d roe=%d item=%d itemState=%d itemType=%d inView=%d opponentInView=%u",
            Id(h), Owner(h), Health(h), At<bool>(h, OFF_Human_Server_m_isControlable), At<uint8_t>(h, OFF_Human_Server_m_roe),
            eq != nullptr, eq ? At<int>(eq, 0x2c) : -1, eq ? At<int>(At<void*>(eq, 0x20), 0x20) : -1, n, opp);
    });
    if (r != last) { last = r; Log("scenario state=%d reason=%s", r, r && a && *a ? *a : "-"); }
    return r;
}
// Damage to player troops, with the fields of Entity_Common::Damage. In PvP also hits that cost no health (armor).
// Melee strikes are type=MELEE: BrainPlayer::Think strikes its current target instead of shooting when it stands within
// melee reach in front of it (CmdQueueMeleeAttack), for meleeDamage=1 every meleeAttackCooldownMsec=1500
// (data/gameplay_settings/human_params.xml) plus a knockback.
static const char* DamageTypeName(int t) { static const char* n[] = {"BULLET","GRENADE","EXPLOSIVE","MELEE","DESTROY","DELETE"}; return t >= 0 && t < 6 ? n[t] : "?"; }
static void (*oTakeDamage)(void*, void*);
static void hTakeDamage(void* h, void* dmg) {
    float was = Health(h); const void* by = At<void*>(dmg, OFF_Entity_Common_Damage_pOwner);
    bool human = IsHuman(by), sniper = !human && IsSniper(by); unsigned id = by ? Id(by) : 0; int owner = human ? Owner(by) : 0;
    const void* wt = At<void*>(dmg, OFF_Entity_Common_Damage_pWeapon);
    const char* weapon = wt ? At<const char*>(wt, OFF_Equipment_Template_name) : nullptr;   // HashedString::m_pString
    float amount = At<float>(dmg, OFF_Entity_Common_Damage_damage), radius = At<float>(dmg, OFF_Entity_Common_Damage_radius);
    int type = At<int>(dmg, OFF_Entity_Common_Damage_type), ap = At<int>(dmg, OFF_Entity_Common_Damage_ap);
    int stun = At<int>(dmg, OFF_Entity_Common_Damage_stunTime), burn = At<int>(dmg, OFF_Entity_Common_Damage_burnTime);
    if (g_pvp && Server() && OpposesMask(ShooterMask(by), h)) Attacked(h);
    oTakeDamage(h, dmg);
    if (Type(h) == 0 && (Health(h) != was || (g_pvp && (human || sniper))))
        Log("damage: id=%u owner=%d health %.0f -> %.0f by id=%u owner=%d%s type=%s amount=%.1f ap=%d stun=%d burn=%d radius=%.1f weapon=%s%s%s",
            Id(h), Owner(h), was, Health(h), id, owner, sniper ? " (sniper)" : "", DamageTypeName(type), amount, ap, stun, burn, radius,
            weapon ? weapon : "-", At<bool>(dmg, OFF_Entity_Common_Damage_flag_armorHit) ? " armorHit" : "",
            At<bool>(dmg, OFF_Entity_Common_Damage_flag_critHit) ? " crit" : "");
}
static void (*oDie)(void*);
static void hDie(void* h) { Log("death: id=%u %s owner=%d", Id(h), TypeName(Type(h)), Owner(h)); BotDied(h); oDie(h); }

// The server's vision loop skips every pair of controllable GOODGUY troops, so two players' troops never
// "see" each other and never pick each other as targets. Patched at the type comparison: in PvP, troops
// of different sides go down the path used for different human types. Otherwise the game's own code runs.
static uint8_t* BuildFovPatch() {
    uint8_t* mem = AllocNear(g_base + RVA_FovPair, 0x1000); if (!mem) return nullptr;
    uint8_t* p = mem; uint8_t *jneDiff1, *jePop, *jneDiff2; const uint32_t owner = OFF_Human_Server_m_ownerMask;
    auto pops = [&] { EMIT(0x5a, 0x59, 0x58); };                       // pop rdx rcx rax (flags kept)
    memcpy(p, SIG_FovPair, 4); p += 4;                                  // cmp [rbp+rdi+58h],ecx  (original): the types of rsi and rbx
    EMIT(0x0f, 0x85, 0, 0, 0, 0); jneDiff1 = p;                         // jne diff
    EMIT(0x50, 0x51, 0x52);                                             // push rax rcx rdx
    EMIT(0x48, 0xb8); Put64(p, (const void*)&g_pvp);                    // mov rax, &g_pvp
    EMIT(0x80, 0x38, 0x00);                                             // cmp byte [rax], 0
    EMIT(0x74, 0); jePop = p;                                           // je same
    EMIT(0x48, 0xb9); Put64(p, (const void*)g_side);                    // mov rcx, g_side
    EMIT(0x8b, 0x86); memcpy(p, &owner, 4); p += 4;                     // mov eax,[rsi+owner]
    EMIT(0x83, 0xe0, 0x0f, 0x8b, 0x04, 0x81);                           // and eax,15 ; mov eax,[rcx+rax*4]
    EMIT(0x8b, 0x93); memcpy(p, &owner, 4); p += 4;                     // mov edx,[rbx+owner]
    EMIT(0x83, 0xe2, 0x0f, 0x3b, 0x04, 0x91);                           // and edx,15 ; cmp eax,[rcx+rdx*4]
    pops();
    EMIT(0x0f, 0x85, 0, 0, 0, 0); jneDiff2 = p;                         // jne diff
    JmpAbs(p, g_base + RVA_FovPairNext);
    jePop[-1] = (uint8_t)(p - jePop);
    pops(); JmpAbs(p, g_base + RVA_FovPairNext);                        // same
    int32_t r1 = (int32_t)(p - jneDiff1), r2 = (int32_t)(p - jneDiff2);
    memcpy(jneDiff1 - 4, &r1, 4); memcpy(jneDiff2 - 4, &r2, 4);
    JmpAbs(p, g_base + RVA_FovPairDiff);                                // diff: the path for different types
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return nullptr;
    FlushInstructionCache(GetCurrentProcess(), mem, p - mem);
    return mem;
}

// Client side: Human_Client::Update computes the full FOV (which lights up the fog of war) for every controllable
// GOODGUY, so a visible opposing troop would reveal what it sees. In PvP, a troop owned by one player who is not
// on the local player's side takes the "no FOV" path, like an enemy (only while g_clientPvp). Otherwise the game's own code runs.
static uint8_t* BuildClientFovPatch() {
    uint8_t* mem = AllocNear(g_base + RVA_ClientFov, 0x1000); if (!mem) return nullptr;
    uint8_t* p = mem; uint8_t *jneOther, *jePvp, *jnzPow, *jzZero, *jzNoClient, *jcOwn;
    bool near8 = true; auto rel8 = [&](uint8_t* after, uint8_t* to) { near8 &= to - after < 128; after[-1] = (uint8_t)(to - after); };
    auto jmpAbs = [&](uint32_t rva) { EMIT(0xff, 0x25, 0, 0, 0, 0); Put64(p, g_base + rva); };
    EMIT(0x8d, 0x0c, 0x10);                                  // lea ecx,[rax+rdx]   (original)
    EMIT(0x83, 0xf9, 0x02);                                  // cmp ecx,2           (original)
    EMIT(0x75, 0); jneOther = p;                             // jne other
    EMIT(0x50);                                              // push rax
    EMIT(0x48, 0xb8); Put64(p, (const void*)&g_clientPvp);         // mov rax,&g_clientPvp
    EMIT(0x80, 0x38, 0x00); EMIT(0x74, 0); jePvp = p;        // cmp byte [rax],0 ; je full
    EMIT(0x8b, 0x87); { uint32_t o = OFF_Human_Client_m_ownerMask; memcpy(p, &o, 4); p += 4; } // mov eax,[rdi+owner]
    EMIT(0x85, 0xc0); EMIT(0x74, 0); jzZero = p;             // test eax,eax ; jz full
    EMIT(0x89, 0xc1); EMIT(0xff, 0xc9); EMIT(0x85, 0xc1);    // mov ecx,eax ; dec ecx ; test ecx,eax
    EMIT(0x75, 0); jnzPow = p;                               // jnz full  (not a single player)
    EMIT(0x83, 0xe0, 0x0f, 0x48, 0xb9); Put64(p, (const void*)g_clientSide);   // and eax,15 ; mov rcx,g_clientSide
    EMIT(0x8b, 0x04, 0x81);                                  // mov eax,[rcx+rax*4]   (everybody on the owner's side)
    EMIT(0x48, 0xb9); Put64(p, g_base + RVA_pGameClient);    // mov rcx,&g_pGameClient
    EMIT(0x48, 0x8b, 0x09); EMIT(0x48, 0x85, 0xc9); EMIT(0x74, 0); jzNoClient = p; // mov rcx,[rcx] ; test ; jz full
    EMIT(0x8b, 0x89); { uint32_t o = OFF_GameClient_m_server + OFF_GameClient_Server_clientIndex; memcpy(p, &o, 4); p += 4; } // mov ecx,[rcx+index]
    EMIT(0x0f, 0xa3, 0xc8); EMIT(0x72, 0); jcOwn = p;        // bt eax,ecx ; jc full  (a troop of the local player's side)
    EMIT(0x58); jmpAbs(RVA_ClientFovNone);                   // pop rax ; opposing troop: no FOV
    uint8_t* full = p; EMIT(0x58); jmpAbs(RVA_ClientFovFull);
    uint8_t* other = p; jmpAbs(RVA_ClientFovOther);
    rel8(jneOther, other); rel8(jePvp, full); rel8(jzZero, full); rel8(jnzPow, full); rel8(jzNoClient, full); rel8(jcOwn, full); if (!near8) return nullptr;
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return nullptr;
    FlushInstructionCache(GetCurrentProcess(), mem, p - mem);
    return mem;
}

// --- Commands from clients. The game trusts them: the debug commands and the forced end of the mission are open to every
// client, and a troop or waypoint event is carried out whoever sends it. In PvP the server ignores what a player may not
// do. Every command arrives in its own packer, already read out of the packet, so skipping one leaves the rest intact.
enum { CCMD_MAP_LOAD_REQUEST = 0, CCMD_DEBUG_EQP_FIRE = 7, CCMD_SPAWN_ENTITY = 16, CCMD_REQUEST_MAP_FINISH = 18 };   // eClientCommand
static void Refused(int client, const char* what, unsigned id) {      // at most one line per second, a client can flood
    static std::atomic<DWORD> last; DWORD t = GetTickCount(), l = last;
    if (t - l >= 1000 && last.compare_exchange_strong(l, t)) Log("guard: refused from client %d: %s (id=%u)", client, what, id);
}
// The host has loaded another map (or the same one again): the last match is over. Without this its rules would stay on
// until the end of the next deployment, whatever the new map or mode is.
static void NewMap() { g_mapSlots = CollectSlots(); g_botState.on = false; g_deployed.clear(); g_npcOwner = 0; g_soloSplit = false; SetPvp(false); }
static bool RefuseCommand(void* gs, const void* client, int cmd, const void* bp) {
    int c = (int)At<unsigned>(client, OFF_sClient_index);
    if (cmd == CCMD_MAP_LOAD_FINISHED && c == 0) NewMap();
    if (cmd == CCMD_CHAT_MSG && bp && HelloFromClient((unsigned)c, bp)) return true;
    if (cmd == CCMD_MAP_LOAD_FINISHED && c > 0 && c < 4 && PlansPrivate(gs))   // its HELLO, if any, came just before
        for (int i = 0; i < 4; i++) if ((const uint8_t*)client == (uint8_t*)gs + OFF_GameServer_m_clients + i * SIZE_sClient) CheckVersion(gs, i);
    if (cmd == CCMD_MAP_LOAD_FINISHED && c > 0) g_tellMode = true;     // the joining player's mod needs it in every mode
    if (c == 0 || !PlansPrivate(gs)) return false;                      // the host owns the server anyway
    if (cmd == CCMD_DEBUG_EQP_FIRE) { Refused(c, "debug weapon fire", 0); return true; }
    if (cmd == CCMD_SPAWN_ENTITY) { Refused(c, "entity spawn", 0); return true; }
    // Only the host may end or restart a match in progress (0x1e00: somebody is still deploying).
    bool fighting = g_pvp && At<int>(gs, OFF_GameCommon_m_gameState) == 1 && !(At<unsigned>(gs, OFF_GameCommon_m_gameFlags) & 0x1e00);
    if (fighting && cmd == CCMD_REQUEST_MAP_FINISH) { Refused(c, "forced end of the match", 0); return true; }
    if (fighting && cmd == CCMD_MAP_LOAD_REQUEST) { Refused(c, "map load during the match", 0); return true; }
    return false;
}
static int SenderIndex(int mask) { return OnePlayer(mask) ? __builtin_ctz(mask) : -1; }
// Entity events: a troop and its waypoints obey only their own player.
static bool RefuseEvent(const void* e, int sender, int ev) {
    void* gs = Server(); if (!gs || !PlansPrivate(gs)) return false;
    if ((ev == 28 || ev == 29) && IsDeploySlot(e)) {                     // EV_DEPLOY_ON_SLOT, EV_DEPLOY_ON_SLOT_NULL
        if (!(At<int>(e, OFF_DeploySlot_Server_m_ownerMask) & sender)) { Refused(SenderIndex(sender), "deploy slot taken by another player", Id(e)); return true; }
        if (ev == 28 && SlotBlocked(gs, e, SenderIndex(sender))) { Refused(SenderIndex(sender), "deploy slot in another player's start area", Id(e)); return true; }
        return false;
    }
    if (g_pvp && g_npcOwner && sender == g_npcOwner && IsSniper(e)) { Refused(SenderIndex(sender), "sniper order from the player who commands the enemies", Id(e)); return true; }
    const void* h = IsHuman(e) ? e : IsActionWP(e) ? WaypointOwner(gs, e) : nullptr;
    if (!OtherPlayersTroop(h, sender)) return false;
    char what[64]; snprintf(what, sizeof what, "event %d on another player's troop", ev);
    Refused(SenderIndex(sender), what, Id(h)); return true;
}
// A restored plan (CCMD_RESTORE_PLAN) starts with the id of its troop; it is read from a copy of the packer.
static void (*oLoadPlan)(void*, const void*, int);
static void hLoadPlan(void* gs, const void* bp, int sender) {
    if (PlansPrivate(gs)) {
        alignas(8) uint8_t peek[0x20]; memcpy(peek, bp, sizeof peek);
        unsigned id = (unsigned)((int (*)(const void*, int))(g_base + RVA_ReadBits))(peek, *(const int*)(g_base + RVA_MaxEntitiesBits));
        const void* h = EntityById(id);
        if (IsHuman(h) && OtherPlayersTroop(h, sender)) { Refused(SenderIndex(sender), "plan for another player's troop", id); return; }
    }
    oLoadPlan(gs, bp, sender);
}
static bool BuildGuardPatches(uint8_t* out[4]) {
    uint8_t* mem = AllocNear(g_base + RVA_ClientCommand, 0x1000); if (!mem) return false;
    uint8_t* p = mem;
    // Entry of Net_OnClientCommand(this, client, command, sequence, ...): refused -> return at once.
    out[0] = p;
    EmitCall(p, (const void*)RefuseCommand, true, [](uint8_t*& p) {
        EMIT(0x4c, 0x8b, 0x8c, 0x24, 0xe0, 0, 0, 0);                    // mov r9,[rsp+0xe0]: the packer, 5th argument ([rsp+28h] at the entry; EmitCall has moved rsp by 38h+80h)
    });
    EMIT(0x74, 0x01, 0xc3);                                              // jz +1 ; ret
    memcpy(p, SIG_ClientCommand, sizeof SIG_ClientCommand); p += sizeof SIG_ClientCommand;
    JmpAbs(p, g_base + RVA_ClientCommand + sizeof SIG_ClientCommand);
    // Before the event is handed to entity rcx: refused -> the end of the command.
    out[1] = p;
    EmitCall(p, (const void*)RefuseEvent, false, [](uint8_t*& p) {
        EMIT(0x44, 0x89, 0xea);                                         // mov edx,r13d ; the event is in r8d already
    });
    JccAbs(p, 5, g_base + RVA_ClientEventDone);
    memcpy(p, SIG_ClientEvent, sizeof SIG_ClientEvent); p += sizeof SIG_ClientEvent;
    JmpAbs(p, g_base + RVA_ClientEventNext);
    // Entry of GameClient::Net_AddNetworkCommand(this, reliable, command, ...).
    out[2] = p;
    EmitCall(p, (const void*)SendHello, true, [](uint8_t*&) {});
    memcpy(p, SIG_ClientAddCmd, sizeof SIG_ClientAddCmd); p += sizeof SIG_ClientAddCmd;
    JmpAbs(p, g_base + RVA_ClientAddCmd + sizeof SIG_ClientAddCmd);
    // Entry of GameClient::Net_ProcessCommand(this, command, sequence, packer, ...).
    out[3] = p;
    p = EmitEntryCall(p, g_base + RVA_ServerCommand, SIG_ServerCommand, sizeof SIG_ServerCommand, (void*)OnServerCommand);
    DWORD old; if (!VirtualProtect(mem, 0x1000, PAGE_EXECUTE_READ, &old)) return false;
    FlushInstructionCache(GetCurrentProcess(), mem, p - mem);
    return true;
}

#define HOOK(n) {g_base + RVA_##n, SIG_##n, sizeof SIG_##n, HookHandler(h##n), (void**)&o##n}
static DWORD WINAPI Start(void*) {
    wchar_t p[MAX_PATH + 32];
    swprintf(p, MAX_PATH + 32, L"%ls\\dk2pvp.log", g_dir); g_log = _wfopen(p, L"w");
    swprintf(p, MAX_PATH + 32, L"%ls\\dk2pvp.ini", g_dir); auto ini = [&](const wchar_t* key, int def) { return (int)GetPrivateProfileIntW(L"dk2pvp", key, def, p); };
    const int solo = ini(L"solotest", 0), zone = ini(L"zonetest", 0), mode = ini(L"npcmode", 0);
    g_solo = solo > 0; g_diag = ini(L"diag", 0) == 1; g_pvpMode = ini(L"pvp", 0) == 1; g_zoneTest = zone > 0; SetMode(mode);
    g_pretend = zone > 0 ? std::max(2, std::min(zone, 4)) : solo > 1 ? std::min(solo, 4) : 0;
    { int t[16]; MakeSides(t, nullptr); for (int m = 0; m < 16; m++) g_side[m] = g_clientSide[m] = t[m]; }
    g_bot = ini(L"bot", 1) != 0 && solo < 2; BotLoad();
    g_shotCell = (int)GetPrivateProfileIntW(L"dk2pvp", L"shotsoundcell", 8, p); if (g_shotCell < 0 || g_shotCell > 100) g_shotCell = 8;
    auto* nt = (IMAGE_NT_HEADERS*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != GAME_TIMESTAMP) { Log("ERROR unsupported game build %08lx, nothing changed", nt->FileHeader.TimeDateStamp); return 1; }
    uint8_t* fov = BuildFovPatch();
    if (!fov) { Log("ERROR cannot build vision patch, nothing changed"); return 1; }
    uint8_t* cfov = BuildClientFovPatch();
    if (!cfov) { Log("ERROR cannot build client FOV patch, nothing changed"); return 1; }
    uint8_t* nmask = BuildNetMaskPatch();
    if (!nmask) { Log("ERROR cannot build network mask patch, nothing changed"); return 1; }
    uint8_t* empty = BuildEmptyDeployPatch();
    if (!empty) { Log("ERROR cannot build ready button patch, nothing changed"); return 1; }
    uint8_t* spare = BuildSpareOwnPatch();
    if (!spare) { Log("ERROR cannot build grenade patch, nothing changed"); return 1; }
    uint8_t* guard[4];
    if (!BuildGuardPatches(guard)) { Log("ERROR cannot build command guard, nothing changed"); return 1; }
    uint8_t* sniper[2];
    if (!BuildSniperPatches(sniper)) { Log("ERROR cannot build sniper vision patches, nothing changed"); return 1; }
    uint8_t* df[DF_COUNT];
    if (!BuildDirectFirePatches(df)) { Log("ERROR cannot build direct fire patches, nothing changed"); return 1; }
#define RAW(n, stub) {g_base + RVA_##n, SIG_##n, sizeof SIG_##n, stub, nullptr}
    Hook hk[] = {RAW(ShotUserdata, df[DF_USERDATA]), RAW(SniperEvent, df[DF_SNIPER]), RAW(NearMiss, df[DF_NEARMISS]), RAW(FriendHit, df[DF_FRIENDHIT]),
                 RAW(HitReaction, df[DF_HITREACTION]), RAW(SuppressBlock, df[DF_SUPPRESSBLOCK]), RAW(Knockback, df[DF_KNOCKBACK]), HOOK(MeleeAttack), RAW(ClientCommand, guard[0]), RAW(ClientEvent, guard[1]), RAW(ClientAddCmd, guard[2]), RAW(ServerCommand, guard[3]), HOOK(LoadPlan),
                 {g_base + RVA_FovPair, SIG_FovPair, sizeof SIG_FovPair, fov, nullptr}, {g_base + RVA_ClientFov, SIG_ClientFov, sizeof SIG_ClientFov, cfov, nullptr},
                 {g_base + RVA_AddNetCmd, SIG_AddNetCmd, sizeof SIG_AddNetCmd, nmask, nullptr}, HOOK(IsAThreat), HOOK(OnDeployFinished), HOOK(OnClientConnected), HOOK(Evaluate), HOOK(TakeDamage), HOOK(Die), HOOK(FriendliesInLOF), HOOK(BulletFilter), HOOK(UpdateEnemyTarget), HOOK(TargetState), HOOK(TryShooting), HOOK(ShotFilter), HOOK(SendClientUpdate), HOOK(WriteDelta), HOOK(HiddenInFog), HOOK(SerializeCommands), HOOK(AddUnreliableEvent), HOOK(SendNetShoot), HOOK(EmitAudible),
                 HOOK(EvaluateWinLose), RAW(SpareOwn, spare), HOOK(GetText), HOOK(ClientMapEnd), HOOK(DeployHuman), HOOK(DeployUpdate), HOOK(ClientNewState), HOOK(SniperSees), RAW(SniperPool, sniper[0]), RAW(SniperGate, sniper[1]), HOOK(ButtonUp), RAW(EmptyDeploy, empty)};
    const char* err = InstallHooks(hk, sizeof hk / sizeof *hk);
    if (err) Log("ERROR %s, nothing changed", err); else Log("READY %d hooks, v" DK2PVP_VERSION " pvp=%d solotest=%d npcmode=%d bot=%d diag=%d", (int)(sizeof hk / sizeof *hk), g_pvpMode, g_solo ? std::max(solo, 1) : 0, Mode(), (int)g_bot, g_diag);
    if (!err) Log("events: shots of hidden opponents %s (shotsoundcell=%d)", g_shotCell ? "are heard from the centre of a grid cell" : "are silent", g_shotCell);
    return err != nullptr;
}
BOOL WINAPI DllMain(HINSTANCE self, DWORD why, void*) {
    if (why == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self); InitializeCriticalSection(&g_cs); InitializeCriticalSection(&g_choice);
        g_base = (uint8_t*)GetModuleHandleW(nullptr);
        GetModuleFileNameW(self, g_dir, MAX_PATH); if (wchar_t* s = wcsrchr(g_dir, L'\\')) *s = 0;
        if (HANDLE t = CreateThread(nullptr, 0, Start, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
