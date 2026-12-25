// Small inline-hook engine. The stub preserves every volatile register except rax, because
// the game is built with LTCG and its callers may rely on registers a callee left untouched.
// Handlers must therefore return in rax (or void), not in xmm0, and take at most 4 arguments.
#pragma once
#include <windows.h>
#include <tlhelp32.h>
#include <cstdint>
#include <cstring>

// original == nullptr marks a raw patch: target jumps straight to handler (code the caller built,
// within +-2 GB), the rest of len is filled with NOPs, and no trampoline is made.
template <class R, class... A> inline void* HookHandler(R (*f)(A...)) {      // a fifth argument would arrive as garbage (it is on the game's stack)
    static_assert(sizeof...(A) <= 4, "a hook handler takes at most 4 arguments, use a raw patch"); return (void*)f;
}
struct Hook { uint8_t* target; const uint8_t* sig; size_t len; void* handler; void** original; };

inline uint8_t* AllocNear(uint8_t* t, size_t size) {
    for (intptr_t d = 0x10000; d < 0x70000000; d += 0x10000)
        for (int s = -1; s <= 1; s += 2) {
            uintptr_t a = ((uintptr_t)t + s * d) & ~(uintptr_t)0xffff;
            if (void* p = VirtualAlloc((void*)a, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return (uint8_t*)p;
        }
    return nullptr;
}
inline void Put64(uint8_t*& p, const void* v) { memcpy(p, &v, 8); p += 8; }
#define EMIT(...) do { const uint8_t b_[] = {__VA_ARGS__}; memcpy(p, b_, sizeof b_); p += sizeof b_; } while (0)

struct FrozenThreads {
    HANDLE h[1024]; int n = 0; bool ok = true;
    FrozenThreads() {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 e; e.dwSize = sizeof e;
        if (s == INVALID_HANDLE_VALUE) { ok = false; return; }
        for (BOOL r = Thread32First(s, &e); r; r = Thread32Next(s, &e)) {
            if (e.th32OwnerProcessID != GetCurrentProcessId() || e.th32ThreadID == GetCurrentThreadId()) continue;
            HANDLE t = n < 1024 ? OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, e.th32ThreadID) : nullptr;
            if (!t) { ok = false; continue; }
            if (SuspendThread(t) == (DWORD)-1) { CloseHandle(t); continue; } // thread already gone
            h[n++] = t;
        }
        CloseHandle(s);
    }
    bool Inside(const uint8_t* a, size_t len) const {
        for (int i = 0; i < n; i++) {
            CONTEXT c; memset(&c, 0, sizeof c); c.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(h[i], &c)) return true;
            if (c.Rip > (uintptr_t)a && c.Rip < (uintptr_t)a + len) return true;
        }
        return false;
    }
    ~FrozenThreads() { for (int i = 0; i < n; i++) { ResumeThread(h[i]); CloseHandle(h[i]); } }
};

// --- Building blocks for raw patches (code that a patched game instruction jumps to).
inline void JmpAbs(uint8_t*& p, const void* to) { EMIT(0xff, 0x25, 0, 0, 0, 0); Put64(p, to); }
// Conditional jump to an absolute address: the inverted short jcc steps over the 14-byte jmp. cc 4 = e/z, 5 = ne/nz.
inline void JccAbs(uint8_t*& p, uint8_t cc, const void* to) { EMIT((uint8_t)(0x70 | (cc ^ 1)), 14); JmpAbs(p, to); }
// Calls fn(rcx, rdx, r8, r9) from patched code and comes back with every register as it was except the flags:
// ZF is clear when fn returned non-zero in al. `load` emits code that sets the argument registers from the game's
// registers, which are all still intact (never rsp-relative: rsp has moved). The game's rsp must be 16-aligned there,
// as in any function body, or 8 mod 16 at a function's first instruction (entry = true).
template <class Load> inline void EmitCall(uint8_t*& p, const void* fn, bool entry, Load load) {
    const uint8_t frame = entry ? 0x80 : 0x88;                               // 7 pushes + frame keep rsp 16-aligned at the call
    EMIT(0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53);   // push rax rcx rdx r8 r9 r10 r11
    EMIT(0x48, 0x81, 0xec, frame, 0, 0, 0);                                  // sub rsp,frame
    for (uint8_t x = 0; x < 6; x++) EMIT(0x0f, 0x11, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + x * 16)); // movups [rsp+..],xmmN
    load(p);
    EMIT(0x48, 0xb8); Put64(p, fn); EMIT(0xff, 0xd0);                        // mov rax,fn ; call rax
    EMIT(0x88, 0x44, 0x24, 0x18);                                            // mov [rsp+18h],al (fn's home area, free again)
    for (uint8_t x = 0; x < 6; x++) EMIT(0x0f, 0x10, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + x * 16));
    EMIT(0x80, 0x7c, 0x24, 0x18, 0x00);                                      // cmp byte [rsp+18h],0
    EMIT(0x48, 0x8d, 0xa4, 0x24, frame, 0, 0, 0);                            // lea rsp,[rsp+frame] (keeps the flags)
    EMIT(0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5a, 0x59, 0x58);   // pop r11 r10 r9 r8 rdx rcx rax
}
// Patch for "compare ; jcc" inside a game function (orig = those bytes, len of them, of which the first cmpLen are the
// compare): goes to `yes` when the game's own condition cc holds or fn(load...) returns true, otherwise to `no`.
// Returns the end of the emitted code.
template <class Load> inline uint8_t* EmitOrDecision(uint8_t* p, const uint8_t* orig, size_t cmpLen, uint8_t cc,
                                                     const void* yes, const void* no, const void* fn, Load load) {
    memcpy(p, orig, cmpLen); p += cmpLen;                                    // the game's compare
    JccAbs(p, cc, yes);
    EmitCall(p, fn, false, load);
    JccAbs(p, 5, yes);                                                       // fn said yes
    JmpAbs(p, no);
    return p;
}
// Patch at a function's first instruction(s) (orig, len, position independent): calls fn(rcx, rdx, r8, r9) with the
// function's own arguments, then runs those instructions and continues in the function.
inline uint8_t* EmitEntryCall(uint8_t* p, uint8_t* target, const uint8_t* orig, size_t len, const void* fn) {
    EmitCall(p, fn, true, [](uint8_t*&) {});
    memcpy(p, orig, len); p += len;
    JmpAbs(p, target + len);
    return p;
}

