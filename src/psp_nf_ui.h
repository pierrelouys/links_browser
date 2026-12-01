#ifndef LINKS2_PSP_NF_UI_H
#define LINKS2_PSP_NF_UI_H

/*
 * NetFront-style browser chrome for the Links PSP port.
 *
 * The structure (title bar, address bar, 12-icon tool box, status/progress
 * bar, busy icon, SSL lock, dialog/menu skin) follows the Sony Internet
 * Browser (htmlviewer_ui.prx) resource names: GM_TitleBar, GM_AddressBar,
 * GM_ToolBoxBar with File/Prev/Next/Stop/Reload/Home/Fav/Hist/Search/Screen/
 * Set/Help, CONT_Progress, PART_BusyIcon, GM_SSL, GM_Globe.
 *
 * Everything here is compiled only for the graphics (G) PSP build.
 */

#if defined(PSP) && defined(G)

struct session;
struct terminal;
struct event;

/* Pseudo key codes the PSP input code sends to the browser window.  They sit
 * in the F-key range, which the PSP never otherwise produces. */
#define PSP_NF_KEY_BACKSTOP	KBD_F5	/* unused (Circle is Enter)           */
#define PSP_NF_KEY_ADDRESS	KBD_F6	/* Select: edit the address        */
#define PSP_NF_KEY_FORWARD	KBD_F7	/* R tap: forward                     */
#define PSP_NF_KEY_FULLSCREEN	KBD_F8	/* unused (consumed)                  */
#define PSP_NF_KEY_TOOLBOX	KBD_F9	/* Triangle: open/close the tool box */
#define PSP_NF_KEY_BACK		KBD_F4	/* L tap: back                       */

/* Layout of the page area. */
int psp_nf_top_h(void);
int psp_nf_bottom_h(void);

/* Theme and lifetime (called from init_bfu / shutdown_bfu). */
void psp_nf_theme_apply(void);
void psp_nf_init(void);
void psp_nf_shutdown(void);
void psp_nf_timer_init(void);

/* Drawing, called inside draw_to_window() context. */
void psp_nf_draw_top_bar(struct terminal *term, struct session *ses);
void psp_nf_draw_bottom_bar(struct terminal *term, struct session *ses);

/* Behaviour. */
int psp_nf_handle_key(struct session *ses, struct event *ev);
void psp_nf_toolbox_open(struct session *ses);
int psp_nf_page_has_focus(void);

/* Forward history (Links itself only keeps a back list). */
void psp_nf_forward_push(struct session *ses);
void psp_nf_forward_clear(void);
int psp_nf_forwarding(void);

#endif /* PSP && G */

#endif /* LINKS2_PSP_NF_UI_H */
