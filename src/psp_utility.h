#ifndef LINKS2_PSP_UTILITY_H
#define LINKS2_PSP_UTILITY_H

#ifdef __cplusplus
extern "C" {
#endif

/* PSP system utility dialogs are updated by the GU render thread.  The
 * calling browser thread waits synchronously, so the normal Links event loop
 * does not run underneath a modal system dialog. */
int psp_utility_netconf_show(void);
int psp_utility_message_show(const char *message, int yes_no, int *button_pressed);

/* Render-thread integration. */
void psp_utility_renderer_started(void);
void psp_utility_renderer_stopped(void);
int psp_utility_render_mode(void); /* 0=normal, 1=pause for init/teardown, 2=update utility UI */
void psp_utility_render_paused(void);
void psp_utility_render_update(void);

#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_UTILITY_H */
