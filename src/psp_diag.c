/*
 * Persistent PSP diagnostics. The log lives beside EBOOT.PBP (the process
 * launch working directory). Structured diagnostics are written directly
 * here; stdout/stderr stay on the PSP debug screen during startup and are
 * redirected immediately before the GU browser loop to protect rendered pages.
 * One append-mode handle is shared by all threads; a kernel semaphore
 * serializes complete diagnostic records.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pspkernel.h>
#include <pspiofilemgr.h>

#include "psp_diag.h"
#include "psp_perf.h"


#define DIAG_LOG_BASENAME "links2.log"
#define DIAG_CWD_CAPACITY 512
#define DIAG_PATH_CAPACITY 768

int psp_logging = 1;
static int diag_startup_done;
static char diag_path[DIAG_PATH_CAPACITY];
static volatile int diag_ready;
static SceUID diag_fd = -1;
static SceUID diag_sema = -1;

#define DIAG_CONTEXT_DEPTH 8
#define DIAG_CONTEXT_TEXT 112
typedef struct diag_context_frame {
    int valid;
    char kind[20];
    char name[DIAG_CONTEXT_TEXT];
    char detail[DIAG_CONTEXT_TEXT];
    unsigned long started_us;
    unsigned long elapsed_us;
    unsigned long lock_wait_total_at_start_us;
    unsigned long write_total_at_start_us;
    unsigned long lock_wait_us;
    unsigned long write_us;
} diag_context_frame;

static diag_context_frame diag_context_current;
static diag_context_frame diag_context_stack[DIAG_CONTEXT_DEPTH];
static diag_context_frame diag_context_completed[2];
static unsigned int diag_context_depth;
static unsigned int diag_context_overflow_depth;
static volatile unsigned long diag_lock_wait_total_us;
static volatile unsigned long diag_write_total_us;

static void diag_copy_text(char *dest, unsigned int capacity, const char *src)
{
    if (!capacity) return;
    if (!src) src = "?";
    snprintf(dest, capacity, "%s", src);
}

unsigned long psp_diag_time_us(void)
{
    return (unsigned long)sceKernelGetSystemTimeLow();
}

void psp_diag_context_begin(const char *kind, const char *name, const char *detail)
{
    PSP_PERF_CONTEXT_BEGIN(kind);
    if (diag_context_overflow_depth || diag_context_depth >= DIAG_CONTEXT_DEPTH) {
        diag_context_overflow_depth++;
        return;
    }
    diag_context_stack[diag_context_depth++] = diag_context_current;
    diag_context_current.valid = 1;
    diag_copy_text(diag_context_current.kind, sizeof(diag_context_current.kind), kind);
    diag_copy_text(diag_context_current.name, sizeof(diag_context_current.name), name);
    diag_copy_text(diag_context_current.detail, sizeof(diag_context_current.detail), detail);
    diag_context_current.started_us = psp_diag_time_us();
    diag_context_current.elapsed_us = 0;
    diag_context_current.lock_wait_total_at_start_us = diag_lock_wait_total_us;
    diag_context_current.write_total_at_start_us = diag_write_total_us;
    diag_context_current.lock_wait_us = 0;
    diag_context_current.write_us = 0;
}

void psp_diag_context_end(void)
{
    unsigned long ended_us;
    unsigned long elapsed_us;

    PSP_PERF_CONTEXT_END();
    if (diag_context_overflow_depth) {
        diag_context_overflow_depth--;
        return;
    }
    if (diag_context_current.valid) {
        ended_us = psp_diag_time_us();
        elapsed_us = ended_us - diag_context_current.started_us;
        diag_context_completed[1] = diag_context_completed[0];
        diag_context_completed[0] = diag_context_current;
        diag_context_completed[0].elapsed_us = elapsed_us;
        diag_context_completed[0].lock_wait_us = diag_lock_wait_total_us -
            diag_context_current.lock_wait_total_at_start_us;
        diag_context_completed[0].write_us = diag_write_total_us -
            diag_context_current.write_total_at_start_us;
        if (elapsed_us >= 4000UL) {
            psp_diag_log("CALLBACK_SLOW",
                "thread=%d kind=%s function=%s detail=%s duration_us=%lu log_lock_wait_us=%lu log_write_us=%lu",
                (int)sceKernelGetThreadId(), diag_context_current.kind,
                diag_context_current.name, diag_context_current.detail, elapsed_us,
                diag_context_completed[0].lock_wait_us,
                diag_context_completed[0].write_us);
        }
    }

    if (diag_context_depth)
        diag_context_current = diag_context_stack[--diag_context_depth];
    else
        memset(&diag_context_current, 0, sizeof(diag_context_current));
}

void psp_diag_context_get(char *buffer, unsigned int capacity)
{
    const char *active_kind = diag_context_current.valid ? diag_context_current.kind : "none";
    const char *active_name = diag_context_current.valid ? diag_context_current.name : "none";
    const char *last_kind = diag_context_completed[0].valid ? diag_context_completed[0].kind : "none";
    const char *last_name = diag_context_completed[0].valid ? diag_context_completed[0].name : "none";

    if (!buffer || !capacity) return;
    snprintf(buffer, capacity,
        "active=%s:%s last=%s:%s(%luus,log_wait=%luus,log_write=%luus)",
        active_kind, active_name, last_kind, last_name,
        diag_context_completed[0].elapsed_us,
        diag_context_completed[0].lock_wait_us,
        diag_context_completed[0].write_us);
}

/* ---- volume control -------------------------------------------------------
 * A 4-minute browsing session produced ~60,000 lines, mostly per-input-sample,
 * per-poll and per-slow-callback records, and each synchronous sceIoWrite cost
 * ~2.6 ms median (641 ms worst) on host0:.  That logging made the input thread
 * itself the main source of "slow callbacks".  Now:
 *   - high-frequency tags are dropped unless a file named links2.verbose
 *     are enabled by building with DIAG_VERBOSE=1;
 *   - the remaining lines are buffered and written in batches; warnings and
 *     errors flush immediately so a crash loses little. */
