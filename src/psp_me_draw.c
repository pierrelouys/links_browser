#include "psp_me_draw.h"
#include <stdint.h>
#include <string.h>
#include <malloc.h>
#include <pspkernel.h>
#include "psp_diag.h"

#define DLOG(...) psp_diag_log("ME_DRAW", __VA_ARGS__)
#define LOG_FIRST_OPS 24u

#ifdef NH_USE_ME
#include <me-core-mapper/me-core.h>   /* defines the ME entry code: include exactly once */
#define PLAT_UC(p) ((volatile void *)(0x40000000u | (uintptr_t)(p)))
#define PLAT_WB(p, n) sceKernelDcacheWritebackRange((void *)(p), (unsigned)(n))
#define PLAT_WBINV(p, n) sceKernelDcacheWritebackInvalidateRange((void *)(p), (unsigned)(n))
#define PLAT_WBINV_ALL() sceKernelDcacheWritebackInvalidateAll()
#define PLAT_SYNC() asm volatile("sync" ::: "memory")
#define PLAT_NOW_MS() ((unsigned int)(sceKernelGetSystemTimeLow() / 1000u))
#endif

#ifdef NH_USE_ME
#define PLAT_UC_OR_PLAIN(p) PLAT_UC(p)
#define PLAT_WB_SRC(p, n) PLAT_WB(p, n)
#else
#define PLAT_UC_OR_PLAIN(p) (p)
#define PLAT_WB_SRC(p, n) ((void)(p), (void)(n))
#endif

#define ME_MAGIC 0xC0DEC0DEu
#define RING_N 256u                 /* entries, power of two */
#define RING_MASK (RING_N - 1u)

#define OP_BLIT 1u
#define OP_FILL 2u

/* entry words: 0 op, 1 dst byte offset, 2 row bytes, 3 rows, 4 src pointer / fill colour, 5 src skip, 6 src span */
typedef struct {
    volatile uint32_t magic;    /* ME: set when its worker runs */
    volatile uint32_t head;     /* host: next entry to write */
    volatile uint32_t tail;     /* ME: next entry to execute */
    volatile uint32_t base;     /* framebuffer (uncached) */
    volatile uint32_t pitch;    /* framebuffer bytes per row */
    volatile uint32_t psz;      /* bytes per pixel */
    volatile uint32_t dbg_stage;   /* ME: 1 started, 2 executing, 3 entry done */
    volatile uint32_t dbg_op;      /* ME: op of the entry being/last executed */
    volatile uint32_t dbg_dst;     /* ME: absolute destination of that entry */
    volatile uint32_t dbg_src;     /* ME: src pointer / colour of that entry */
    volatile uint32_t dbg_tail;    /* ME: index of that entry */
    volatile uint32_t dbg_beat;    /* ME: idle-loop heartbeat */
    volatile uint32_t pad[4];
    volatile uint32_t e[RING_N][8];
} __attribute__((aligned(64))) MeDrawRing;

static MeDrawRing g_ring_store;
static volatile MeDrawRing *g_ring;     /* uncached alias; read once by the ME at start */
static uint32_t g_head;                 /* host copy of head */
static int g_state;                     /* 0 untried, 1 running */

/* ------------------------------------------------------------- pixel work (ME or CPU) */

static void draw_exec(volatile MeDrawRing *r, volatile uint32_t *e) {
    uint32_t op = e[0], off = e[1], rb = e[2], rows = e[3], a = e[4], skip = e[5];
    uint32_t pitch = r->pitch, psz = r->psz;
    uint8_t *dst = (uint8_t *)(uintptr_t)(r->base + off);
    uint32_t y;
    if (op == OP_BLIT) {
        const uint8_t *src = (const uint8_t *)(uintptr_t)a;
#ifdef NH_USE_ME
        meLibDcacheInvalidateRange(a & ~63u, ((e[6] + (a & 63u)) + 63u) & ~63u);
#endif
        for (y = 0; y < rows; y++) {
            if ((((uintptr_t)dst | (uintptr_t)src | rb) & 3u) == 0) {
                volatile uint32_t *d = (volatile uint32_t *)dst;
                const uint32_t *s = (const uint32_t *)src;
                uint32_t n = rb >> 2, i;
                for (i = 0; i < n; i++) d[i] = s[i];
            } else {
                uint32_t i;
                for (i = 0; i < rb; i++) dst[i] = src[i];
            }
            dst += pitch;
            src += skip;
        }
    } else if (op == OP_FILL) {
        for (y = 0; y < rows; y++) {
            uint32_t i;
            if (psz == 4) {
                volatile uint32_t *d = (volatile uint32_t *)dst;
                uint32_t n = rb >> 2;
                for (i = 0; i < n; i++) d[i] = a;
            } else {
                volatile uint16_t *d = (volatile uint16_t *)dst;
                uint32_t n = rb >> 1;
                for (i = 0; i < n; i++) d[i] = (uint16_t)a;
            }
            dst += pitch;
        }
    }
}

