/* Official PSP Utility dialogs, coordinated with the Links2 GU worker. */
#include <stdio.h>
#include <string.h>
#include <pspkernel.h>
#include <psputility.h>
#include <psputility_sysparam.h>

#include "psp.h"
#include "psp_diag.h"
#include "psp_utility.h"

#define PSP_UTILITY_STATE_NONE       0
#define PSP_UTILITY_STATE_PREPARING  1
#define PSP_UTILITY_STATE_NETCONF    2
#define PSP_UTILITY_STATE_MESSAGE    3

static volatile int utility_state = PSP_UTILITY_STATE_NONE;
static volatile int utility_done;
static volatile int utility_seen_active;
static volatile int utility_shutdown_started;
static volatile int utility_start_pending;
static volatile int utility_api_result;
static volatile int renderer_ready;
static volatile int renderer_paused;
static int utility_saved_input;
static pspUtilityNetconfData netconf_params;
static struct pspUtilityNetconfAdhoc netconf_adhoc;
static pspUtilityMsgDialogParams message_params;

extern void cls_redraw_all_terminals(void);

static void configure_dialog_common(pspUtilityDialogCommon *base, unsigned int size)
{
    int value;

    memset(base, 0, size);
    base->size = size;
    base->language = PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
    base->buttonSwap = PSP_UTILITY_ACCEPT_CROSS;
    value = 0;
    if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &value) >= 0)
        base->language = value;
    value = PSP_UTILITY_ACCEPT_CROSS;
    if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &value) >= 0)
        base->buttonSwap = value;
    base->graphicsThread = 0x11;
    base->accessThread = 0x13;
    base->fontThread = 0x12;
    base->soundThread = 0x10;
}

static int utility_begin(void)
{
    if (!renderer_ready) {
        psp_diag_log("UTILITY", "cannot start system dialog: GU renderer is not ready");
        return -1;
    }
    if (utility_state != PSP_UTILITY_STATE_NONE) {
        psp_diag_log("UTILITY", "cannot start system dialog: another utility dialog is active state=%d",
            utility_state);
        return -1;
    }

    utility_saved_input = (g_PSPEnableInput == truE);
    g_PSPEnableInput = falsE;
    utility_done = 0;
    utility_seen_active = 0;
    utility_shutdown_started = 0;
    utility_start_pending = 0;
    utility_api_result = 0;
    renderer_paused = 0;
    utility_state = PSP_UTILITY_STATE_PREPARING;

    while (!renderer_paused && renderer_ready)
        sceKernelDelayThread(1000);
    if (!renderer_ready) {
        utility_state = PSP_UTILITY_STATE_NONE;
        g_PSPEnableInput = utility_saved_input ? truE : falsE;
        return -1;
    }
    return 0;
}

static void utility_end(int redraw_browser)
{
    /* Stop utility rendering and wait until the GU worker has left its modal
     * update path before allowing the browser framebuffer to be touched. */
    utility_state = PSP_UTILITY_STATE_PREPARING;
    while (!renderer_paused && renderer_ready)
        sceKernelDelayThread(1000);

    if (redraw_browser && renderer_ready)
        cls_redraw_all_terminals();

    utility_state = PSP_UTILITY_STATE_NONE;
    utility_done = 0;
    utility_start_pending = 0;
    renderer_paused = 0;
    g_PSPEnableInput = utility_saved_input ? truE : falsE;
}

static void utility_wait_until_done(void)
{
    while (!utility_done && renderer_ready)
        sceKernelDelayThread(5000);
}

int psp_utility_netconf_show(void)
{
    int result;

    if (utility_begin() < 0) return -1;

    memset(&netconf_params, 0, sizeof(netconf_params));
    memset(&netconf_adhoc, 0, sizeof(netconf_adhoc));
    configure_dialog_common(&netconf_params.base, sizeof(netconf_params));
    netconf_params.action = PSP_NETCONF_ACTION_CONNECTAP;
    netconf_params.adhocparam = &netconf_adhoc;
    netconf_params.hotspot = 0;
    netconf_params.wifisp = 0;

    /* InitStart and Update are both executed by the GU worker, matching the
     * SDK samples' single-threaded utility-dialog lifecycle. */
    utility_state = PSP_UTILITY_STATE_NETCONF;
    utility_start_pending = 1;
    utility_wait_until_done();
    result = utility_api_result < 0 ? utility_api_result : netconf_params.base.result;
    psp_diag_log("NETCONF", "system connection manager finished base_result=%08X",
        (unsigned int)result);
    utility_end(0);
    return result;
}

