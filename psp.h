#ifndef LINKS2_PSP_H
#define LINKS2_PSP_H

#include <psptypes.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspdebug.h>

#ifndef tBoolean
#define tBoolean int
#define truE 1
#define falsE 0
#define KEY_BACKSPACE 8
#endif

#define PSP_SCREEN_WIDTH 480
#define PSP_SCREEN_HEIGHT 272
#define PSP_LINE_SIZE 512
#define HOMEPAGE_URL "https://lite.duckduckgo.com/lite/"
#define PSP_16BPP 0

#define PSPVIRT_PIXEL_FORMAT_NUMBER 5650
#define PSPVIRT_PIXEL_FORMAT PSP_DISPLAY_PIXEL_FORMAT_565
#define PSPVIRT_GU_PIXEL_FORMAT GU_PSM_5650
#define PSPVIRT_GU_TEXTURE_FORMAT GU_COLOR_5650
#define PSPVIRT_PIXELSIZE 2
typedef u16 virt_pixel_type;

#if (PSP_16BPP == 1)
#define PSPSCR_PIXEL_FORMAT PSP_DISPLAY_PIXEL_FORMAT_4444
#define PSPSCR_GU_PIXEL_FORMAT GU_PSM_4444
#define PSPSCR_GU_TEXTURE_FORMAT GU_COLOR_4444
#define PSPSCR_PIXELSIZE 2
typedef u16 scr_pixel_type;
#else
#define PSPSCR_PIXEL_FORMAT PSP_DISPLAY_PIXEL_FORMAT_8888
#define PSPSCR_GU_PIXEL_FORMAT GU_PSM_8888
#define PSPSCR_GU_TEXTURE_FORMAT GU_COLOR_5650
#define PSPSCR_PIXELSIZE 4
typedef u32 scr_pixel_type;
#endif

extern volatile tBoolean g_PSPEnableRendering;
extern volatile tBoolean g_PSPEnableInput;

typedef struct _psp_config_items_tag {
    tBoolean screen_zoom_factor;
    int mouse_speed_factor;
} _psp_config_items;
extern _psp_config_items g_PSPConfig;


#ifdef __cplusplus
extern "C" {
#endif
int env_termsize(int *x, int *y);
void app_init_progress(char *message);
void app_init_progress_screen_disable(void);
/* Legacy compatibility hook: logs the prompt without changing the UI. */
void wait_for_triangle(const char *message);
void psp_reset_graphic_mode(void);
#ifdef __cplusplus
}
#endif

#endif /* LINKS2_PSP_H */
