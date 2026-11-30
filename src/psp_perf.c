/* psp_perf.c - see psp_perf.h. */
#include "psp_perf.h"

#if LINKS_PERF

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <pspkernel.h>

#include "psp_diag.h"

#define PERF_SAMPLE_US   1000u      /* base sleep of the sampler; a random 0..511 us is added so it never locks onto a 10 ms timer */
#define PERF_WINDOW_US   1000000u
#define PERF_DEPTH       16
#define PERF_LINE        336        /* psp_diag_log keeps 352 bytes of message */

typedef struct perf_track {
    volatile int cur;               /* bucket the owning thread is in right now; read by the sampler */
    int depth;
    int stack[PERF_DEPTH];
} perf_track;

volatile int psp_perf_on;
volatile unsigned int psp_perf_count[PERF_C_N];

static perf_track g_m, g_r;
static volatile int g_tid_main, g_tid_render, g_tid_tls, g_tid_perf;

/* Written by the render thread only (sums never reset, maxima cleared by the sampler after it reads them). */
static volatile unsigned int g_rf_frames, g_rf_frame_sum, g_rf_ge_sum, g_rf_hold_sum;
static volatile unsigned int g_rf_frame_max, g_rf_ge_max, g_rf_hold_max;

static void track_enter(perf_track *t, int bucket)
{
    if (t->depth < PERF_DEPTH) t->stack[t->depth] = t->cur;
    t->depth++;
    t->cur = bucket;
}

static void track_leave(perf_track *t, int base)
{
    if (t->depth <= 0) return;      /* entered before the tracker was running */
    t->depth--;
    t->cur = t->depth < PERF_DEPTH ? t->stack[t->depth] : base;
}

void psp_perf_main_enter(int bucket) { track_enter(&g_m, bucket); }
void psp_perf_main_leave(void) { track_leave(&g_m, PERF_M_OTHER); }
void psp_perf_main_resync(void) { g_m.depth = 0; g_m.cur = PERF_M_OTHER; }
void psp_perf_render_enter(int bucket) { track_enter(&g_r, bucket); }
void psp_perf_render_leave(void) { track_leave(&g_r, PERF_R_OTHER); }

void psp_perf_register_render(void) { g_r.depth = 0; g_r.cur = PERF_R_OTHER; g_tid_render = (int)sceKernelGetThreadId(); }
void psp_perf_register_tls(void) { g_tid_tls = (int)sceKernelGetThreadId(); }

void psp_perf_lock_wait_begin(int tid)
{
    if (tid == g_tid_main) track_enter(&g_m, PERF_M_LOCK);
    else if (tid == g_tid_render) track_enter(&g_r, PERF_R_LOCK);
}

void psp_perf_lock_wait_end(int tid)
{
    if (tid == g_tid_main) track_leave(&g_m, PERF_M_OTHER);
    else if (tid == g_tid_render) track_leave(&g_r, PERF_R_OTHER);
}

void psp_perf_context_begin(const char *kind)
{
    int b = PERF_M_OTHER;
    if (kind) {
        if (!strcmp(kind, "TIMER")) b = PERF_M_TIMER;
        else if (!strcmp(kind, "BOTTOM_HALF")) b = PERF_M_BH;
        else if (!strncmp(kind, "FD_", 3)) b = PERF_M_FD;
        else if (!strcmp(kind, "MAIN_LOOP")) b = PERF_M_REDRAW;
        else if (!strcmp(kind, "MOUSE_HANDLER")) b = PERF_M_EVENT;
    }
    track_enter(&g_m, b);
}

void psp_perf_context_end(void) { track_leave(&g_m, PERF_M_OTHER); }

void psp_perf_diag_begin(void)
{
    if ((int)sceKernelGetThreadId() == g_tid_main) track_enter(&g_m, PERF_M_DIAG);
}

void psp_perf_diag_end(void)
{
    if ((int)sceKernelGetThreadId() == g_tid_main) track_leave(&g_m, PERF_M_OTHER);
}