#define DIAG_BUF_CAPACITY 8192
#define DIAG_FLUSH_INTERVAL_US 500000UL
/* Build with `make DIAG_VERBOSE=1` (-DLINKS_DIAG_VERBOSE=1) to keep the
 * high-frequency tags below; the default build drops them. */
#ifndef LINKS_DIAG_VERBOSE
#define LINKS_DIAG_VERBOSE 0
#endif
static const int diag_verbose = LINKS_DIAG_VERBOSE;
static char diag_buf[DIAG_BUF_CAPACITY];
static int diag_buf_len;
static unsigned long diag_last_flush_us;

static int diag_tag_is_noisy(const char *tag)
{
    static const char *const noisy[] = {
        "CALLBACK_SLOW", "INPUT_CALLBACK_SLOW", "TLS_IO", "SELECT_POLL",
        "SELECT_GAP", "INPUT_GAP", "INPUT_SAMPLE", "INPUT_NO_CURSOR_MOVE",
        "CURSOR_APPLY_BEGIN", "CURSOR_APPLY_END", "CURSOR_ANALOG_MOVE_SKIPPED",
        "CURSOR_ANALOG_DRAG_DISPATCH", "INPUT_CURSOR_SUPPRESSED", "GU_FRAME_GAP",
        "INPUT_BUTTON", NULL
    };
    int i;
    if (!tag) return 0;
    for (i = 0; noisy[i]; i++)
        if (!strcmp(tag, noisy[i])) return 1;
    return 0;
}

static int diag_tag_forces_flush(const char *tag)
{
    return tag && (!strcmp(tag, "ERR") || !strcmp(tag, "ERROR") ||
        !strcmp(tag, "FATAL") || !strcmp(tag, "BOOT") || !strcmp(tag, "LOG") ||
        !strcmp(tag, "THREAD") || !strcmp(tag, "TLS_WORKER") || !strcmp(tag, "TLS_STACK") ||
        !strcmp(tag, "SESSION") || !strcmp(tag, "MEMORY") ||
        !strcmp(tag, "GFX_INIT") || !strcmp(tag, "GFX_RENDER") || !strcmp(tag, "ME_DRAW"));
}

static void diag_raw_write(const char *data, int length)
{
    int written, total = 0;
    unsigned long started = psp_diag_time_us();
    while (total < length) {
        written = sceIoWrite(diag_fd, data + total, length - total);
        if (written <= 0) break;
        total += written;
    }
    diag_write_total_us += psp_diag_time_us() - started;
}

