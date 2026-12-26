// SPDX-License-Identifier: GPL-2.0-only
// sparse-henge prototype: select -> translate -> replace, page-granular trap,
// in-process cache, no resident translation service, no RPC.
#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

extern long call_guest(void *fn, void *ledger);
struct guest_ctx { void *ledger; uintptr_t pc; };
extern long call_guest2(void *fn, struct guest_ctx *ctx);

#define PAGE 4096
#define MAX_PAGES 16

// guest-visible "virtual hardware" ledger: in the EL1 backend this is the module's
// per-vCPU struct (VBAR, TTBR, DAIF, timer, ...). Here one field is enough to
// show a sensitive instruction rewritten into a private-state access.
struct ledger {
    uint64_t pad;
    uint64_t tpidr; // offset 8, guest TPIDR_EL0
};

static struct ledger g_ledger;
static uint64_t *ext_data;

struct page_clone {
    uintptr_t orig;
    uint8_t *clone;
    uint32_t version;
    unsigned traps;
    unsigned retranslates;
};

static struct page_clone g_pages[MAX_PAGES];
static unsigned g_npages;
static volatile sig_atomic_t g_traps;
static volatile sig_atomic_t g_retranslates;

static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

static uint32_t enc_ldr_imm(unsigned rt, unsigned rn, unsigned off) {
    return 0xf9400000u | ((off / 8) << 10) | (rn << 5) | rt;
}
static uint32_t enc_str_imm(unsigned rt, unsigned rn, unsigned off) {
    return 0xf9000000u | ((off / 8) << 10) | (rn << 5) | rt;
}
static uint32_t enc_ldr_lit(unsigned rt, int64_t off) {
    int64_t imm19 = off / 4;
    return 0x58000000u | ((uint32_t)(imm19 & 0x7ffff) << 5) | rt;
}

// Sensitive-instruction predicate: the "select" stage.
static int sensitive(uint32_t w) {
    if ((w & 0xffffffe0u) == 0xd53bd040u) return 1; // MRS Xt, TPIDR_EL0
    if ((w & 0xffffffe0u) == 0xd51bd040u) return 2; // MSR TPIDR_EL0, Xt
    return 0;
}

static int adrp_target(uint32_t w, uintptr_t pc, uintptr_t *out) {
    if ((w & 0x9f000000u) != 0x90000000u) return 0;
    int64_t immlo = (int64_t)((w >> 29) & 3);
    int64_t immhi = (int64_t)((w >> 5) & 0x7ffff);
    int64_t imm = (immhi << 2) | immlo;
    if (imm & (1 << 20)) imm |= ~((1 << 21) - 1);
    *out = (pc & ~(uintptr_t)0xfff) + ((uintptr_t)imm << 12);
    return 1;
}

// "translate": copy the whole page, rewrite sensitive instructions and
// PC-relative references. Unknown encodings are left alone (the caller only
// traps pages we selected, so this prototype's decoder is deliberately narrow).
static uint8_t *translate_page(uintptr_t orig, const uint8_t *src) {
    uint8_t *cl = mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (cl == MAP_FAILED) return NULL;
    memcpy(cl, src, PAGE);
    size_t lit = 2048;
    for (size_t off = 0; off < PAGE; off += 4) {
        uint32_t w;
        memcpy(&w, cl + off, 4);
        int s = sensitive(w);
        if (s) {
            unsigned rt = w & 31;
            uint32_t nw = s == 1 ? enc_ldr_imm(rt, 19, 8) : enc_str_imm(rt, 19, 8);
            memcpy(cl + off, &nw, 4);
            continue;
        }
        uintptr_t target;
        if (adrp_target(w, orig + off, &target)) {
            if (lit + 8 > PAGE) { munmap(cl, PAGE); return NULL; }
            uint32_t nw = enc_ldr_lit(w & 31, (int64_t)lit - (int64_t)off);
            memcpy(cl + off, &nw, 4);
            memcpy(cl + lit, &target, 8);
            lit += 8;
        }
    }
    __builtin___clear_cache((char *)cl, (char *)cl + PAGE);
    if (mprotect(cl, PAGE, PROT_READ | PROT_EXEC)) { munmap(cl, PAGE); return NULL; }
    return cl;
}

static struct page_clone *find_page(uintptr_t orig) {
    for (unsigned i = 0; i < g_npages; i++)
        if (g_pages[i].orig == orig) return &g_pages[i];
    return NULL;
}

static void on_segv(int sig, siginfo_t *si, void *ctx) {
    (void)si;
    (void)sig;
    ucontext_t *uc = (ucontext_t *)ctx;
    uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc;
    uintptr_t page = pc & ~(uintptr_t)(PAGE - 1);
    struct page_clone *p = find_page(page);
    if (!p) _exit(121);
    g_traps++;
    uint32_t v = fnv1a((const uint8_t *)page, PAGE);
    if (!p->clone || p->version != v) {
        uint8_t *cl = translate_page(page, (const uint8_t *)page);
        if (!cl) _exit(122);
        if (p->clone) munmap(p->clone, PAGE);
        p->clone = cl;
        p->version = v;
        p->retranslates++;
        g_retranslates++;
    }
    p->traps++;
    uc->uc_mcontext.pc = (uintptr_t)(p->clone + (pc - page));
}

