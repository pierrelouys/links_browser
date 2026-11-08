/* PSP platform glue for standalone Links2. */
#include <stdio.h>
#include <string.h>
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include "psp.h"
#include "psp_diag.h"

volatile tBoolean g_PSPEnableRendering = truE;
volatile tBoolean g_PSPEnableInput = truE;

_psp_config_items g_PSPConfig = {
    1,  /* screen_zoom_factor */
    35  /* mouse_speed_factor */
};


int env_termsize(int *x, int *y)
{
    if (x) *x = PSP_SCREEN_WIDTH / 7;
    if (y) *y = PSP_SCREEN_HEIGHT / 8;
    return 0;
}

static int psp_init_progress_screen_active = 1;

void app_init_progress_screen_disable(void)
{
    psp_init_progress_screen_active = 0;
}

void app_init_progress(char *message)
{
    if (!message) return;
    psp_diag_log("INIT", "%s", message);
    /* Keep pre-renderer initialization visible. Stop writing to the debug
     * framebuffer once GU takes over, but continue recording every step. */
    if (psp_init_progress_screen_active)
        pspDebugScreenPrintf("Initializing: %s\n", message);
}

/* Used by legacy Links error paths; keep the PSP recovery gesture. */
void wait_for_triangle(const char *message)
{
    SceCtrlLatch latch;
    int pressed = 0;

    pspDebugScreenPrintf("%s\nPress TRIANGLE to continue.\n",
                         message ? message : "");
    g_PSPEnableRendering = falsE;
    g_PSPEnableInput = falsE;
    for (;;) {
        sceDisplayWaitVblankStart();
        sceCtrlReadLatch(&latch);
        if (latch.uiMake) pressed |= (latch.uiPress & PSP_CTRL_TRIANGLE);
        if (latch.uiBreak && pressed) break;
    }
    g_PSPEnableInput = truE;
    g_PSPEnableRendering = truE;
    psp_reset_graphic_mode();
    sceDisplayWaitVblankStart();
}
