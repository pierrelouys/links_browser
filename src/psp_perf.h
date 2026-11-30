#ifndef LINKS2_PSP_PERF_H
#define LINKS2_PSP_PERF_H

/* Coarse busy/idle attribution for the PSP port: how busy the browser thread, the render thread and the GE really are.
 *
 * Three lines are written once per second (tag PERF):
 *   main    - where the browser (main) thread's wall time goes, ms per second, buckets add up to 1000.
 *             Sampled at ~1 kHz by a small high-priority thread that reads which bucket the main thread is in, so the
 *             draw / blit paths pay only a few stores per entry (no system call, no timestamp).
 *   render  - the render thread: exact per-frame timing (frame, GE wait, framebuffer lock hold) plus sampled buckets.
 *   cpu     - run time of each thread as the kernel counts it (sceKernelReferThreadStatus runClocks, 1 tick = 1 us),
 *             i.e. time actually executing, not time spent preempted or blocked.
 *
 * Buckets are exclusive: time is charged to the innermost bucket entered, so a nested bucket is not also counted in its
 * parent.  Only the owning thread may enter/leave its own track.
 *
 * "ge" in the render line is the time the render thread spends in sceGuFinish + sceGuSync(0,0) of each list, i.e. the
 * GE's execution time as seen by the CPU (the GE is idle whenever the render thread is anywhere else).
 *
 * Build with `make PERF=0` (-DLINKS_PERF=0) to compile every hook away.
 */
#ifndef LINKS_PERF
#define LINKS_PERF 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Main thread buckets. */
enum {
    PERF_M_OTHER,    /* main-loop glue and anything not listed below */
    PERF_M_TIMER,    /* timer callbacks (not input) */
    PERF_M_BH,       /* bottom halves */
    PERF_M_FD,       /* fd read/write/error handlers: network data, parsing */
    PERF_M_REDRAW,   /* redraw_all_terminals: layout / view code, without the pixel work below */
    PERF_M_EVENT,    /* mouse handler dispatch */
    PERF_M_INPUT,    /* pspInputThread timer callback, without its sleep */
    PERF_M_SLEEP,    /* sceKernelDelayThread inside the input callback */
    PERF_M_DRAW,     /* software drawing into the virtual framebuffer (blit / fill / scroll / mouse cursor) */
    PERF_M_LOCK,     /* blocked on the framebuffer lock (render thread holds it) */
    PERF_M_POLL,     /* waiting in the socket poll: idle */
    PERF_M_DIAG,     /* writing diagnostics */
    PERF_M_N
};

/* Render thread buckets. */
enum {
    PERF_R_OTHER,    /* loop overhead, firmware utility mode */
    PERF_R_IDLE,     /* nothing dirty: sleeping */
    PERF_R_BUILD,    /* CPU building the lists (everything in a frame that is not one of the following) */
    PERF_R_LOCK,     /* blocked on the framebuffer lock (main thread is drawing) */
    PERF_R_GE,       /* waiting for the GE to finish a list */
    PERF_R_VSYNC,    /* waiting for vblank */
    PERF_R_SWAP,     /* swapping buffers */
    PERF_R_N
};

/* Counters written by the main thread. */
enum {
    PERF_C_BLIT, PERF_C_BLIT_PX,
    PERF_C_FILL, PERF_C_FILL_PX,     /* fills, h/v lines */
    PERF_C_SCROLL, PERF_C_SCROLL_PX,
    PERF_C_N
};

#if LINKS_PERF

extern volatile int psp_perf_on;
extern volatile unsigned int psp_perf_count[PERF_C_N];

