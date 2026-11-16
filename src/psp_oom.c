/* Recoverable PSP out-of-memory handling.
 * The normal allocator retries once after releasing reclaimable caches. If the
 * request still cannot be satisfied, OOM unwinds protected browser callbacks
 * to the select loop, aborts the in-progress load and displays a modal error.
 */
#include "links.h"
#ifdef PSP
#include <pspkernel.h>
#include <pspdebug.h>
/* Use the PSPSDK prototypes from these headers; do not redeclare kernel APIs. */
#include "psp_oom.h"
#include "psp_diag.h"
#include "psp_memory.h"

#define PSP_OOM_RESERVE_BYTES (96U * 1024U)
#define PSP_OOM_URL_BYTES 192
#define PSP_OOM_FILE_BYTES 80

static void *g_oom_reserve;
static int g_oom_pending;
static int g_reclaiming;
static int g_recovery_active;
static int g_dialog_attempted;
static jmp_buf *g_loop_env;
static struct session *g_oom_session;
static char g_oom_url[PSP_OOM_URL_BYTES];
static unsigned long g_oom_request_id;
static size_t g_failed_size;
static int g_failed_line;
static char g_failed_file[PSP_OOM_FILE_BYTES];
static char g_failed_operation[16];

static void copy_text(char *dst, size_t capacity, const char *src)
{
    size_t i = 0;
    if (!capacity) return;
    if (!src) src = "";
    while (i + 1 < capacity && src[i]) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = 0;
}