static uint32_t enc_adrp(uintptr_t pc, uintptr_t target, unsigned rd) {
    int64_t delta = ((int64_t)target - (int64_t)(pc & ~(uintptr_t)0xfff)) >> 12;
    uint32_t immlo = (uint32_t)(delta & 3);
    uint32_t immhi = (uint32_t)((delta >> 2) & 0x7ffff);
    return 0x90000000u | (immlo << 29) | (immhi << 5) | rd;
}

static void put(uint8_t *p, size_t off, uint32_t w) { memcpy(p + off, &w, 4); }

int main(void) {
    // install SIGSEGV on an alternate stack
    static uint8_t alt[65536];
    stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt, .ss_flags = 0 };
    if (sigaltstack(&ss, NULL)) { perror("sigaltstack"); return 1; }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGSEGV, &sa, NULL)) { perror("sigaction"); return 1; }

    // one mapping, two pages: guest code + a data page near it (ADRP range)
    uint8_t *arena = mmap(NULL, 2 * PAGE, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (arena == MAP_FAILED) { perror("mmap guest"); return 1; }
    uint8_t *gp = arena;
    ext_data = (uint64_t *)(arena + PAGE);
    *ext_data = 1000;
    put(gp, 0,  0xa9bf7bfdu); // stp x29, x30, [sp, #-16]!
    put(gp, 4,  0x910003fdu); // mov x29, sp
    put(gp, 8,  0xd2800540u); // movz x0, #42
    put(gp, 12, 0xd53bd041u); // mrs x1, tpidr_el0   (sensitive)
    put(gp, 16, 0x8b010000u); // add x0, x0, x1
    put(gp, 20, 0xd51bd040u); // msr tpidr_el0, x0   (sensitive)
    put(gp, 24, enc_adrp((uintptr_t)gp + 24, (uintptr_t)ext_data, 2)); // adrp x2, ext_data
    put(gp, 28, 0x91000042u | (unsigned)(((uintptr_t)ext_data & 0xfff) << 10)); // add x2, x2, #:lo12:ext_data
    put(gp, 32, 0xf9400043u); // ldr x3, [x2]
    put(gp, 36, 0x8b030000u); // add x0, x0, x3
    put(gp, 40, 0xa8c17bfdu); // ldp x29, x30, [sp], #16
    put(gp, 44, 0xd65f03c0u); // ret
    __builtin___clear_cache((char *)gp, (char *)gp + PAGE);
    // select: this page contains sensitive instructions -> take away EL0 exec
    if (mprotect(gp, PAGE, PROT_READ)) { perror("mprotect guest"); return 1; }
    g_pages[g_npages++] = (struct page_clone){ .orig = (uintptr_t)gp };

    // a normal page without sensitive instructions stays native RX (no traps)
    uint8_t *np = mmap(NULL, PAGE, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (np == MAP_FAILED) { perror("mmap normal"); return 1; }
    put(np, 0, 0xd2800a80u); // movz x0, #84
    put(np, 4, 0xd65f03c0u); // ret
    __builtin___clear_cache((char *)np, (char *)np + PAGE);
    long (*normal_fn)(void) = (void *)np;

    g_ledger.tpidr = 5;
    long (*guest)(void) = (void *)gp;

    printf("normal page (native, no trap): %ld (expected 84)\n", normal_fn());
    struct guest_ctx gc = { .ledger = &g_ledger };
    long r1 = call_guest2((void *)guest, &gc);
    printf("call#1 guest=%ld ledger.tpidr=%lu traps=%d retranslates=%d\n",
           r1, (unsigned long)g_ledger.tpidr, (int)g_traps, (int)g_retranslates);
    long t1 = (long)g_ledger.tpidr;
    long r2 = call_guest2((void *)guest, &gc);
    printf("call#2 guest=%ld ledger.tpidr=%lu traps=%d retranslates=%d\n",
           r2, (unsigned long)g_ledger.tpidr, (int)g_traps, (int)g_retranslates);
    // self-modifying guest: change movz #42 -> #43, cache must invalidate
    if (mprotect(gp, PAGE, PROT_READ | PROT_WRITE)) { perror("mprotect rw"); return 1; }
    put(gp, 8, 0xd2800560u); // movz x0, #43
    __builtin___clear_cache((char *)gp, (char *)gp + PAGE);
    if (mprotect(gp, PAGE, PROT_READ)) { perror("mprotect r"); return 1; }
    long r3 = call_guest2((void *)guest, &gc);
    printf("call#3 after self-mod guest=%ld ledger.tpidr=%lu traps=%d retranslates=%d\n",
           r3, (unsigned long)g_ledger.tpidr, (int)g_traps, (int)g_retranslates);
    // call#2 reads 47, writes 47+42+1000=1089; call#3 (self-modified #43)
    // reads 89, writes 89+43+1000=1132. One trap per entry; two translations.
    int ok = normal_fn() == 84 && r1 == 1047 && t1 == 47 && r2 == 1089 &&
             r3 == 1132 && (long)g_ledger.tpidr == 132 &&
             g_retranslates == 2 && g_traps == 3;
    printf("%s\n", ok ? "PASS sparse-henge" : "FAIL sparse-henge");
    return ok ? 0 : 1;
}