int psp_utility_message_show(const char *message, int yes_no, int *button_pressed)
{
    int result;

    if (!message) message = "";
    if (utility_begin() < 0) return -1;

    configure_dialog_common(&message_params.base, sizeof(message_params));
    message_params.mode = PSP_UTILITY_MSGDIALOG_MODE_TEXT;
    message_params.options = PSP_UTILITY_MSGDIALOG_OPTION_TEXT;
    if (yes_no)
        message_params.options |= PSP_UTILITY_MSGDIALOG_OPTION_YESNO_BUTTONS;
    snprintf(message_params.message, sizeof(message_params.message), "%s", message);
    message_params.buttonPressed = PSP_UTILITY_MSGDIALOG_RESULT_UNKNOWN1;

    /* Keep the complete utility lifecycle on the render thread. */
    utility_state = PSP_UTILITY_STATE_MESSAGE;
    utility_start_pending = 1;
    utility_wait_until_done();
    result = utility_api_result;
    if (button_pressed && result >= 0)
        *button_pressed = (int)message_params.buttonPressed;
    psp_diag_log("UTILITY_MSG", "system message dialog finished result=%08X button=%d",
        (unsigned int)result, (int)message_params.buttonPressed);
    utility_end(1);
    return result < 0 ? result : 0;
}

void psp_utility_renderer_started(void)
{
    renderer_ready = 1;
    renderer_paused = 0;
}

void psp_utility_renderer_stopped(void)
{
    renderer_ready = 0;
    renderer_paused = 1;
    if (utility_state != PSP_UTILITY_STATE_NONE)
        utility_api_result = -1;
    utility_done = 1;
}

int psp_utility_render_mode(void)
{
    if (utility_state == PSP_UTILITY_STATE_PREPARING || utility_done) return 1;
    if (utility_state == PSP_UTILITY_STATE_NETCONF ||
        utility_state == PSP_UTILITY_STATE_MESSAGE) return 2;
    renderer_paused = 0;
    return 0;
}

void psp_utility_render_paused(void)
{
    renderer_paused = 1;
}

void psp_utility_render_update(void)
{
    int status;

    renderer_paused = 0;
    if (utility_done) return;

    if (utility_start_pending) {
        utility_start_pending = 0;
        if (utility_state == PSP_UTILITY_STATE_NETCONF) {
            status = sceUtilityNetconfInitStart(&netconf_params);
            utility_api_result = status;
            psp_diag_log("NETCONF", "sceUtilityNetconfInitStart result=%08X", (unsigned int)status);
        } else if (utility_state == PSP_UTILITY_STATE_MESSAGE) {
            status = sceUtilityMsgDialogInitStart(&message_params);
            utility_api_result = status;
            psp_diag_log("UTILITY_MSG", "sceUtilityMsgDialogInitStart result=%08X yes_no=%d text_len=%u",
                (unsigned int)status,
                (message_params.options & PSP_UTILITY_MSGDIALOG_OPTION_YESNO_BUTTONS) != 0,
                (unsigned int)strlen(message_params.message));
        } else {
            status = -1;
        }
        if (status < 0) {
            utility_api_result = status;
            psp_diag_log("UTILITY", "system dialog initialization failed result=%08X", (unsigned int)status);
            utility_done = 1;
            return;
        }
    }

    if (utility_state == PSP_UTILITY_STATE_NETCONF) {
        status = sceUtilityNetconfGetStatus();
        if (status > PSP_UTILITY_DIALOG_NONE) utility_seen_active = 1;
        if (status < 0) {
            utility_api_result = status;
            psp_diag_log("NETCONF", "sceUtilityNetconfGetStatus failed result=%08X", (unsigned int)status);
            utility_done = 1;
        } else if (status == PSP_UTILITY_DIALOG_VISIBLE) {
            int update_result = sceUtilityNetconfUpdate(1);
            if (update_result < 0) {
                utility_api_result = update_result;
                psp_diag_log("NETCONF", "sceUtilityNetconfUpdate failed result=%08X", (unsigned int)update_result);
                utility_done = 1;
            }
        } else if (status == PSP_UTILITY_DIALOG_QUIT) {
            if (!utility_shutdown_started) {
                int shutdown_result = sceUtilityNetconfShutdownStart();
                if (shutdown_result < 0) {
                    utility_api_result = shutdown_result;
                    psp_diag_log("NETCONF", "sceUtilityNetconfShutdownStart failed result=%08X", (unsigned int)shutdown_result);
                    utility_done = 1;
                }
                utility_shutdown_started = 1;
            }
        } else if (status == PSP_UTILITY_DIALOG_FINISHED ||
                   (status == PSP_UTILITY_DIALOG_NONE && utility_seen_active)) {
            utility_done = 1;
        }
        return;
    }

    if (utility_state == PSP_UTILITY_STATE_MESSAGE) {
        status = sceUtilityMsgDialogGetStatus();
        if (status > PSP_UTILITY_DIALOG_NONE) utility_seen_active = 1;
        if (status < 0) {
            utility_api_result = status;
            psp_diag_log("UTILITY_MSG", "sceUtilityMsgDialogGetStatus failed result=%08X", (unsigned int)status);
            utility_done = 1;
        } else if (status == PSP_UTILITY_DIALOG_VISIBLE) {
            sceUtilityMsgDialogUpdate(1);
        } else if (status == PSP_UTILITY_DIALOG_QUIT) {
            if (!utility_shutdown_started) {
                sceUtilityMsgDialogShutdownStart();
                utility_shutdown_started = 1;
            }
        } else if (status == PSP_UTILITY_DIALOG_FINISHED ||
                   (status == PSP_UTILITY_DIALOG_NONE && utility_seen_active)) {
            utility_done = 1;
        }
    }
}