void psp_perf_render_frame(unsigned frame_us, unsigned ge_us, unsigned lock_hold_us)
{
    g_rf_frames++;
    g_rf_frame_sum += frame_us;
    g_rf_ge_sum += ge_us;
    g_rf_hold_sum += lock_hold_us;
    if (frame_us > g_rf_frame_max) g_rf_frame_max = frame_us;
    if (ge_us > g_rf_ge_max) g_rf_ge_max = ge_us;
    if (lock_hold_us > g_rf_hold_max) g_rf_hold_max = lock_hold_us;
}

/* ------------------------------------------------------------------------------------------------------------------ */

/* Samples -> ms per second, cumulative rounding so the printed buckets add up to exactly 1000. */
static void spread(const unsigned int *s, int n, unsigned int total, unsigned int *out)
{
    unsigned int cum = 0, prev = 0, h;
    int i;
    for (i = 0; i < n; i++) {
        cum += s[i];
        h = total ? (unsigned int)((unsigned long long)cum * 1000ull / total) : 0u;
        out[i] = h - prev;
        prev = h;
    }
}

static unsigned int rate(unsigned int delta, unsigned int win_us)
{
    return win_us ? (unsigned int)((unsigned long long)delta * 1000000ull / win_us) : 0u;
}

/* Run time of a thread in microseconds (runClocks ticks are microseconds); *ok = 0 when the kernel has no such thread. */
static unsigned int thread_run_us(int tid, int *ok)
{
    SceKernelThreadInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (tid <= 0 || sceKernelReferThreadStatus((SceUID)tid, &info) < 0) { *ok = 0; return 0; }
    *ok = 1;
    return (unsigned int)info.runClocks.low;
}

/* Append to line (kept NUL-terminated, never beyond PERF_LINE). */
static void cat(char *line, int *n, const char *fmt, ...)
{
    va_list ap;
    int w;
    if (*n >= PERF_LINE - 1) return;
    va_start(ap, fmt);
    w = vsnprintf(line + *n, (size_t)(PERF_LINE - *n), fmt, ap);
    va_end(ap);
    if (w < 0) return;
    *n += w;
    if (*n > PERF_LINE - 1) *n = PERF_LINE - 1;
}

/* microseconds -> "12.34" (milliseconds) */
static void fmt_ms(char *b, unsigned int us)
{
    snprintf(b, 16, "%u.%02u", us / 1000u, (us % 1000u) / 10u);
}