#ifdef NH_USE_ME
__attribute__((noinline, aligned(4)))
void meLibOnProcess(void) {
    volatile MeDrawRing *r;
    uint32_t beat = 0;
    meLibDcacheWritebackInvalidateAll();
    r = g_ring;
    r->dbg_stage = 1;           /* ME entered meLibOnProcess, ring pointer read */
    r->magic = ME_MAGIC;
    meLibSync();
    for (;;) {
        uint32_t t = r->tail;
        if (t != r->head) {
            volatile uint32_t *e = r->e[t & RING_MASK];
            r->dbg_stage = 2;   /* executing */
            r->dbg_op = e[0];
            r->dbg_dst = r->base + e[1];
            r->dbg_src = e[4];
            r->dbg_tail = t;
            meLibSync();
            draw_exec(r, e);
            meLibSync();
            r->dbg_stage = 3;   /* finished entry */
            r->tail = t + 1u;
            meLibSync();
        } else {
            r->dbg_beat = ++beat;
            meLibDelayPipeline();
        }
    }
}
#endif

/* ------------------------------------------------------------------------- host side */

#ifdef NH_USE_ME
/* ---- kernel-mode probe (run through kcall.prx, seg 0): what did meLibDefaultInit really leave behind? ---- */
static volatile uint32_t g_probe[8];
static int g_kcall_ok;      /* kcall.prx is loaded: kcall() may be used */
static int me_probe_kernel(void) {
    volatile uint32_t *hs = (volatile uint32_t *)0xbfc00000u;          /* ME_HANDLER_BASE */
    const uint32_t *sec = (const uint32_t *)&__start__me_section;
    uint32_t words = (uint32_t)((&__stop__me_section - &__start__me_section) / 4), i, same = 0;
    g_probe[0] = *(volatile uint32_t *)0x88300018u;                    /* witness word (table id) */
    g_probe[1] = words;
    for (i = 0; i < words; i++) if (hs[i] == sec[i]) same++;
    g_probe[2] = same;
    g_probe[3] = hs[0];
    g_probe[4] = words ? sec[0] : 0;
    g_probe[5] = *(volatile uint32_t *)0xbc100040u;                    /* tachyon/ME reset-ish status, informational */
    return 0;
}

static int me_probe_const(void) { return 0x5A5A; }

/* Are the kcall.prx imports bound? A bound PSP import stub is "jr ra; syscall N" (0x03E00008, 0x0000xxxC);
 * an unbound one is just "jr ra; nop"/"move v0,zero", which returns 0 without doing anything. */
static void me_probe_stubs(void) {
    const volatile uint32_t *k2 = (const volatile uint32_t *)(void *)kcall_2;
    const volatile uint32_t *k3 = (const volatile uint32_t *)(void *)kcall_3;
    const volatile uint32_t *ki = (const volatile uint32_t *)(void *)kinit;
    const volatile uint32_t *dt = (const volatile uint32_t *)(void *)sceKernelDelayThread;   /* known-bound reference */
    DLOG("STUBS kcall_2 @%p: %08X %08X %08X | kcall_3 @%p: %08X %08X | kinit @%p: %08X %08X",
         (void *)k2, (unsigned)k2[0], (unsigned)k2[1], (unsigned)k2[2], (void *)k3, (unsigned)k3[0], (unsigned)k3[1],
         (void *)ki, (unsigned)ki[0], (unsigned)ki[1]);
    DLOG("STUBS sceKernelDelayThread @%p (reference, bound): %08X %08X", (void *)dt, (unsigned)dt[0], (unsigned)dt[1]);
}