// All or nothing: returns nullptr on success, otherwise the reason (and nothing was patched).
inline const char* InstallHooks(Hook* hk, int count) {
    for (int i = 0; i < count; i++)
        if (hk[i].len < 5 || hk[i].len > 16 || memcmp(hk[i].target, hk[i].sig, hk[i].len)) return "function bytes differ (other game version or another hook)";
    uint8_t* mem = AllocNear(hk[0].target, 0x10000);
    if (!mem) return "no memory near the game";
    for (int i = 0; i < count; i++) {
        if (!hk[i].original) {
            intptr_t d = (uint8_t*)hk[i].handler - (hk[i].target + 5);
            if (d != (int32_t)d) return "patch code too far from the game";
            continue;
        }
        uint8_t* p = mem + i * 512;                       // trampoline: prologue + jmp back
        *hk[i].original = p;
        memcpy(p, hk[i].sig, hk[i].len); p += hk[i].len;
        EMIT(0xff, 0x25, 0, 0, 0, 0); Put64(p, hk[i].target + hk[i].len);
        p = mem + i * 512 + 64;                           // stub
        EMIT(0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53); // push rcx rdx r8-r11
        EMIT(0x48, 0x81, 0xec, 0x88, 0, 0, 0);            // sub rsp,0x88
        for (uint8_t x = 0; x < 6; x++) EMIT(0x0f, 0x11, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + x * 16)); // movups [rsp+..],xmmN
        EMIT(0x48, 0xb8); Put64(p, hk[i].handler); EMIT(0xff, 0xd0); // mov rax,handler; call rax
        for (uint8_t x = 0; x < 6; x++) EMIT(0x0f, 0x10, (uint8_t)(0x44 | x << 3), 0x24, (uint8_t)(0x20 + x * 16));
        EMIT(0x48, 0x81, 0xc4, 0x88, 0, 0, 0);
        EMIT(0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5a, 0x59, 0xc3);
    }
    DWORD old;
    if (!VirtualProtect(mem, 0x10000, PAGE_EXECUTE_READ, &old)) return "VirtualProtect failed";
    for (int tries = 0; tries < 50; tries++) {
        {
            FrozenThreads f; bool busy = !f.ok;
            for (int i = 0; i < count && !busy; i++) busy = f.Inside(hk[i].target, hk[i].len);
            if (!busy) {
                int i = 0; DWORD prot[64];
                for (; i < count; i++) if (!VirtualProtect(hk[i].target, hk[i].len, PAGE_EXECUTE_READWRITE, &prot[i])) break;
                if (i == count) for (int k = 0; k < count; k++) {
                    uint8_t* dst = hk[k].original ? mem + k * 512 + 64 : (uint8_t*)hk[k].handler;
                    int32_t rel = (int32_t)(dst - (hk[k].target + 5));
                    hk[k].target[0] = 0xe9; memcpy(hk[k].target + 1, &rel, 4);
                    if (!hk[k].original) memset(hk[k].target + 5, 0x90, hk[k].len - 5);
                    FlushInstructionCache(GetCurrentProcess(), hk[k].target, hk[k].len);
                }
                for (int k = 0; k < i; k++) { DWORD o2; VirtualProtect(hk[k].target, hk[k].len, prot[k], &o2); }
                return i == count ? nullptr : "cannot write game code";
            }
        }
        Sleep(20);
    }
    return "game threads stayed busy";
}
