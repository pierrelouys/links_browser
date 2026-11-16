/* Standalone PSP EBOOT entry point. */
#include <pspkernel.h>
#include <pspmoduleinfo.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include "psp.h"
#include "psp_diag.h"
#include "psp_memory.h"
#include "psp_oom.h"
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
extern int psp_network_init(void);
extern void psp_network_shutdown(void);
extern void psp_reap_all_background_threads(void);
#ifdef HAVE_SSL
extern int psp_tls_worker_init(void);
extern void psp_tls_worker_shutdown(void);
#endif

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
    /* Keep the PSP debug screen available for the startup/network progress
     * messages.  Structured diagnostics still go to links2.log directly. */
    pspDebugScreenPrintf("Links2 PSP\nInitializing TLS and network...\n");
    psp_diag_log("BOOT", "build=2026-11-15-network-recovery-r6 entry argc=%d", argc);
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
    psp_diag_log("BOOT", "before network free=%d max=%d",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    {
        int net_result = psp_network_init();
        psp_diag_log("NET_INIT", "psp_network_init result=%d", net_result);
        pspDebugScreenPrintf("Network: %s\n", net_result == 0 ? "connected" : "offline");
    }
    psp_diag_log("BOOT", "before main_loop free=%d max=%d",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    psp_memory_init();
    psp_memory_status_poll_init();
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