int  psp_perf_init(void);                     /* main thread, once, early */
void psp_perf_main_enter(int bucket);
void psp_perf_main_leave(void);
void psp_perf_main_resync(void);              /* top of the main loop: drop any scope left open by a longjmp */
void psp_perf_render_enter(int bucket);
void psp_perf_render_leave(void);
void psp_perf_register_render(void);          /* called by the render thread */
void psp_perf_register_tls(void);             /* called by the TLS worker thread */
void psp_perf_lock_wait_begin(int tid);       /* either thread, around the blocking wait for the framebuffer lock */
void psp_perf_lock_wait_end(int tid);
void psp_perf_context_begin(const char *kind);  /* main thread callback context (psp_diag_context_begin) */
void psp_perf_context_end(void);
void psp_perf_diag_begin(void);               /* any thread; charges the main thread's DIAG bucket when it is the caller */
void psp_perf_diag_end(void);
/* One frame done by the render thread; all values in microseconds. */
void psp_perf_render_frame(unsigned frame_us, unsigned ge_us, unsigned lock_hold_us);

#define PSP_PERF_M_ENTER(b)        do { if (psp_perf_on) psp_perf_main_enter(b); } while (0)
#define PSP_PERF_M_LEAVE()         do { if (psp_perf_on) psp_perf_main_leave(); } while (0)
#define PSP_PERF_M_RESYNC()        do { if (psp_perf_on) psp_perf_main_resync(); } while (0)
#define PSP_PERF_R_ENTER(b)        do { if (psp_perf_on) psp_perf_render_enter(b); } while (0)
#define PSP_PERF_R_LEAVE()         do { if (psp_perf_on) psp_perf_render_leave(); } while (0)
#define PSP_PERF_REGISTER_RENDER() do { if (psp_perf_on) psp_perf_register_render(); } while (0)
#define PSP_PERF_REGISTER_TLS()    do { if (psp_perf_on) psp_perf_register_tls(); } while (0)
#define PSP_PERF_LOCK_WAIT_BEGIN(t) do { if (psp_perf_on) psp_perf_lock_wait_begin(t); } while (0)
#define PSP_PERF_LOCK_WAIT_END(t)   do { if (psp_perf_on) psp_perf_lock_wait_end(t); } while (0)
#define PSP_PERF_CONTEXT_BEGIN(k)  do { if (psp_perf_on) psp_perf_context_begin(k); } while (0)
#define PSP_PERF_CONTEXT_END()     do { if (psp_perf_on) psp_perf_context_end(); } while (0)
#define PSP_PERF_DIAG_BEGIN()      do { if (psp_perf_on) psp_perf_diag_begin(); } while (0)
#define PSP_PERF_DIAG_END()        do { if (psp_perf_on) psp_perf_diag_end(); } while (0)
#define PSP_PERF_RENDER_FRAME(f, g, h) do { if (psp_perf_on) psp_perf_render_frame((f), (g), (h)); } while (0)
#define PSP_PERF_COUNT(c, n)       do { if (psp_perf_on) psp_perf_count[c] += (unsigned int)(n); } while (0)

#else /* !LINKS_PERF */

#define psp_perf_init() (0)
#define PSP_PERF_M_ENTER(b)          ((void)0)
#define PSP_PERF_M_LEAVE()           ((void)0)
#define PSP_PERF_M_RESYNC()          ((void)0)
#define PSP_PERF_R_ENTER(b)          ((void)0)
#define PSP_PERF_R_LEAVE()           ((void)0)
#define PSP_PERF_REGISTER_RENDER()   ((void)0)
#define PSP_PERF_REGISTER_TLS()      ((void)0)
#define PSP_PERF_LOCK_WAIT_BEGIN(t)  ((void)0)
#define PSP_PERF_LOCK_WAIT_END(t)    ((void)0)
#define PSP_PERF_CONTEXT_BEGIN(k)    ((void)0)
#define PSP_PERF_CONTEXT_END()       ((void)0)
#define PSP_PERF_DIAG_BEGIN()        ((void)0)
#define PSP_PERF_DIAG_END()          ((void)0)
#define PSP_PERF_RENDER_FRAME(f, g, h) ((void)0)
#define PSP_PERF_COUNT(c, n)         ((void)0)

#endif /* LINKS_PERF */

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_PERF_H */
