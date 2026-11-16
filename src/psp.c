/* PSP platform glue for standalone Links2. */
#include <pspdebug.h>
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

/*
 * Legacy Links error paths still call this symbol.  Keep it as a diagnostic
 * hook only: old interactive recovery prompts must never write to the PSP
 * debug screen, disable browser input/rendering, or wait for a button.  The
 * caller's error remains visible in links2.log without disturbing the UI.
 */
void wait_for_triangle(const char *message)
{
    psp_diag_log("LEGACY_ERROR", "suppressed interactive prompt: %s",
                 message ? message : "(no message)");
}
