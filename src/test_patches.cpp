// Runs the machine code of the raw patches on made-up entities: which way each one goes, and that it leaves the game's
// registers alone. The bytes they replace in the real game are checked by tools/gen_offsets.py.
#include "dk2pvp.cpp"
struct Regs { uint64_t rax, rcx, rdx, rbx, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15; };
extern "C" { Regs t_in, t_out; uint64_t t_rsp, t_target, t_site; void run_stub(); void site_hit(); }
asm(R"(
.intel_syntax noprefix
.text
.globl run_stub
run_stub:
  push rbx
  push rbp
  push rsi
  push rdi
  push r12
  push r13
  push r14
  push r15
  sub rsp, 8
  mov [rip+t_rsp], rsp
  lea r15, [rip+t_in]
  mov rax, [r15]
  mov rcx, [r15+8]
  mov rdx, [r15+16]
  mov rbx, [r15+24]
  mov rbp, [r15+32]
  mov rsi, [r15+40]
  mov rdi, [r15+48]
  mov r8, [r15+56]
  mov r9, [r15+64]
  mov r10, [r15+72]
  mov r11, [r15+80]
  mov r12, [r15+88]
  mov r13, [r15+96]
  mov r14, [r15+104]
  mov r15, [r15+112]
  jmp [rip+t_target]
.globl site_hit
site_hit:
  mov [rip+t_out], rax
  pop rax
  mov [rip+t_site], rax
  lea rax, [rip+t_out]
  mov [rax+8], rcx
  mov [rax+16], rdx
  mov [rax+24], rbx
  mov [rax+32], rbp
  mov [rax+40], rsi
  mov [rax+48], rdi
  mov [rax+56], r8
  mov [rax+64], r9
  mov [rax+72], r10
  mov [rax+80], r11
  mov [rax+88], r12
  mov [rax+96], r13
  mov [rax+104], r14
  mov [rax+112], r15
  xor eax, eax
  cmp rsp, [rip+t_rsp]
  je 1f
  mov eax, 1
1:
  mov [rip+t_bad_rsp], eax
  mov rsp, [rip+t_rsp]
  add rsp, 8
  pop r15
  pop r14
  pop r13
  pop r12
  pop rdi
  pop rsi
  pop rbp
  pop rbx
  ret
.att_syntax
)");
extern "C" { uint32_t t_bad_rsp; }
static int bad, ran;
static void Site(uint32_t rva, int id) { uint8_t* p = g_base + rva; EMIT(0x6a, (uint8_t)id); JmpAbs(p, (void*)site_hit); }
static int Go(const uint8_t* stub, const char* what, int want, uint64_t Regs::*may = nullptr) {   // may: the one register the patch may change
    t_target = (uint64_t)stub; t_site = 0; run_stub(); ran++;
    Regs a = t_in, b = t_out; if (may) a.*may = b.*may = 0;
    if ((int)t_site != want || t_bad_rsp || memcmp(&a, &b, sizeof a)) { printf("FAIL %s: went to %d, wanted %d%s%s\n", what, (int)t_site, want, t_bad_rsp ? ", stack moved" : "", memcmp(&a, &b, sizeof a) ? ", registers changed" : ""); bad++; }
    return (int)t_site;
}
static uint8_t g_ent[8][0x2000]; static void* g_vt[4]; static char g_human;
static void* TypeOf(const void*) { return &g_human; }
static uint8_t* Man(int i, int type, int owner) { uint8_t* e = g_ent[i]; At<void*>(e, 0) = g_vt; At<int>(e, OFF_Human_Server_m_humanType) = type; At<int>(e, OFF_Human_Server_m_ownerMask) = owner; At<float>(e, OFF_Entity_Common_m_health) = 100; At<unsigned>(e, OFF_Entity_Common_m_id) = 100 + i; return e; }
static void Teams(const char* list) { int team[4], t[16]; ReadTeams(list, (int)strlen(list), team); MakeSides(t, team); for (int m = 0; m < 16; m++) g_side[m] = g_clientSide[m] = t[m]; }
int main() {
    InitializeCriticalSection(&g_cs); InitializeCriticalSection(&g_choice);
    g_base = (uint8_t*)VirtualAlloc(nullptr, 0x2000000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE); if (!g_base) { printf("FAIL no memory\n"); return 1; }
    g_vt[1] = (void*)TypeOf; *(void**)(g_base + RVA_HumanType) = &g_human;
    for (uint64_t i = 0, *r = (uint64_t*)&t_in; i < sizeof t_in / 8; i++) r[i] = 0x1111111100000000ull * (i % 3 + 1) + i;
    const Regs fresh = t_in; static uint8_t frame[0x4000]; const char* setups[3] = {"", "1+3 vs 2+4", "1 vs 2+3+4"};
    // Server vision: rsi and rbx are two GOODGUYs, [rbp+rdi+58h] the type of rbx.
    const uint8_t* fov = BuildFovPatch(); Site(RVA_FovPairNext, 1); Site(RVA_FovPairDiff, 2);
    for (auto list : setups) for (int on = 0; on < 2; on++) for (int a : {1, 2, 4, 8, 15, 0}) for (int b : {1, 2, 4, 8, 15, 0}) for (int type = 0; type < 2; type++) {
        Teams(list); g_pvp = on; t_in = fresh; t_in.rcx = 0; t_in.rdi = 0x60; t_in.rbp = (uint64_t)frame; At<int>(frame, 0x60 + 0x58) = type;
        t_in.rsi = (uint64_t)Man(0, 0, a); t_in.rbx = (uint64_t)Man(1, 0, b);
        bool apart = OnePlayer(a) && OnePlayer(b) ? Foes(a, b) : a != b;   // enemies of the map test each other as before
        char what[96]; snprintf(what, sizeof what, "vision [%s] pvp=%d owners %d,%d type %d", list, on, a, b, type); Go(fov, what, type || (on && apart) ? 2 : 1);
    }
    // Vision on a player's own PC: rdi = the troop, eax + edx = 2 for a troop that would light up the map; ecx = their sum.
    const uint8_t* cfov = BuildClientFovPatch(); Site(RVA_ClientFovFull, 1); Site(RVA_ClientFovOther, 2); Site(RVA_ClientFovNone, 3);
    if (!cfov) { printf("FAIL client vision patch: a jump is too long\n"); return 1; }
    static uint8_t client[0x120000]; *(void**)(g_base + RVA_pGameClient) = client;
    for (auto list : setups) for (int on = 0; on < 2; on++) for (int me = 0; me < 4; me++) for (int owner : {0, 1, 2, 4, 8, 15}) for (int sum = 1; sum < 3; sum++) {
        Teams(list); g_clientPvp = on; At<int>(client, OFF_GameClient_m_server + OFF_GameClient_Server_clientIndex) = me;
        t_in = fresh; t_in.rax = 1; t_in.rdx = sum - 1; t_in.rdi = (uint64_t)g_ent[2]; At<int>(g_ent[2], OFF_Human_Client_m_ownerMask) = owner;
        char what[96]; snprintf(what, sizeof what, "client vision [%s] pvp=%d player %d owner %d sum %d", list, on, me, owner, sum);
        Go(cfov, what, sum != 2 ? 2 : on && OnePlayer(owner) && Foes(owner, 1 << me) ? 3 : 1, &Regs::rcx);
    }
    *(void**)(g_base + RVA_pGameClient) = nullptr;
    // Patches that ask one question about two troops, each in its own registers.
    uint8_t* df[DF_COUNT]; if (!BuildDirectFirePatches(df)) { printf("FAIL no direct fire patches\n"); return 1; }
    uint8_t* spare = BuildSpareOwnPatch(); static uint8_t table[64];
    Site(RVA_HitReactionHostile, 1); Site(RVA_HitReactionFriendly, 2); Site(RVA_SuppressBlockSkip, 3); Site(RVA_SuppressBlockCheck, 4);
    Site(RVA_FriendHitSkip, 5); Site(RVA_FriendHitApply, 6); Site(RVA_KnockbackPush, 7); Site(RVA_KnockbackDone, 8); Site(RVA_SpareOwnHit, 9); Site(RVA_SpareOwnNext, 10);
    Site(RVA_NearMissHit, 11); Site(RVA_NearMissSkip, 12); Site(RVA_ShotUserdataNext, 13);
    for (auto list : setups) for (int on = 0; on < 2; on++) for (int a : {1, 2, 4, 8}) for (int b : {1, 2, 4, 8}) {
        Teams(list); g_pvp = on; uint8_t *A = Man(0, 0, a), *B = Man(1, 0, b); const bool foe = on && Foes(a, b); char what[96]; snprintf(what, sizeof what, "[%s] pvp=%d owners %d,%d", list, on, a, b);
        t_in = fresh; t_in.r12 = 0; t_in.rax = (uint64_t)table; t_in.rdx = 0; t_in.rdi = (uint64_t)A; t_in.r14 = (uint64_t)B; Go(df[DF_HITREACTION], what, foe ? 1 : 2);
        t_in = fresh; t_in.rbx = (uint64_t)A; t_in.rdi = (uint64_t)B; t_in.rax = 0; Go(df[DF_SUPPRESSBLOCK], what, foe ? 3 : 4);
        t_in = fresh; t_in.r14 = (uint64_t)A; t_in.rax = (uint64_t)B; t_in.rcx = 0; Go(df[DF_FRIENDHIT], what, foe ? 5 : 6);
        t_in = fresh; t_in.r13 = 0; t_in.rbx = (uint64_t)B; t_melee = A; Go(df[DF_KNOCKBACK], what, foe ? 7 : 8); t_melee = nullptr;
        t_in = fresh; t_in.r12 = 0; t_in.rbx = (uint64_t)frame; At<uint8_t>(frame, 0x271) = 0; t_in.rdi = (uint64_t)A; t_in.r14 = (uint64_t)B; Go(spare, what, foe ? 9 : 10);
        t_in = fresh; t_in.rbp = (uint64_t)frame + 0x1000; At<void*>(frame, 0x1000 + FIRE_OWNER_SLOT) = A; t_in.rax = (uint64_t)B; t_in.rcx = 0; Go(df[DF_NEARMISS], what, foe ? 11 : 12);
    }
    // A shot carries its owner: low dword the type, high dword the owner's id + 1.
    { static uint8_t gun[0x200]; At<int>(gun, OFF_Firearm_m_ownerHumanType) = 0; At<unsigned>(gun, OFF_Equipment_m_ownerId) = 41; t_in = fresh; t_in.rbx = (uint64_t)gun; t_in.rbp = (uint64_t)frame + 0x1000;
      Go(df[DF_USERDATA], "shot user value", 13, &Regs::rax); if (At<uint64_t>(frame, 0x1000 - 0x30) != 42ull << 32) { printf("FAIL shot user value %llx\n", (unsigned long long)At<uint64_t>(frame, 0x1000 - 0x30)); bad++; } }
    // Snipers: the taken-over enemies among the ebx entries at rbp+50h get the type of an enemy again.
    { uint8_t* sn[2]; if (!BuildSniperPatches(sn)) return 1;
      Site(RVA_SniperPoolNext, 14); Site(RVA_SniperGateLook, 15); Site(RVA_SniperGateSkip, 16); g_pvp = true; g_npcOwner = 2; memset(frame, 0, sizeof frame);
      for (int i = 0; i < 3; i++) { At<void*>(frame, 0x100 + 0x50 + i * 0x30) = Man(i, 0, 1 << i); }
      // The original instruction after the call reads [rsp+54h]: r13 may change.
      t_in = fresh; t_in.rbp = (uint64_t)frame + 0x100; t_in.rbx = 3; Go(sn[0], "sniper pool", 14, &Regs::r13);
      for (int i = 0; i < 3; i++) if (At<int>(frame, 0x100 + 0x58 + i * 0x30) != (i == 1)) { printf("FAIL sniper pool: entry %d has type %d\n", i, At<int>(frame, 0x158 + i * 0x30)); bad++; }
      t_in = fresh; t_in.rax = (uint64_t)Man(1, 0, 2); Go(sn[1], "sniper gate, taken over", 15); t_in.rax = (uint64_t)Man(0, 0, 1); Go(sn[1], "sniper gate, a player's troop", 16); g_npcOwner = 0; }
    // Entity events of clients: let through while no server runs; then the game's own two instructions have run.
    { uint8_t* guard[4]; if (!BuildGuardPatches(guard)) return 1;
      Site(RVA_ClientEventNext, 17); Site(RVA_ClientEventDone, 18); t_in = fresh; t_in.rcx = (uint64_t)g_ent[0]; t_in.r13 = 4; t_in.r8 = 28; t_target = (uint64_t)guard[1]; t_site = 0; run_stub(); ran++;
      if (t_site != 17 || t_bad_rsp || t_out.rax != (uint64_t)g_vt || t_out.rdx != 4 || t_out.rcx != t_in.rcx || t_out.r8 != 28) { printf("FAIL client event\n"); bad++; } }
    { g_pvpMode = true; uint8_t* e = BuildEmptyDeployPatch(); Site(RVA_EmptyDeploySend, 19); Site(RVA_EmptyDeployRefuse, 20);
      t_in = fresh; t_in.r14 = 0; g_allBlocked = false; Go(e, "ready without troops", 20); g_allBlocked = true; Go(e, "ready without troops, no slots", 19); t_in.r14 = 2; g_allBlocked = false; Go(e, "ready with troops", 19); }
    printf(bad ? "%d of %d FAILED\n" : "patches: OK\n", bad, ran); return bad != 0;
}