/* caller holds diag_sema */
static void diag_flush_locked(void)
{
    if (diag_buf_len > 0 && diag_fd >= 0) diag_raw_write(diag_buf, diag_buf_len);
    diag_buf_len = 0;
    diag_last_flush_us = psp_diag_time_us();
}

static void diag_write_line_ex(const char *line, int length, int force_flush);

static void diag_write_line_ex(const char *line, int length, int force_flush)
{
    int written;
    int total = 0;
    int locked = 0;
    unsigned long lock_started_us = psp_diag_time_us();
    unsigned long write_started_us = 0;

    if (!line || length <= 0) return;
    if (diag_sema >= 0) {
        if (sceKernelWaitSema(diag_sema, 1, NULL) < 0) return;
        locked = 1;
        diag_lock_wait_total_us += psp_diag_time_us() - lock_started_us;
    }
    if (!diag_ready || diag_fd < 0) goto done;
    (void)written; (void)total; (void)write_started_us;
    if (length > DIAG_BUF_CAPACITY - diag_buf_len) diag_flush_locked();
    if (length > DIAG_BUF_CAPACITY) {
        diag_raw_write(line, length);
    } else {
        memcpy(diag_buf + diag_buf_len, line, (size_t)length);
        diag_buf_len += length;
    }
    if (force_flush || psp_diag_time_us() - diag_last_flush_us > DIAG_FLUSH_INTERVAL_US)
        diag_flush_locked();

done:
    if (locked) sceKernelSignalSema(diag_sema, 1);
}

int psp_diag_init(void)
{
    /* Resolve the launch directory dynamically; if it is unavailable,
     * disable file logging rather than guessing a device or install path.
     */
    char cwd[DIAG_CWD_CAPACITY];
    size_t cwd_length;
    int path_length;
    SceUID fd;
    char header[512];
    int header_length;
    int saved_errno;

    diag_ready = 0;
    diag_path[0] = 0;
    diag_fd = -1;
    diag_sema = -1;

    errno = 0;
    if (!getcwd(cwd, sizeof(cwd))) {
        saved_errno = errno;
        return saved_errno ? -saved_errno : -1;
    }

    cwd_length = strlen(cwd);
    if (!cwd_length) return -1;

    if (cwd[cwd_length - 1] == '/' || cwd[cwd_length - 1] == '\\')
        path_length = snprintf(diag_path, sizeof(diag_path), "%s%s",
            cwd, DIAG_LOG_BASENAME);
    else
        path_length = snprintf(diag_path, sizeof(diag_path), "%s/%s",
            cwd, DIAG_LOG_BASENAME);

    if (path_length <= 0 || path_length >= (int)sizeof(diag_path)) {
        diag_path[0] = 0;
        return -1;
    }

    /* First start only: honour "logging 0" in .links/links.cfg before any
     * file is created, so a disabled log leaves nothing behind. */
    if (!diag_startup_done) {
        char cfg_path[DIAG_PATH_CAPACITY + 16];
        static char cfg[4096];
        SceUID cfd;
        int n;
        diag_startup_done = 1;
        n = snprintf(cfg_path, sizeof(cfg_path), "%.*s.links/links.cfg",
            (int)(strlen(diag_path) - strlen(DIAG_LOG_BASENAME)), diag_path);
        if (n > 0 && n < (int)sizeof(cfg_path)) {
            cfd = sceIoOpen(cfg_path, PSP_O_RDONLY, 0);
            if (cfd >= 0) {
                int got = sceIoRead(cfd, cfg, sizeof(cfg) - 2);
                sceIoClose(cfd);
                if (got > 0) {
                    char *line;
                    cfg[0 + got] = 0;
                    for (line = cfg; line && *line; ) {
                        if (!strncmp(line, "logging 0", 9) &&
                            (line[9] == 0 || line[9] == '\r' || line[9] == '\n' || line[9] == ' '))
                            psp_logging = 0;
                        line = strchr(line, '\n');
                        if (line) line++;
                    }
                }
            }
        }
        if (!psp_logging) {
            diag_path[0] = 0;
            return 0;
        }
    }

    fd = sceIoOpen(diag_path,
        PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC | PSP_O_APPEND, 0666);
    if (fd < 0) {
        return (int)fd;
    }

    header_length = snprintf(header, sizeof(header),
        "Links2 PSP diagnostic log\r\n"
        "file=%s\r\n"
        "cwd_source=getcwd at process entry\r\n"
        "timebase=sceKernelGetSystemTimeLow (microseconds, wraps)\r\n"
        "stdout_and_stderr=debug screen during startup; redirected before browser loop\r\n"
        "--- session start ---\r\n", diag_path);
    if (header_length > 0 && header_length < (int)sizeof(header)) {
        int total = 0;
        while (total < header_length) {
            int written = sceIoWrite(fd, header + total,
                header_length - total);
            if (written <= 0) break;
            total += written;
        }
        if (total != header_length) {
            sceIoClose(fd);
            diag_path[0] = 0;
            return -1;
        }
    } else {
        sceIoClose(fd);
        diag_path[0] = 0;
        return -1;
    }

    diag_sema = sceKernelCreateSema("links2_diag_log", 0, 1, 1, NULL);
    if (diag_sema < 0) {
        sceIoClose(fd);
        diag_path[0] = 0;
        return (int)diag_sema;
    }

    diag_fd = fd;
    diag_ready = 1;
    psp_diag_log("BOOT", "diagnostic logging initialized");
    return 0;
}

