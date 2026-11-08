/*
 * Diagnostics for the exact outstanding failure:
 * Links reports "No more processes" during page load, while PPSSPP reports
 * sceKernelDeleteThread(...): cannot delete current thread.
 * Log basename: links2-no-more-processes.log.
 * Its full path is resolved from the launch-time working directory using
 * getcwd(); no device name or install-directory path is assumed.
 *
 * One append-mode file handle is opened at startup and reused. This avoids
 * repeatedly allocating PSP I/O UIDs while diagnosing resource exhaustion.
 * Each event is written as one short record; no extra semaphore/thread is used.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <pspdebug.h>

#include "psp_diag.h"

#define DIAG_LOG_BASENAME "links2-no-more-processes.log"
#define DIAG_CWD_CAPACITY 512
#define DIAG_PATH_CAPACITY 768

static char diag_path[DIAG_PATH_CAPACITY];
static int diag_ready;
static SceUID diag_fd = -1;

static void diag_write_line(const char *line, int length)
{
    int written;
    int total = 0;

    if (!diag_ready || diag_fd < 0 || !line || length <= 0) return;
    while (total < length) {
        written = sceIoWrite(diag_fd, line + total, length - total);
        if (written <= 0) break;
        total += written;
    }
    if (total != length) {
        pspDebugScreenPrintf("[Links2 DIAG] short log write: %d/%d\n",
            total, length);
    }
}

int psp_diag_init(void)
{
    /* PSP homebrew launchers normally set cwd to the EBOOT directory.
     * Resolve it dynamically at process entry; never guess a device or
     * installation path. If cwd cannot be determined, fail visibly instead
     * of silently writing somewhere unrelated (such as a device root).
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

    errno = 0;
    if (!getcwd(cwd, sizeof(cwd))) {
        saved_errno = errno;
        pspDebugScreenPrintf(
            "[Links2 DIAG] getcwd failed errno=%d; no log path guessed\n",
            saved_errno);
        return saved_errno ? -saved_errno : -1;
    }

    cwd_length = strlen(cwd);
    if (!cwd_length) {
        pspDebugScreenPrintf(
            "[Links2 DIAG] getcwd returned an empty path; no log path guessed\n");
        return -1;
    }

    if (cwd[cwd_length - 1] == '/' || cwd[cwd_length - 1] == '\\')
        path_length = snprintf(diag_path, sizeof(diag_path), "%s%s",
            cwd, DIAG_LOG_BASENAME);
    else
        path_length = snprintf(diag_path, sizeof(diag_path), "%s/%s",
            cwd, DIAG_LOG_BASENAME);

    if (path_length <= 0 || path_length >= (int)sizeof(diag_path)) {
        diag_path[0] = 0;
        pspDebugScreenPrintf(
            "[Links2 DIAG] launch directory path is too long; no log opened\n");
        return -1;
    }

    fd = sceIoOpen(diag_path,
        PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC | PSP_O_APPEND, 0666);
    if (fd < 0) {
        saved_errno = errno;
        pspDebugScreenPrintf(
            "[Links2 DIAG] cannot open log in launch directory: result=%d errno=%d\n",
            (int)fd, saved_errno);
        return (int)fd;
    }

    header_length = snprintf(header, sizeof(header),
        "Links2 PSP: No more processes / PSP current-thread deletion diagnostics\r\n"
        "file=%s\r\n"
        "cwd_source=getcwd at process entry\r\n"
        "timebase=sceKernelGetSystemTimeLow (microseconds, wraps)\r\n"
        "issue=Links page load reports No more processes; PPSSPP reports cannot delete current thread\r\n"
        "scope=the errno and PSP thread paths responsible for those two symptoms only\r\n"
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
            pspDebugScreenPrintf(
                "[Links2 DIAG] short header write: %d/%d\n",
                total, header_length);
            sceIoClose(fd);
            diag_path[0] = 0;
            return -1;
        }
    } else {
        pspDebugScreenPrintf(
            "[Links2 DIAG] could not format log header\n");
        sceIoClose(fd);
        diag_path[0] = 0;
        return -1;
    }

    diag_fd = fd;
    diag_ready = 1;
    pspDebugScreenPrintf("[Links2 DIAG] log: %s\n", diag_path);
    psp_diag_log("BOOT", "diagnostic logging initialized");
    return 0;
}

const char *psp_diag_path(void)
{
    return diag_path[0] ? diag_path : "<unavailable>";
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
    if (diag_ready)
        psp_diag_log("BOOT", "diagnostic logging closed");
    diag_ready = 0;
    if (diag_fd >= 0) {
        sceIoClose(diag_fd);
        diag_fd = -1;
    }
}