static void me_probe(const char *when) {
    int rc, rc_const;
    me_probe_stubs();
    rc_const = kcall(me_probe_const, 0);
    DLOG("PROBE %s: kcall(const 0x5A5A) returned 0x%X (0 = kcall did not run the function)", when, (unsigned)rc_const);
    memset((void *)g_probe, 0, sizeof(g_probe));
    sceKernelDcacheWritebackInvalidateAll();
    rc = kcall(me_probe_kernel, 0);
    sceKernelDcacheWritebackInvalidateAll();
    DLOG("PROBE %s: kcall rc=%d witness=%08X (T2=279C637C FAT=279C1D44) handler_words=%u copied_ok=%u/%u "
         "handler[0]=%08X section[0]=%08X reg_bc100040=%08X",
         when, rc, (unsigned)g_probe[0], (unsigned)g_probe[1], (unsigned)g_probe[2], (unsigned)g_probe[1],
         (unsigned)g_probe[3], (unsigned)g_probe[4], (unsigned)g_probe[5]);
    DLOG("PROBE %s: &__start__me_section=%p &__stop__me_section=%p &meLibHandler=%p &meLibOnProcess=%p",
         when, (void *)&__start__me_section, (void *)&__stop__me_section, (void *)meLibHandler, (void *)meLibOnProcess);
}

static void me_draw_dump(const char *why) {
    DLOG("DUMP why=%s magic=%08X head=%u tail=%u g_head=%u base=%08X pitch=%u psz=%u",
         why, (unsigned)g_ring->magic, (unsigned)g_ring->head, (unsigned)g_ring->tail, (unsigned)g_head,
         (unsigned)g_ring->base, (unsigned)g_ring->pitch, (unsigned)g_ring->psz);
    DLOG("DUMP me_stage=%u me_op=%u me_dst=%08X me_src=%08X me_tail=%u me_beat=%u",
         (unsigned)g_ring->dbg_stage, (unsigned)g_ring->dbg_op, (unsigned)g_ring->dbg_dst,
         (unsigned)g_ring->dbg_src, (unsigned)g_ring->dbg_tail, (unsigned)g_ring->dbg_beat);
}

static void me_draw_dead(const char *why) {
    DLOG("FATAL %s - exiting", why);
    if (g_kcall_ok) me_probe("at fatal");
    me_draw_dump(why);
    sceKernelExitGame();
    for (;;) sceKernelDelayThread(1000000);
}

/* wait until tail >= target (counts, wrap-safe) */
static void wait_tail(uint32_t target) {
    unsigned int t0 = 0;
    int spins = 0;
    static unsigned int waits;
    if (++waits <= 8u) DLOG("wait_tail #%u target=%u tail=%u head=%u stage=%u", waits, (unsigned)target,
                            (unsigned)g_ring->tail, (unsigned)g_head, (unsigned)g_ring->dbg_stage);
    while ((int32_t)(g_ring->tail - target) < 0) {
        if (++spins < 64) continue;
        if (!t0) t0 = PLAT_NOW_MS();
        else if (PLAT_NOW_MS() - t0 > 3000u) {
            DLOG("wait_tail timeout target=%u", (unsigned)target);
            me_draw_dead("ring did not drain within 3000 ms");
        }
    }
}
#endif

void *me_draw_alloc_fb(unsigned size) {
#ifdef NH_USE_ME
    void *raw = memalign(64, (size + 63u) & ~63u);
    if (!raw) { DLOG("alloc_fb: memalign(%u) FAILED, keeping VRAM buffer", size); return NULL; }
    memset(raw, 0, size);
    PLAT_WBINV(raw, (size + 63u) & ~63u);
    DLOG("alloc_fb: RAM framebuffer %p size=%u (uncached alias %p); ME cannot write VRAM", raw, size, (void *)PLAT_UC(raw));
    return (void *)PLAT_UC(raw);
#else
    (void)size;
    return NULL;
#endif
}

