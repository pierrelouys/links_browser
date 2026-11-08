/* Standalone PSP EBOOT entry point. */
#include <pspkernel.h>
#include <pspmoduleinfo.h>
#include <pspdebug.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include "psp.h"
#include "psp_diag.h"

PSP_MODULE_INFO("Links2 PSP", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_MAIN_THREAD_STACK_SIZE_KB(256);
/* Keep the browser's heap bounded on PSP-1000 (24 MiB user RAM). */
PSP_HEAP_SIZE_KB(18 * 1024);
/* Leave 1 MiB available for network and other external allocations. */
PSP_HEAP_THRESHOLD_SIZE_KB(1024);

extern int main_loop(int argc, const char **argv);
extern int psp_network_init(void);
extern void psp_network_shutdown(void);
extern void psp_reap_all_background_threads(void);

int main(int argc, char *argv[])
{
    static const char *browser_argv[] = {
        "Links2", "-g", "-driver", "pspgu", "-mode", "480x272",
        "http://www.google.com/", 0
    };
    (void)argc;
    (void)argv;

    pspDebugScreenInit();
    psp_diag_init();
    psp_diag_log("BOOT", "build=2026-11-08-r10 entry argc=%d", argc);
    pspDebugScreenPrintf("[Links2 DIAG] build=2026-11-08-r10\n");
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    pspDebugScreenPrintf("Links2 PSP\n\n");
    psp_diag_log("BOOT", "before network free=%d max=%d",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    pspDebugScreenPrintf("[Links2 MEM] before network free=%d max=%d\n",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    {
        int net_result = psp_network_init();
        psp_diag_log("NET_INIT", "psp_network_init result=%d", net_result);
        pspDebugScreenPrintf("[Links2 NET] init result=%d free=%d max=%d\n",
            net_result, sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    }
    psp_diag_log("BOOT", "before main_loop free=%d max=%d",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    pspDebugScreenPrintf("[Links2 MEM] before main_loop free=%d max=%d\n",
        sceKernelTotalFreeMemSize(), sceKernelMaxFreeMemSize());
    psp_diag_log("BOOT", "enter main_loop url=%s", browser_argv[6]);
    pspDebugScreenPrintf("[Links2 INIT] entering main_loop url=%s\n", browser_argv[6]);
    {
        int loop_result = main_loop(7, browser_argv);
        psp_diag_log("BOOT", "main_loop returned=%d", loop_result);
        pspDebugScreenPrintf("[Links2 INIT] main_loop returned=%d\n", loop_result);
    }

    /* DNS workers must finish before the PSP network modules are unloaded. */
    psp_diag_log("THREAD", "main waiting for background workers before shutdown");
    psp_reap_all_background_threads();
    psp_diag_log("NET_INIT", "network shutdown begin");
    psp_network_shutdown();
    psp_diag_log("NET_INIT", "network shutdown complete");
    psp_diag_close();
    sceKernelExitGame();
    return 0;
}