const char *psp_diag_path(void)
{
    return diag_path[0] ? diag_path : "<unavailable>";
}

int psp_diag_redirect_stdio(void)
{
    FILE *out;
    FILE *err;

    if (!diag_ready || !diag_path[0]) return -1;
    fflush(stdout);
    fflush(stderr);
    out = freopen(diag_path, "a", stdout);
    if (!out) {
        psp_diag_log("LOG", "failed to redirect stdout to %s", diag_path);
        return -1;
    }
    err = freopen(diag_path, "a", stderr);
    if (!err) {
        psp_diag_log("LOG", "failed to redirect stderr to %s", diag_path);
        return -1;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    psp_diag_log("LOG", "stdout and stderr redirected; legacy interactive error prompts are file-only");
    return 0;
}

void psp_diag_log(const char *tag, const char *format, ...)
{
    char message[352];
    char line[448];
    va_list ap;
    int message_length;
    int line_length;
    unsigned long tick;

    if (!diag_ready || !psp_logging || !format) return;
    if (!diag_verbose && diag_tag_is_noisy(tag)) return;

    va_start(ap, format);
    message_length = vsnprintf(message, sizeof(message), format, ap);
    va_end(ap);
    if (message_length < 0) return;
    message[sizeof(message) - 1] = 0;

    tick = (unsigned long)sceKernelGetSystemTimeLow();
    line_length = snprintf(line, sizeof(line), "[%10lu us] [%s] %s\r\n",
        tick, tag ? tag : "DIAG", message);
    if (line_length <= 0) return;
    if (line_length >= (int)sizeof(line)) line_length = sizeof(line) - 1;
    PSP_PERF_DIAG_BEGIN();
    diag_write_line_ex(line, line_length, diag_tag_forces_flush(tag));
    PSP_PERF_DIAG_END();
}

void psp_diag_apply_setting(void)
{
    int locked = 0;

    if (psp_logging) {
        if (!diag_ready) psp_diag_init();
        return;
    }
    if (!diag_ready) return;
    psp_diag_log("BOOT", "logging turned off by user setting");
    if (diag_sema >= 0) {
        if (sceKernelWaitSema(diag_sema, 1, NULL) < 0) return;
        locked = 1;
    }
    diag_ready = 0;
    if (diag_fd >= 0) {
        diag_flush_locked();
        sceIoClose(diag_fd);
        diag_fd = -1;
    }
    if (locked) sceKernelSignalSema(diag_sema, 1);
}

void psp_diag_close(void)
{
    int locked = 0;

    if (diag_ready)
        psp_diag_log("BOOT", "diagnostic logging closed");
    if (diag_sema >= 0) {
        if (sceKernelWaitSema(diag_sema, 1, NULL) < 0) return;
        locked = 1;
    }
    diag_ready = 0;
    if (diag_fd >= 0) {
        diag_flush_locked();
        sceIoClose(diag_fd);
        diag_fd = -1;
    }
    if (locked) sceKernelSignalSema(diag_sema, 1);
    /* Keep the semaphore alive until process exit so any late caller that
     * passed the initial ready check can wake and observe diag_ready == 0. */
}
