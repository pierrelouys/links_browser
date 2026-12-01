/* Standalone PSP EBOOT entry point. */
#include <pspkernel.h>
#include <pspmoduleinfo.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include "psp.h"
#include "psp_diag.h"
#include "psp_memory.h"
#include "psp_oom.h"
#include "psp_perf.h"
extern void psp_nf_timer_init(void);
#ifdef HAVE_SSL
#include "psp_tls.h"
#endif

PSP_MODULE_INFO("Links2 PSP", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
/* Allocate from the largest free user-memory block at runtime instead of
 * requesting a fixed 18 MiB block at launch. Reserve 1 MiB for allocations
 * outside newlib's heap (network modules and system services). This is the
 * PSPSDK-supported negative-size mode and adapts to PSP-1000 memory layout. */
PSP_HEAP_SIZE_KB(-2048);
PSP_HEAP_THRESHOLD_SIZE_KB(1024);

extern int main_loop(int argc, const char **argv);
extern void psp_network_shutdown(void);
extern void psp_reap_all_background_threads(void);
#ifdef HAVE_SSL
extern int psp_tls_worker_init(void);
extern void psp_tls_worker_shutdown(void);
#endif

/* Build name: the date this file was compiled, as YYYY-MM-DD (from __DATE__,
 * which the compiler formats as "Mmm dd yyyy" with a space-padded day). */
static const char *links2_build_name(void)
{
    static char name[12];
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *d = __DATE__;
    int month = 0, i;

    for (i = 0; i < 12; i++) {
        if (d[0] == months[i * 3] && d[1] == months[i * 3 + 1] && d[2] == months[i * 3 + 2]) {
            month = i + 1;
            break;
        }
    }
    name[0] = d[7]; name[1] = d[8]; name[2] = d[9]; name[3] = d[10];
    name[4] = '-';
    name[5] = (char)('0' + month / 10); name[6] = (char)('0' + month % 10);
    name[7] = '-';
    name[8] = d[4] == ' ' ? '0' : d[4]; name[9] = d[5];
    name[10] = '\0';
    return name;
}

/* Register a dedicated callback thread so the PSP HOME/Exit Game dialog is
 * available while Links is running.  Selecting "Yes" in that dialog invokes
 * the callback below; cancelling the dialog leaves Links running normally. */
static int links2_exit_callback(int arg1, int arg2, void *common)
{
    (void)arg1;
    (void)arg2;
    (void)common;
    psp_diag_log("EXIT", "HOME exit confirmed; calling sceKernelExitGame");
    sceKernelExitGame();
    return 0;
}

static int links2_exit_callback_thread(SceSize args, void *argp)
{
    int callback_id;
    int result;
    (void)args;
    (void)argp;

    callback_id = sceKernelCreateCallback("Links2ExitCallback",
        links2_exit_callback, NULL);
    if (callback_id < 0) {
        psp_diag_log("EXIT", "sceKernelCreateCallback failed result=%08X",
            (unsigned int)callback_id);
        return 0;
    }

    result = sceKernelRegisterExitCallback(callback_id);
    psp_diag_log("EXIT", "sceKernelRegisterExitCallback callback=%d result=%08X",
        callback_id, (unsigned int)result);
    if (result < 0) {
        sceKernelDeleteCallback(callback_id);
        return 0;
    }

    sceKernelSleepThreadCB();
    return 0;
}

static int links2_setup_exit_callback(void)
{
    SceUID thread_id;
    int result;

    thread_id = sceKernelCreateThread("Links2ExitCB",
        links2_exit_callback_thread, 0x11, 0x1000, 0, NULL);
    if (thread_id < 0) {
        psp_diag_log("EXIT", "sceKernelCreateThread failed result=%08X",
            (unsigned int)thread_id);
        return thread_id;
    }

    result = sceKernelStartThread(thread_id, 0, NULL);
    psp_diag_log("EXIT", "exit callback thread=%d start_result=%08X",
        (int)thread_id, (unsigned int)result);
    if (result < 0) {
        sceKernelDeleteThread(thread_id);
        return result;
    }
    return 0;
}

int main(int argc, char *argv[])
{
    static const char *browser_argv[] = {
        "Links2", "-g", "-driver", "pspgu", "-mode", "480x272",
        "https://lite.duckduckgo.com/lite/", 0
    };
    (void)argc;
    (void)argv;

    pspDebugScreenInit();
    psp_diag_init();
    psp_perf_init();
    /* Register HOME before Wi-Fi/TLS initialization so the system exit menu
     * remains available even if startup or a later network operation stalls. */
    psp_diag_log("EXIT", "setting up PSP HOME exit callback");
    links2_setup_exit_callback();
    /* Keep the PSP debug screen available for the startup/network progress
     * messages.  Structured diagnostics still go to links2.log directly. */
    pspDebugScreenPrintf("Links2 PSP\nInitializing TLS...\n");
    psp_diag_log("BOOT", "build=%s entry argc=%d", links2_build_name(), argc);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

#ifdef HAVE_SSL
    {
        int tls_result = psp_tls_init();
        psp_diag_log("TLS_INIT", "psp_tls_init result=%d", tls_result);
        pspDebugScreenPrintf("TLS: %s\n", tls_result == 0 ? "ready" : "unavailable");
        /* Create the handshake worker now, while the user-memory tail below
         * the heap is still unfragmented; it is reused for every handshake. */
        psp_diag_log("TLS_INIT", "psp_tls_worker_init result=%d", psp_tls_worker_init());
    }
#endif
    psp_diag_log("BOOT", "before main_loop free=%d max=%d",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    psp_memory_init();
    psp_memory_status_poll_init();
    psp_nf_timer_init();
    psp_oom_init();
    pspDebugScreenPrintf("Starting browser...\n");
    /* Keep startup status visible, then protect the GU-rendered page from
     * stray legacy printf/fprintf diagnostics during normal browsing. */
    psp_diag_redirect_stdio();
    psp_diag_log("BOOT", "enter main_loop url=%s", browser_argv[6]);
    {
        int loop_result = main_loop(7, browser_argv);
        psp_diag_log("BOOT", "main_loop returned=%d", loop_result);
    }

    /* DNS workers must finish before the PSP network modules are unloaded. */
    psp_memory_shutdown();
    psp_oom_shutdown();
#ifdef HAVE_SSL
    psp_tls_worker_shutdown();
#endif
    psp_diag_log("THREAD", "main waiting for background workers before shutdown");
    psp_reap_all_background_threads();
    psp_diag_log("NET_INIT", "network shutdown begin");
    psp_network_shutdown();
    psp_diag_log("NET_INIT", "network shutdown complete");
    psp_diag_close();
    sceKernelExitGame();
    return 0;
}
