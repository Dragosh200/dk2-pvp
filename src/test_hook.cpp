// Hooks a hand-written function and checks result, arguments and volatile register preservation.
#include "hook.h"
#include <cstdio>
static int (*orig)(int, int, int, float); static int calls;
static int handler(int a, int b, int c, float d) { calls++; volatile double junk = d * 3.0; (void)junk; return orig(a, b, c, d) + 1000; }
// Raw patches built with EmitOrDecision / EmitEntryCall. The callbacks clobber volatile registers on purpose and
// check that the stub called them with a 16-byte aligned stack.
static void (*volatile g_sink)() = [] {};
static bool g_aligned = true; static int g_decides, g_entryA, g_entryB;
static void CheckAlignAndClobber() {
    g_sink(); void* sp; __asm__ volatile("movq %%rsp,%0" : "=r"(sp)); if ((uintptr_t)sp & 15) g_aligned = false;
    __asm__ volatile("xorl %%ecx,%%ecx\n xorl %%edx,%%edx\n xorl %%r8d,%%r8d\n xorl %%r9d,%%r9d\n xorl %%r10d,%%r10d\n xorl %%r11d,%%r11d\n xorps %%xmm4,%%xmm4\n xorps %%xmm5,%%xmm5"
                     ::: "rcx", "rdx", "r8", "r9", "r10", "r11", "xmm4", "xmm5");
}
static bool Decide(int a, int b) { g_decides++; CheckAlignAndClobber(); return a + b == 7; }
static void Entry(int a, int b) { g_entryA = a; g_entryB = b; CheckAlignAndClobber(); }
// Calls f(a, b) with r8-r11, xmm4, xmm5 set to a pattern and says whether they came back unchanged.
static bool CallChecked(void* f, int a, int b, int* res) {
    uint64_t k = 0x1122334455667788, o[6]; int r;
    __asm__ volatile("movq %%rsp,%%rbx\n andq $-16,%%rsp\n subq $32,%%rsp\n"
                     "movq %[k],%%r8\n movq %[k],%%r9\n movq %[k],%%r10\n movq %[k],%%r11\n movq %[k],%%xmm4\n movq %[k],%%xmm5\n"
                     "movl %[a],%%ecx\n movl %[b],%%edx\n callq *%[f]\n movq %%rbx,%%rsp\n"
                     "movl %%eax,%[r]\n movq %%r8,0(%[o])\n movq %%r9,8(%[o])\n movq %%r10,16(%[o])\n movq %%r11,24(%[o])\n movq %%xmm4,32(%[o])\n movq %%xmm5,40(%[o])"
                     : [r] "=m"(r) : [k] "r"(k), [a] "r"(a), [b] "r"(b), [f] "r"(f), [o] "r"(o)
                     : "rax", "rbx", "rcx", "rdx", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "memory");
    *res = r; for (uint64_t v : o) if (v != k) return false;
    return true;
}
static bool TestRawPatches() {
    // dec(a,b): sub rsp,28h ; cmp ecx,1 ; jne no ; lea eax,[rcx+rdx*4] ; jmp end ; no: lea eax,[rcx+rdx*2] ; end: add rsp,28h ; ret
    static const uint8_t dec[] = {0x48,0x83,0xec,0x28, 0x83,0xf9,0x01, 0x75,0x05, 0x8d,0x04,0x91, 0xeb,0x03, 0x8d,0x04,0x51, 0x48,0x83,0xc4,0x28, 0xc3};
    // ent(a,b): mov [rsp+8],rbx ; lea eax,[rcx+rdx] ; ret
    static const uint8_t ent[] = {0x48,0x89,0x5c,0x24,0x08, 0x8d,0x04,0x11, 0xc3};
    auto* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(t, dec, sizeof dec); memcpy(t + 64, ent, sizeof ent);
    uint8_t* stubs = AllocNear(t, 4096); if (!stubs) return false;
    uint8_t* p = EmitOrDecision(stubs, dec + 4, 3, 4, t + 9, t + 14, (void*)Decide, [](uint8_t*&) {});
    uint8_t* s2 = p; EmitEntryCall(s2, t + 64, ent, 5, (void*)Entry);
    DWORD old; VirtualProtect(stubs, 4096, PAGE_EXECUTE_READ, &old);
    int before; CallChecked(t, 3, 4, &before);
    Hook hk[] = {{t + 4, dec + 4, 5, stubs, nullptr}, {t + 64, ent, 5, s2, nullptr}};
    if (InstallHooks(hk, 2)) return false;
    int a, b, c, e, ok = 0;
    ok += CallChecked(t, 1, 5, &a); ok += CallChecked(t, 3, 4, &b); ok += CallChecked(t, 3, 3, &c); ok += CallChecked(t + 64, 2, 3, &e);
    bool regs = ok == 4;
    printf("raw: before=%d same=%d decided=%d no=%d decides=%d entry=%d args=%d,%d aligned=%d regs=%d\n",
           before, a, b, c, g_decides, e, g_entryA, g_entryB, g_aligned, regs);
    return before == 11 && a == 21 && b == 19 && c == 9 && g_decides == 2 && e == 5 && g_entryA == 2 && g_entryB == 3 && g_aligned && regs;
}
int main() {
    bool raw = TestRawPatches();
    // target: mov [rsp+8],rbx ; mov eax,ecx ; add eax,edx ; add eax,r8d ; cvttss2si r9d,xmm3 ; add eax,r9d ; ret
    static const uint8_t code[] = {0x48,0x89,0x5c,0x24,8, 0x89,0xc8, 1,0xd0, 0x44,1,0xc0, 0xf3,0x44,0x0f,0x2c,0xcb, 0x44,1,0xc8, 0xc3};
    auto* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); memcpy(t, code, sizeof code);
    auto f = (int (*)(int, int, int, float))t;
    uint8_t bad[5] = {1, 2, 3, 4, 5}; Hook b = {t, bad, 5, (void*)handler, (void**)&orig};
    bool rejects = InstallHooks(&b, 1) && !memcmp(t, code, sizeof code);
    int before = f(1, 2, 3, 4.f); Hook h = {t, code, 5, (void*)handler, (void**)&orig};
    const char* e = InstallHooks(&h, 1); int after = f(1, 2, 3, 4.f);
    uint64_t r10 = 0x1122334455667788, r10out = 0; double x5 = 0;
    __asm__ volatile("subq $40,%%rsp\n movq %2,%%r10\n movq %2,%%xmm5\n movl $1,%%ecx\n movl $2,%%edx\n movl $3,%%r8d\n xorps %%xmm3,%%xmm3\n callq *%3\n movq %%r10,%0\n movsd %%xmm5,%1\n addq $40,%%rsp"
        : "=&r"(r10out), "=m"(x5) : "r"(r10), "r"(t) : "rax","rcx","rdx","r8","r9","r10","r11","xmm0","xmm1","xmm2","xmm3","xmm4","xmm5","memory");
    bool regs = r10out == r10 && !memcmp(&x5, &r10, 8);
    printf("rejects-wrong-bytes=%d before=%d err=%s after=%d calls=%d regs=%d\n", rejects, before, e ? e : "-", after, calls, regs);
    return !(rejects && before == 10 && !e && after == 1010 && calls == 2 && regs && raw);
}