static int perf_thread(SceSize args, void *argp)
{
    unsigned int ms[PERF_M_N], rs[PERF_R_N];
    unsigned int ns = 0, nr = 0;
    unsigned int win_start, now, seed = 12345u;
    unsigned int cnt0[PERF_C_N], run0[4];
    int seen[4];
    unsigned int f_frames0 = 0, f_frame0 = 0, f_ge0 = 0, f_hold0 = 0;
    unsigned int t_s = 0;
    int i;
    (void)args; (void)argp;

    g_tid_perf = (int)sceKernelGetThreadId();
    memset(ms, 0, sizeof(ms));
    memset(rs, 0, sizeof(rs));
    memcpy(cnt0, (const void *)psp_perf_count, sizeof(cnt0));
    for (i = 0; i < 4; i++) { run0[i] = 0; seen[i] = 0; }
    win_start = (unsigned int)sceKernelGetSystemTimeLow();
    psp_diag_log("PERF", "started: sample=%uus+jitter window=%uus (main ms/s | render ms/s + per-frame ms | cpu = thread run time)",
        PERF_SAMPLE_US, PERF_WINDOW_US);

    for (;;) {
        int m, r;
        seed = seed * 1664525u + 1013904223u;
        sceKernelDelayThread(PERF_SAMPLE_US + ((seed >> 16) & 0x1FFu));

        m = g_m.cur;
        r = g_r.cur;
        if (m >= 0 && m < PERF_M_N) { ms[m]++; ns++; }
        if (g_tid_render && r >= 0 && r < PERF_R_N) { rs[r]++; nr++; }

        now = (unsigned int)sceKernelGetSystemTimeLow();
        if ((unsigned int)(now - win_start) >= PERF_WINDOW_US) {
            unsigned int win_us = now - win_start;
            unsigned int mo[PERF_M_N], ro[PERF_R_N];
            unsigned int cnt[PERF_C_N], d[PERF_C_N];
            unsigned int fr, fsum, gsum, hsum, fmax, gmax, hmax, fps10, ge10;
            unsigned int run[4], cpu[4], cpu_sum;
            int ok[4];
            char line[PERF_LINE];
            int n;

            t_s++;
            spread(ms, PERF_M_N, ns, mo);
            spread(rs, PERF_R_N, nr, ro);
            memcpy(cnt, (const void *)psp_perf_count, sizeof(cnt));
            for (i = 0; i < PERF_C_N; i++) { d[i] = cnt[i] - cnt0[i]; cnt0[i] = cnt[i]; }

            /* main thread */
            n = snprintf(line, sizeof(line),
                "t=%us main ms/s: other=%u timer=%u bh=%u fd=%u redraw=%u event=%u input=%u sleep=%u draw=%u lock=%u poll=%u diag=%u",
                t_s, mo[PERF_M_OTHER], mo[PERF_M_TIMER], mo[PERF_M_BH], mo[PERF_M_FD], mo[PERF_M_REDRAW], mo[PERF_M_EVENT],
                mo[PERF_M_INPUT], mo[PERF_M_SLEEP], mo[PERF_M_DRAW], mo[PERF_M_LOCK], mo[PERF_M_POLL], mo[PERF_M_DIAG]);
            if (n < 0) n = 0;
            if (n > PERF_LINE - 1) n = PERF_LINE - 1;
            cat(line, &n, " | blits/s=%u (%u kpx/s)", rate(d[PERF_C_BLIT], win_us), rate(d[PERF_C_BLIT_PX], win_us) / 1000u);
            cat(line, &n, " fills/s=%u (%u kpx/s)", rate(d[PERF_C_FILL], win_us), rate(d[PERF_C_FILL_PX], win_us) / 1000u);
            cat(line, &n, " scrolls/s=%u (%u kpx/s)", rate(d[PERF_C_SCROLL], win_us), rate(d[PERF_C_SCROLL_PX], win_us) / 1000u);
            psp_diag_log("PERF", "%s", line);

            /* render thread */
            fr = g_rf_frames; fsum = g_rf_frame_sum; gsum = g_rf_ge_sum; hsum = g_rf_hold_sum;
            fmax = g_rf_frame_max; gmax = g_rf_ge_max; hmax = g_rf_hold_max;
            g_rf_frame_max = g_rf_ge_max = g_rf_hold_max = 0;
            {
                unsigned int nf = fr - f_frames0, sf = fsum - f_frame0, sg = gsum - f_ge0, sh = hsum - f_hold0;
                unsigned int af = nf ? sf / nf : 0u, ag = nf ? sg / nf : 0u, ah = nf ? sh / nf : 0u;
                char b_af[16], b_fmax[16], b_ag[16], b_gmax[16], b_ah[16], b_hmax[16];
                f_frames0 = fr; f_frame0 = fsum; f_ge0 = gsum; f_hold0 = hsum;
                fps10 = (unsigned int)((unsigned long long)nf * 10000000ull / (unsigned long long)(win_us ? win_us : 1u));
                ge10 = (unsigned int)((unsigned long long)sg * 1000ull / (unsigned long long)(win_us ? win_us : 1u));   /* tenths of a percent */
                fmt_ms(b_af, af); fmt_ms(b_fmax, fmax);
                fmt_ms(b_ag, ag); fmt_ms(b_gmax, gmax);
                fmt_ms(b_ah, ah); fmt_ms(b_hmax, hmax);
                if (g_tid_render) {
                    n = snprintf(line, sizeof(line),
                        "t=%us render ms/s: idle=%u build=%u lock=%u ge=%u vsync=%u swap=%u other=%u",
                        t_s, ro[PERF_R_IDLE], ro[PERF_R_BUILD], ro[PERF_R_LOCK], ro[PERF_R_GE], ro[PERF_R_VSYNC],
                        ro[PERF_R_SWAP], ro[PERF_R_OTHER]);
                    if (n < 0) n = 0;
                    if (n > PERF_LINE - 1) n = PERF_LINE - 1;
                    cat(line, &n, " | frames=%u fps=%u.%u frame_ms avg=%s max=%s ge_ms avg=%s max=%s lock_hold_ms avg=%s max=%s ge_busy=%u.%u%%",
                        nf, fps10 / 10u, fps10 % 10u, b_af, b_fmax, b_ag, b_gmax, b_ah, b_hmax, ge10 / 10u, ge10 % 10u);
                    psp_diag_log("PERF", "%s", line);
                }
            }

            /* thread run time; a thread's first sighting only sets its baseline */
            run[0] = thread_run_us(g_tid_main, &ok[0]);
            run[1] = thread_run_us(g_tid_render, &ok[1]);
            run[2] = thread_run_us(g_tid_tls, &ok[2]);
            run[3] = thread_run_us(g_tid_perf, &ok[3]);
            cpu_sum = 0;
            for (i = 0; i < 4; i++) {
                cpu[i] = 0;
                if (ok[i] && !seen[i]) { seen[i] = 1; run0[i] = run[i]; ok[i] = 0; }
                else if (ok[i]) {
                    cpu[i] = (unsigned int)((unsigned long long)(run[i] - run0[i]) * 1000ull / (unsigned long long)win_us);
                    run0[i] = run[i];
                    cpu_sum += cpu[i];
                }
            }
            n = snprintf(line, sizeof(line), "t=%us cpu ms/s (thread run time):", t_s);
            if (n < 0) n = 0;
            if (n > PERF_LINE - 1) n = PERF_LINE - 1;
            for (i = 0; i < 4; i++) {
                static const char *const nm[4] = { "main", "render", "tls", "perf" };
                if (ok[i]) cat(line, &n, " %s=%u", nm[i], cpu[i]);
                else cat(line, &n, " %s=n/a", nm[i]);
            }
            cat(line, &n, " | these threads total=%u of 1000", cpu_sum);
            psp_diag_log("PERF", "%s", line);

            memset(ms, 0, sizeof(ms));
            memset(rs, 0, sizeof(rs));
            ns = nr = 0;
            win_start = now;
        }
    }
    return 0;
}

int psp_perf_init(void)
{
    SceUID th;
    if (psp_perf_on) return 0;
    memset(&g_m, 0, sizeof(g_m));
    memset(&g_r, 0, sizeof(g_r));
    g_m.cur = PERF_M_OTHER;
    g_r.cur = PERF_R_OTHER;
    g_tid_main = (int)sceKernelGetThreadId();
    /* Created at startup, before the heap is under pressure (a late sceKernelCreateThread can fail on a fragmented tail). */
    th = sceKernelCreateThread("Links2Perf", perf_thread, 16, 16 * 1024, PSP_THREAD_ATTR_USER, NULL);
    if (th < 0) {
        psp_diag_log("PERF", "sampler thread create failed result=%08X; instrumentation off", (unsigned int)th);
        return (int)th;
    }
    psp_perf_on = 1;
    {
        int r = sceKernelStartThread(th, 0, NULL);
        if (r < 0) {
            psp_perf_on = 0;
            psp_diag_log("PERF", "sampler thread start failed result=%08X; instrumentation off", (unsigned int)r);
            sceKernelDeleteThread(th);
            return r;
        }
    }
    return 0;
}

#endif /* LINKS_PERF */