static int reclaim_once(void)
{
    int freed = 0;
    if (g_reclaiming) return 0;
    g_reclaiming = 1;
    if (g_oom_reserve) {
        free(g_oom_reserve);
        g_oom_reserve = NULL;
        freed = 1;
    }
    psp_diag_log("OOM_RECLAIM", "begin cache release; failed_request=%s:%d bytes=%lu",
        g_failed_file, g_failed_line, (unsigned long)g_failed_size);
    /* Do not call free_all_caches(): it destroys the cache-upcall registry.
     * Repeat the SH_FREE_ALL sweep just like free_all_caches(), but keep the
     * registry and cap iterations so a defective cache callback cannot loop
     * forever while the allocator is already under pressure. */
    {
        int pass;
        for (pass = 0; pass < 16; ++pass) {
            int result = shrink_memory(SH_FREE_ALL);
            if (result & ST_SOMETHING_FREED) freed = 1;
            else break;
        }
    }
    psp_diag_log("OOM_RECLAIM", "complete freed_any=%d kernel_free=%d kernel_largest=%d",
        freed, sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    g_reclaiming = 0;
    return freed;
}

static void log_allocation_failure(void)
{
    unsigned int available = 0;
    int have_available = psp_memory_get_available(&available);
    psp_diag_log("OUT_OF_MEMORY",
        "operation=%s requested=%lu caller=%s:%d sampled_available=%lu sample_valid=%d kernel_free=%d kernel_largest=%d request=%lu url=%.180s",
        g_failed_operation, (unsigned long)g_failed_size,
        g_failed_file, g_failed_line,
        (unsigned long)available, have_available,
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize(),
        g_oom_request_id, g_oom_url);
}

void psp_oom_init(void)
{
    g_oom_pending = 0;
    g_reclaiming = 0;
    g_recovery_active = 0;
    g_dialog_attempted = 0;
    g_loop_env = NULL;
    g_oom_session = NULL;
    g_oom_url[0] = 0;
    g_oom_request_id = 0;
    g_oom_reserve = malloc(PSP_OOM_RESERVE_BYTES);
    psp_diag_log("OOM_INIT", "reserve_bytes=%u reserve_ok=%d",
        PSP_OOM_RESERVE_BYTES, g_oom_reserve != NULL);
}

void psp_oom_shutdown(void)
{
    if (g_oom_reserve) {
        free(g_oom_reserve);
        g_oom_reserve = NULL;
    }
    g_loop_env = NULL;
}

void psp_oom_set_loop_env(jmp_buf *env)
{
    g_loop_env = env;
}

int psp_oom_pending(void)
{
    return g_oom_pending;
}

void psp_oom_note_request(struct session *ses, const unsigned char *url,
                          unsigned long request_id)
{
    g_oom_session = ses;
    g_oom_request_id = request_id;
    copy_text(g_oom_url, sizeof(g_oom_url), (const char *)url);
}

void psp_oom_raise(const char *operation, size_t size, const char *file, int line)
{
    if (!g_oom_pending) {
        g_oom_pending = 1;
        g_failed_size = size;
        g_failed_line = line;
        copy_text(g_failed_file, sizeof(g_failed_file), file);
        copy_text(g_failed_operation, sizeof(g_failed_operation), operation);
        log_allocation_failure();
    }
    psp_oom_rethrow();
}

void *psp_oom_malloc(size_t size, const char *file, int line)
{
    void *p = malloc(size);
    if (p) return p;
    g_failed_size = size;
    g_failed_line = line;
    copy_text(g_failed_file, sizeof(g_failed_file), file);
    copy_text(g_failed_operation, sizeof(g_failed_operation), "malloc");
    if (!g_reclaiming) {
        reclaim_once();
        p = malloc(size);
        if (p) {
            psp_diag_log("OOM_RECOVERED", "malloc retry succeeded bytes=%lu caller=%s:%d",
                (unsigned long)size, g_failed_file, g_failed_line);
            return p;
        }
    }
    psp_oom_raise("malloc", size, file, line);
    return NULL;
}

void *psp_oom_calloc(size_t size, const char *file, int line)
{
    void *p = calloc(1, size);
    if (p) return p;
    g_failed_size = size;
    g_failed_line = line;
    copy_text(g_failed_file, sizeof(g_failed_file), file);
    copy_text(g_failed_operation, sizeof(g_failed_operation), "calloc");
    if (!g_reclaiming) {
        reclaim_once();
        p = calloc(1, size);
        if (p) {
            psp_diag_log("OOM_RECOVERED", "calloc retry succeeded bytes=%lu caller=%s:%d",
                (unsigned long)size, g_failed_file, g_failed_line);
            return p;
        }
    }
    psp_oom_raise("calloc", size, file, line);
    return NULL;
}

void *psp_oom_realloc(void *ptr, size_t size, const char *file, int line)
{
    void *p = realloc(ptr, size);
    if (p) return p;
    g_failed_size = size;
    g_failed_line = line;
    copy_text(g_failed_file, sizeof(g_failed_file), file);
    copy_text(g_failed_operation, sizeof(g_failed_operation), "realloc");
    if (!g_reclaiming) {
        reclaim_once();
        p = realloc(ptr, size);
        if (p) {
            psp_diag_log("OOM_RECOVERED", "realloc retry succeeded bytes=%lu caller=%s:%d",
                (unsigned long)size, g_failed_file, g_failed_line);
            return p;
        }
    }
    /* realloc failure leaves the original pointer valid; stack unwinding will
     * abandon only the active page/request and its owners release that block. */
    psp_oom_raise("realloc", size, file, line);
    return NULL;
}

static int session_is_live(struct session *candidate)
{
    struct session *ses;
    if (!candidate) return 0;
    foreach (ses, sessions) if (ses == candidate) return 1;
    return 0;
}

static void psp_oom_dialog_ack(void *unused)
{
    (void)unused;
    /* msg_box_button invokes this immediately before cancel_dialog() removes
     * the window and redraws the now-reset underlying document. */
    psp_diag_log("OOM_DIALOG_ACK", "user acknowledged; underlying frame was reset before redraw");
}

void psp_oom_loop_recovered(void)
{
    struct session *ses = g_oom_session;

    if (g_recovery_active) {
        /* A second OOM while constructing the dialog must not recurse forever. */
        psp_diag_log("OOM_RECOVERY", "dialog/recovery ran out of memory again; suppressing repeat dialog");
        g_oom_pending = 0;
        g_recovery_active = 0;
        return;
    }

    g_reclaiming = 0; /* a longjmp may have interrupted an earlier cache sweep */
    g_recovery_active = 1;
    psp_diag_log("OOM_RECOVERY", "event loop regained control; reclaiming caches and aborting failed load");
    reclaim_once();

    if (!session_is_live(ses)) {
        ses = NULL;
        if (!list_empty(sessions)) ses = (struct session *)sessions.next;
    }

    if (session_is_live(ses)) {
        struct location *keep_location = NULL;

        /* Stop all deferred navigation state before touching the frame tree. */
        ses_destroy_defered_jump(ses);
        if (ses->rq) release_object(&ses->rq);
        ses->wtd = NULL;
        if (ses->wtd_target) {
            mem_free(ses->wtd_target);
            ses->wtd_target = NULL;
        }
        ses->wtd_target_base = NULL;
        if (ses->goto_position) {
            mem_free(ses->goto_position);
            ses->goto_position = NULL;
        }

        /*
         * The OOM longjmp may have interrupted html_interpret(), JS setup,
         * or document formatting halfway through building the current frame.
         * Leaving that partial f_data attached is unsafe: when the user
         * acknowledges the error dialog, delete_window() redraws the window
         * underneath it and can walk half-initialized document arrays.
         *
         * Tear down the complete frame tree using the normal session cleanup
         * routine, but keep the location history so Back still returns to the
         * previously visited page.  The current failed location is left blank
         * and can be retried explicitly by the user.
         */
        if (ses->screen && !list_empty(ses->history))
            keep_location = cur_loc(ses);
        if (ses->screen) {
            reinit_f_data_c(ses->screen);
            ses->screen->loc = keep_location;
            if (keep_location) ses->screen->vs = keep_location->vs;
            ses->screen->active = 1;
        }
        psp_diag_log("OOM_RECOVERY", "aborted request and reset partial document session=%d kept_location=%d",
            ses->id, keep_location != NULL);
    } else {
        psp_diag_log("OOM_RECOVERY", "no live browser session available for modal error");
    }

    if (!g_dialog_attempted && session_is_live(ses) && ses->term) {
        g_dialog_attempted = 1;
        msg_box(ses->term, NULL, TEXT(T_ERROR), AL_CENTER | AL_EXTD_TEXT,
            TEXT(T_OUT_OF_MEMORY),
            "\n\nThe current page load was stopped to recover memory. The browser remains open; you can return to the previous page or try a smaller page.",
            NULL, NULL, 1, TEXT(T_OK), psp_oom_dialog_ack, B_ENTER | B_ESC);
        psp_diag_log("OOM_RECOVERY", "on-screen out-of-memory dialog displayed");
    }

    /* Keep the emergency reserve released after OOM.  Reallocating it here
     * would immediately consume the memory just reclaimed for dialog teardown
     * and the next event-loop redraw, causing a second OOM on acknowledgement.
     * It is recreated only on the next process start. */
    psp_diag_log("OOM_RECOVERY", "complete reserve_kept_released=%d", g_oom_reserve == NULL);

    g_oom_pending = 0;
    g_recovery_active = 0;
    g_dialog_attempted = 0;
    g_oom_session = NULL;
    g_oom_url[0] = 0;
    g_oom_request_id = 0;
}

void psp_oom_jump_to_loop(void)
{
    if (g_loop_env) longjmp(*g_loop_env, 1);
    psp_diag_log("OUT_OF_MEMORY", "no active event-loop recovery point; terminating during startup/shutdown");
    pspDebugScreenPrintf("\nOUT OF MEMORY\nUnable to recover before browser event loop.\n");
    sceKernelDelayThread(2000000);
    sceKernelExitGame();
}
#endif /* PSP */