int me_draw_start(void) {
    if (g_state) return 1;
    g_state = 1;
    DLOG("start: begin ring_store=%p size=%u entries=%u", (void *)&g_ring_store, (unsigned)sizeof(g_ring_store), RING_N);
#ifdef NH_USE_ME
    DLOG("start: mode=real ME; meLibOnProcess=%p", (void *)meLibOnProcess);
#else
    DLOG("start: mode=CPU synchronous (ME_DRAW=0)");
#endif
    g_ring = (volatile MeDrawRing *)PLAT_UC_OR_PLAIN(&g_ring_store);
#ifdef NH_USE_ME
    DLOG("start: g_ring uncached alias=%p", (void *)g_ring);
    PLAT_WBINV(&g_ring_store, sizeof(g_ring_store));
    DLOG("start: WBINV ring done");
    memset((void *)g_ring, 0, sizeof(g_ring_store));
    g_head = 0;
    DLOG("start: ring zeroed through uncached alias");
    PLAT_WBINV_ALL();       /* the ME reads g_ring from RAM */
    DLOG("start: WBINV_ALL done, calling meLibDefaultInit (extract kcall.prx, load, reset ME)");
    {
        int rc = meLibDefaultInit();
        unsigned int t0;
        DLOG("start: meLibDefaultInit returned %d (0x%08X) T2_TABLE=%d IMG_TABLE=%d", rc, (unsigned)rc,
             (int)ME_CORE_T2_IMG_TABLE, (int)ME_CORE_IMG_TABLE);
        if (rc < 0) me_draw_dead("meLibDefaultInit failed (ERROR_ON_WRITE_PRX=-3 LOAD_PRX=-4 KINIT=-5 ME_IMG=-6; kcall.prx must be writable next to the EBOOT, CFW needed)");
        /* rc >= 0 is success (negative = error). 2/3 is the table id nhentai insists on; here the
         * call returned 0 although nothing failed, so carry on and let the ME handshake decide. */
        if (rc != ME_CORE_T2_IMG_TABLE && rc != ME_CORE_IMG_TABLE)
            DLOG("start: WARNING rc=%d is not a table id (2/3); continuing to the ME handshake", rc);
        g_kcall_ok = 1;
        me_probe("after init");
        t0 = PLAT_NOW_MS();
        DLOG("start: waiting for ME magic");
        while (g_ring->magic != ME_MAGIC) {
            if (PLAT_NOW_MS() - t0 > 1500u) me_draw_dead("ME worker did not answer within 1500 ms");
            sceKernelDelayThread(1000);
        }
        DLOG("start: ME answered after %u ms, me_stage=%u", PLAT_NOW_MS() - t0, (unsigned)g_ring->dbg_stage);
    }
#else
    memset((void *)g_ring, 0, sizeof(g_ring_store));
    g_head = 0;
#endif
    DLOG("start: done");
    return 1;
}

void me_draw_fence(void) {
#ifdef NH_USE_ME
    if (g_ring->tail != g_head) wait_tail(g_head);
#endif
    {
        static unsigned int calls;
        if (++calls <= 4u) DLOG("fence #%u ok head=%u", calls, (unsigned)g_head);
    }
}

void me_draw_configure(void *base, int pitch_bytes, int pixel_bytes) {
    DLOG("configure: base=%p pitch=%d psz=%d head=%u (fencing first)", base, pitch_bytes, pixel_bytes, (unsigned)g_head);
    me_draw_fence();
    DLOG("configure: fence ok");
    g_ring->base = (uint32_t)(uintptr_t)base;
    g_ring->pitch = (uint32_t)pitch_bytes;
    g_ring->psz = (uint32_t)pixel_bytes;
#ifdef NH_USE_ME
    PLAT_SYNC();
#endif
    DLOG("configure: done");
}

static volatile uint32_t *ring_slot(void) {
    if (!g_state || !g_ring) { DLOG("ring_slot called before me_draw_start"); }
#ifdef NH_USE_ME
    if (g_head - g_ring->tail >= RING_N) wait_tail(g_head - RING_N + 1u);
#endif
    return g_ring->e[g_head & RING_MASK];
}

static void log_op(const char *name, volatile uint32_t *e) {
    static unsigned int n;
    if (++n <= LOG_FIRST_OPS)
        DLOG("op #%u %s head=%u dst_off=%u row_bytes=%u rows=%u a=%08X skip=%u span=%u", n, name, (unsigned)g_head,
             (unsigned)e[1], (unsigned)e[2], (unsigned)e[3], (unsigned)e[4], (unsigned)e[5], (unsigned)e[6]);
}

static void ring_commit(volatile uint32_t *e) {
#ifdef NH_USE_ME
    PLAT_SYNC();
    g_head++;
    g_ring->head = g_head;
    PLAT_SYNC();
#else
    draw_exec(g_ring, e);
#endif
}

void me_draw_blit(unsigned dst_off, const void *src, unsigned row_bytes, unsigned rows, unsigned src_skip) {
    volatile uint32_t *e;
    unsigned span = src_skip * (rows - 1u) + row_bytes;
    /* the ME reads RAM: push our dirty lines out first */
    PLAT_WB_SRC(src, span);
    e = ring_slot();
    e[1] = dst_off; e[2] = row_bytes; e[3] = rows;
    e[4] = (uint32_t)(uintptr_t)src; e[5] = src_skip; e[6] = span;
    e[0] = OP_BLIT;
    log_op("BLIT", e);
    ring_commit(e);
}

void me_draw_fill(unsigned dst_off, unsigned row_bytes, unsigned rows, unsigned color) {
    volatile uint32_t *e = ring_slot();
    e[1] = dst_off; e[2] = row_bytes; e[3] = rows; e[4] = color; e[5] = 0; e[6] = 0;
    e[0] = OP_FILL;
    log_op("FILL", e);
    ring_commit(e);
}
