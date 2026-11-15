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

static void diag_write_line(const char *line, int length)
{
    int written;
    int total = 0;
    int locked = 0;

    if (!line || length <= 0) return;
    if (diag_sema >= 0) {
        if (sceKernelWaitSema(diag_sema, 1, NULL) < 0) return;
        locked = 1;
    }
    if (!diag_ready || diag_fd < 0) goto done;
    while (total < length) {
        written = sceIoWrite(diag_fd, line + total, length - total);
        if (written <= 0) break;
        total += written;
    }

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
