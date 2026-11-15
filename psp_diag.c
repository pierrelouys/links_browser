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


#define DIAG_LOG_BASENAME "links2.log"
#define DIAG_CWD_CAPACITY 512
#define DIAG_PATH_CAPACITY 768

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

static void diag_write_line(const char *line, int length)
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
    write_started_us = psp_diag_time_us();
    while (total < length) {
        written = sceIoWrite(diag_fd, line + total, length - total);
        if (written <= 0) break;
        total += written;
    }
    diag_write_total_us += psp_diag_time_us() - write_started_us;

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

    if (!diag_ready || !format) return;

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
    diag_write_line(line, line_length);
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
        sceIoClose(diag_fd);
        diag_fd = -1;
    }
    if (locked) sceKernelSignalSema(diag_sema, 1);
    /* Keep the semaphore alive until process exit so any late caller that
     * passed the initial ready check can wake and observe diag_ready == 0. */
}
