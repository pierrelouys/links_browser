/* PSP GU
 * Linux framebuffer code
 * (c) 2002 Petr 'Brain' Kulhavy
 * This file is a part of the Links program, released under GPL.
 */

#include "cfg.h"

#ifdef GRDRV_PSPGU

#ifdef TEXT
#undef TEXT
#endif

#include <stdio.h>
#include <stdint.h>
#include <pspsdk.h>
#include <pspkernel.h>
#include <pspdisplay.h>
#include "psp.h"
#include "psp_diag.h"
#include "psp_perf.h"
#include "psp_utility.h"
#include "psp_me_draw.h"
#include <stdarg.h>


/* D-pad hold-to-repeat: the action fires on press, and again every
 * PSP_DPAD_REPEAT_US after PSP_DPAD_DELAY_US while the direction stays held. */
#define PSP_DPAD_DELAY_US  350000UL
#define PSP_DPAD_REPEAT_US  45000UL
/* Square + analog page scrolling. */
#define PSP_SCROLL_DEADZONE 24
#define PSP_L_PAN_DEADZONE 40	/* L + stick: deflection needed to count as panning */
#define PSP_SCROLL_MIN_INTERVAL_US 33000UL
#define PSP_SCROLL_MAX_PX_PER_SEC 1400.0f

#define IS_BUTTON_PRESSED(i,b) (((i) & 0xFFFF) == (b)) /* i = read button mask b = expected match */

#include <Screen.h>
CScreen *gScreen = NULL;

extern "C" void psp_init()
{
    if (gScreen) {
        delete gScreen;
        gScreen = NULL;
    }
    gScreen = new CScreen(false, 480, 272, 512, PSPSCR_PIXEL_FORMAT);
}

extern "C" {
#include "links.h"
};
#include <pspctrl.h>
#include <pspgu.h>
#include <pspgum.h>
#include <signal.h>
#include "newarrow.inc"

#define DANZEFF_SCEGU
#include <danzeff.h>

#include <psp.h>
#include <valloc.h>

extern "C" int psp_network_init(void);

static volatile int sf_danzeffOn = 0;
static volatile int s_BbRowOffset = 0, s_BbColOffset = 0;
static volatile int s_bbDirty = falsE;
static volatile int s_Zoom = falsE;

extern "C" int psp_nf_page_has_focus(void);
#define PSP_HPAGE_PX 240
#define PSP_KEY_HSCROLL_L 0x7001
#define PSP_KEY_HSCROLL_R 0x7002
/* Toggled from the NetFront-style Screen menu. */
extern "C" void psp_toggle_zoom(void);
static volatile int g_render_thread_running = 0;
static SceUID g_render_thread_id = -1;

int pspgu_console;

struct itrm *pspgu_kbd;

struct graphics_device *pspgu_old_vd;

typedef struct gu_param_
{
	int virt_width, virt_height, virt_sl_pixelpitch, virt_sl_bytepitch;
	int display_width, display_height, display_sl_pixelpitch, display_sl_bytepitch;
	int virt_pixel_mode, display_pixel_mode;
	int virt_pixel_size, display_pixel_size;
	int guinitialized;

	int framesize, virtframesize;

	unsigned char *virtbuffer;
	unsigned char *texbuffer;	/* what the GE samples: VRAM copy of virtbuffer when the ME draws into RAM */

} gu_param;

gu_param gu_data;

int border_left, border_right, border_top, border_bottom;
int pspgu_colors;

void pspgu_draw_bitmap(struct graphics_device *dev,struct bitmap* hndl, int x, int y);
static void pspgu_draw_bitmap_direct(struct graphics_device *dev,struct bitmap* hndl, int x, int y);

static unsigned char *pspgu_driver_param;
extern struct graphics_driver pspgu_driver;
volatile int pspgu_active=1;

static volatile int in_gr_operation;

/* ---- framebuffer lock ------------------------------------------------------
 * The render thread samples the virtual framebuffer as a GPU texture, one
 * quadrant at a time, while the browser (main) thread scrolls and draws into
 * that same memory.  Without mutual exclusion a frame can capture the top
 * half from before a scroll step and the bottom half from after it (the
 * "screen split in half" glitch), or catch a half-restored software mouse
 * cursor.  Every drawing operation (START_GR..END_GR) and every mouse
 * redraw takes this lock, and the render thread holds it while it submits
 * the four quadrant draws.  It is recursive because hide_mouse()/show_mouse()
 * run inside drawing operations. */
static SceUID s_gfxSema = -1;
static volatile SceUID s_gfxOwner = 0;
static int s_gfxDepth = 0;

static void gfx_lock(void)
{
	SceUID me = sceKernelGetThreadId();
	if (s_gfxSema < 0) return;
	if (s_gfxOwner == me) { s_gfxDepth++; return; }
	PSP_PERF_LOCK_WAIT_BEGIN((int)me);
	sceKernelWaitSema(s_gfxSema, 1, NULL);
	PSP_PERF_LOCK_WAIT_END((int)me);
	s_gfxOwner = me;
	s_gfxDepth = 1;
}

static void gfx_unlock(void)
{
	if (s_gfxSema < 0) return;
	if (s_gfxOwner != sceKernelGetThreadId() || s_gfxDepth <= 0) return;
	if (--s_gfxDepth == 0) {
		s_gfxOwner = 0;
		sceKernelSignalSema(s_gfxSema, 1);
	}
}

/* mouse */
static int mouse_x, mouse_y;		/* mouse pointer coordinates */
static int mouse_black, mouse_white;
static int background_x, background_y; /* Where was the mouse background taken from */
static unsigned char *mouse_buffer, *background_buffer, *new_background_buffer;
static struct graphics_device *mouse_graphics_device;
static int global_mouse_hidden;

/* external functions */
extern "C" {
void psp_init();
};
#define TEST_MOUSE(xl,xh,yl,yh) if (RECTANGLES_INTERSECT(\
					(xl),(xh),\
					background_x,background_x+arrow_width,\
					(yl),(yh),\
					background_y,background_y+arrow_height)\
					&& !global_mouse_hidden){\
					mouse_hidden=1;\
					gfx_lock();\
					hide_mouse();\
				}else mouse_hidden=0;

#define END_MOUSE if (mouse_hidden) { show_mouse(); gfx_unlock(); }

#define START_GR PSP_PERF_M_ENTER(PERF_M_DRAW); in_gr_operation=1;
#define END_GR	\
		END_MOUSE\
		in_gr_operation=0;\
		PSP_PERF_M_LEAVE();


#define NUMBER_OF_DEVICES	1



#define TEST_INACTIVITY if (!pspgu_active||dev!=current_virtual_device) return;

#define TEST_INACTIVITY_0 if (!pspgu_active||dev!=current_virtual_device) return 0;

#define RECTANGLES_INTERSECT(xl0, xh0, xl1, xh1, yl0, yh0, yl1, yh1) (\
				   (xl0)<(xh1)\
				&& (xl1)<(xh0)\
				&& (yl0)<(yh1)\
				&& (yl1)<(yh0))

/* This assures that x, y, xs, ys, data will be sane according to clipping
 * rectangle. If nothing lies within this rectangle, the current function
 * returns. The data pointer is automatically advanced by this macro to reflect
 * the right position to start with inside the bitmap. */
#define	CLIP_PREFACE \
	int mouse_hidden;\
	int xs=hndl->x,ys=hndl->y;\
        char *data=(char*)hndl->data;\
\
 	TEST_INACTIVITY\
        if (x>=dev->clip.x2||x+xs<=dev->clip.x1) return;\
        if (y>=dev->clip.y2||y+ys<=dev->clip.y1) return;\
        if (x+xs>dev->clip.x2) xs=dev->clip.x2-x;\
        if (y+ys>dev->clip.y2) ys=dev->clip.y2-y;\
        if (dev->clip.x1-x>0){\
                xs-=(dev->clip.x1-x);\
                data+=gu_data.virt_pixel_size*(dev->clip.x1-x);\
                x=dev->clip.x1;\
        }\
        if (dev->clip.y1-y>0){\
                ys-=(dev->clip.y1-y);\
                data+=hndl->skip*(dev->clip.y1-y);\
                y=dev->clip.y1;\
        }\
        /* xs, ys: how much pixels to paint\
         * data: where to start painting from\
         */\
	START_GR\
	TEST_MOUSE (x,x+xs,y,y+ys)


/* fill_area: 5,5,10,10 fills in 25 pixels! */

/* This assures that left, right, top, bottom will be sane according to the
 * clipping rectangle set up by svga_driver->set_clip_area. If empty region
 * results, return from current function occurs. */
#define FILL_CLIP_PREFACE \
	int mouse_hidden;\
	TEST_INACTIVITY\
	if (left>=right||top>=bottom) return;\
	if (left>=dev->clip.x2||right<=dev->clip.x1||top>=dev->clip.y2||bottom<=dev->clip.y1) return;\
	if (left<dev->clip.x1) left=dev->clip.x1;\
	if (right>dev->clip.x2) right=dev->clip.x2;\
	if (top<dev->clip.y1) top=dev->clip.y1;\
	if (bottom>dev->clip.y2) bottom=dev->clip.y2;\
	START_GR\
	TEST_MOUSE(left,right,top,bottom)


#define HLINE_CLIP_PREFACE \
	int mouse_hidden;\
	TEST_INACTIVITY\
	if (y<dev->clip.y1||y>=dev->clip.y2||right<=dev->clip.x1||left>=dev->clip.x2) return;\
	if (left<dev->clip.x1) left=dev->clip.x1;\
	if (right>dev->clip.x2) right=dev->clip.x2;\
	if (left>=right) return;\
	START_GR\
	TEST_MOUSE (left,right,y,y+1)

#define VLINE_CLIP_PREFACE \
	int mouse_hidden;\
	TEST_INACTIVITY\
	if (x<dev->clip.x1||x>=dev->clip.x2||top>=dev->clip.y2||bottom<=dev->clip.y1) return;\
	if (top<dev->clip.y1) top=dev->clip.y1;\
	if (bottom>dev->clip.y2) bottom=dev->clip.y2;\
	if (top>=bottom) return;\
	START_GR\
	TEST_MOUSE(x,x+1,top,bottom)

#define HSCROLL_CLIP_PREFACE \
	int mouse_hidden;\
	TEST_INACTIVITY_0\
	if (!sc) return 0;\
	if (sc>(dev->clip.x2-dev->clip.x1)||-sc>(dev->clip.x2-dev->clip.x1))\
		return 1;\
	START_GR\
	TEST_MOUSE (dev->clip.x1,dev->clip.x2,dev->clip.y1,dev->clip.y2)

#define VSCROLL_CLIP_PREFACE \
	int mouse_hidden;\
	TEST_INACTIVITY_0\
	if (!sc) return 0;\
	if (sc>dev->clip.y2-dev->clip.y1||-sc>dev->clip.y2-dev->clip.y1) return 1;\
	START_GR\
	TEST_MOUSE (dev->clip.x1, dev->clip.x2, dev->clip.y1, dev->clip.y2)\

/* n is in bytes. dest must begin on pixel boundary. If n is not a whole number of pixels, rounding is
 * performed downwards.
 */
static inline void pixel_set(unsigned char *dest, int n,void * pattern)
{
#ifdef PSP_16BPP
	#ifdef t2c
		short v=*(t2c *)pattern;
		int a;
		
		for (a=0;a<(n>>1);a++) ((t2c *)dest)[a]=v;
	#else
		unsigned char a,b;
		int i;
		
		a=*(char*)pattern;
		b=((char*)pattern)[1];
		for (i=0;i<=n-2;i+=2){
			dest[i]=a;
			dest[i+1]=b;
		}
	#endif
#else /* 32bpp */
	unsigned char a,b,c,d;
	int i;

	a=*(char*)pattern;
	b=((char*)pattern)[1];
	c=((char*)pattern)[2];
	d=((char*)pattern)[3];
	for (i=0;i<=n-4;i+=4){
		dest[i]=a;
		dest[i+1]=b;
		dest[i+2]=c;
		dest[i+3]=d;
	}
#endif	
}

static void redraw_mouse(void);

static void pspgu_mouse_move(int dx, int dy, int fl)
{
	struct event ev;
	int before_x = mouse_x, before_y = mouse_y;
	int unclamped_x = mouse_x + dx, unclamped_y = mouse_y + dy;
	/* Idle stick samples (100/s) used to redraw the cursor and mark the screen
	 * dirty, so the render thread rebuilt full frames forever while idle. */
	if (dx == 0 && dy == 0 && (fl & BM_ACT) == B_MOVE)
		return;
	int has_device = current_virtual_device != NULL;
	int has_handler = has_device && current_virtual_device->mouse_handler != NULL;
	static unsigned long last_cursor_trace_us = 0;
	char callback_context[144];
	unsigned long started_us = psp_diag_time_us();
	unsigned long handler_us = 0, redraw_us = 0;
	int trace_cursor = (dx || dy) &&
		(!last_cursor_trace_us || started_us - last_cursor_trace_us >= 50000UL);
	if (trace_cursor) last_cursor_trace_us = started_us;

	mouse_x += dx;
	mouse_y += dy;
	ev.ev = EV_MOUSE;
	if (mouse_x >= gu_data.virt_width) mouse_x = gu_data.virt_width - 1;
	if (mouse_y >= gu_data.virt_height) mouse_y = gu_data.virt_height - 1;
	if (mouse_x < 0) mouse_x = 0;
	if (mouse_y < 0) mouse_y = 0;
	ev.x = mouse_x;
	ev.y = mouse_y;
	ev.b = B_MOVE;

	if (trace_cursor) {
		psp_diag_context_get(callback_context, sizeof(callback_context));
		psp_diag_log("CURSOR_APPLY_BEGIN",
			"thread=%d delta=(%d,%d) before=(%d,%d) unclamped=(%d,%d) after=(%d,%d) bounds=(%d,%d) flags=0x%04x device=%d handler=%d %s",
			(int)sceKernelGetThreadId(), dx, dy, before_x, before_y,
			unclamped_x, unclamped_y, mouse_x, mouse_y,
			gu_data.virt_width, gu_data.virt_height, (unsigned int)fl,
			has_device, has_handler, callback_context);
	}
	if (!has_device) {
		if (trace_cursor)
			psp_diag_log("CURSOR_HANDLER_SKIP", "reason=no_current_virtual_device coords=(%d,%d)", mouse_x, mouse_y);
		return;
	}
	/* Draw the pointer before entering browser event code. On complex pages
	 * passive EV_MOUSE/B_MOVE hit-testing can be expensive, so it remains
	 * suppressed on analog samples. A held-button B_DRAG is different: the
	 * browser needs every drag sample to update document and dialog scrollbars
	 * (including the bookmarks/list editor scrollbar). Never suppress it. */
	{
		unsigned long redraw_started_us = psp_diag_time_us();
		redraw_mouse();
		redraw_us = psp_diag_time_us() - redraw_started_us;
	}
	if ((fl & BM_ACT) == B_MOVE) {
		if (trace_cursor) {
			psp_diag_context_get(callback_context, sizeof(callback_context));
			psp_diag_log("CURSOR_ANALOG_MOVE_SKIPPED",
				"reason=passive_move coords=(%d,%d) redraw_us=%lu device=%d handler=%d %s",
				mouse_x, mouse_y, redraw_us, has_device, has_handler, callback_context);
		}
		if (trace_cursor) {
			psp_diag_context_get(callback_context, sizeof(callback_context));
			psp_diag_log("CURSOR_APPLY_END",
				"thread=%d after=(%d,%d) moved=%d handler_us=0 redraw_us=%lu total_us=%lu dirty=%d pspgu_active=%d background=(%d,%d) mouse_hidden=%d %s",
				(int)sceKernelGetThreadId(), mouse_x, mouse_y,
				(before_x != mouse_x || before_y != mouse_y), redraw_us,
				psp_diag_time_us() - started_us, (int)s_bbDirty,
				pspgu_active, background_x, background_y, global_mouse_hidden, callback_context);
		}
		return;
	}
	if ((fl & BM_ACT) == B_DRAG && trace_cursor) {
		psp_diag_context_get(callback_context, sizeof(callback_context));
		psp_diag_log("CURSOR_ANALOG_DRAG_DISPATCH",
			"coords=(%d,%d) buttons=0x%04x redraw_us=%lu device=%d handler=%d %s",
			mouse_x, mouse_y, (unsigned int)(fl & BM_BUTT), redraw_us,
			has_device, has_handler, callback_context);
	}
	if (current_virtual_device->mouse_handler) {
		unsigned long handler_started_us = psp_diag_time_us();
		psp_diag_context_begin("MOUSE_HANDLER", "current_virtual_device->mouse_handler",
			"PSP mouse button event dispatch");
		current_virtual_device->mouse_handler(current_virtual_device, ev.x, ev.y, fl/*ev.b*/);
		psp_diag_context_end();
		handler_us = psp_diag_time_us() - handler_started_us;
		/* Drag handlers can repaint the document, so refresh the pointer after
		 * dispatch as well as before it. */
		{
			unsigned long redraw_started_us = psp_diag_time_us();
			redraw_mouse();
			redraw_us += psp_diag_time_us() - redraw_started_us;
		}
	} else if (trace_cursor) {
		psp_diag_log("CURSOR_HANDLER_SKIP", "reason=no_mouse_handler coords=(%d,%d) device=%p",
			mouse_x, mouse_y, current_virtual_device);
	}
	if (trace_cursor) {
		psp_diag_context_get(callback_context, sizeof(callback_context));
		psp_diag_log("CURSOR_APPLY_END",
			"thread=%d after=(%d,%d) moved=%d handler_us=%lu redraw_us=%lu total_us=%lu dirty=%d pspgu_active=%d background=(%d,%d) mouse_hidden=%d %s",
			(int)sceKernelGetThreadId(), mouse_x, mouse_y,
			(before_x != mouse_x || before_y != mouse_y), handler_us, redraw_us,
			psp_diag_time_us() - started_us, (int)s_bbDirty,
				pspgu_active, background_x, background_y, global_mouse_hidden, callback_context);
	}
}

#define mouse_getscansegment(buf,x,y,w) me_draw_fence(),memcpy(buf,gu_data.virtbuffer+y*gu_data.virt_sl_bytepitch+x*gu_data.virt_pixel_size,w)
#define mouse_drawscansegment(ptr,x,y,w) (me_draw_fence(),memcpy(gu_data.virtbuffer+y*gu_data.virt_sl_bytepitch+x*gu_data.virt_pixel_size,ptr,w))

/* Flushes the background_buffer onscreen where it was originally taken from. */
static void place_mouse_background(void)
{
	struct bitmap bmp;

	bmp.x=arrow_width;
	bmp.y=arrow_height;
	bmp.skip=arrow_width*gu_data.virt_pixel_size;
	bmp.data=background_buffer;

	{
		struct graphics_device * current_virtual_device_backup;

		current_virtual_device_backup=current_virtual_device;
		current_virtual_device=mouse_graphics_device;
		pspgu_draw_bitmap_direct(mouse_graphics_device, &bmp, background_x,
			background_y);
		current_virtual_device=current_virtual_device_backup;
	}

}

/* Only when the old and new mouse don't interfere. Using it on interfering mouses would
 * cause a flicker.
 */
static void hide_mouse(void)
{

	global_mouse_hidden=1;
	place_mouse_background();
}

/* Gets background from the screen (clipping provided only right and bottom) to the
 * passed buffer.
 */
static void get_mouse_background(unsigned char *buffer_ptr)
{
	int width,height,skip,x,y;

	skip=arrow_width*gu_data.virt_pixel_size;

	x=mouse_x;
	y=mouse_y;

	width=gu_data.virt_pixel_size*(arrow_width+x>gu_data.virt_width?gu_data.virt_width-x:arrow_width);
	height=arrow_height+y>gu_data.virt_height?gu_data.virt_height-y:arrow_height;

	for (;height;height--){
		mouse_getscansegment(buffer_ptr,x,y,width);
		buffer_ptr+=skip;
		y++;
	}
}

/* Overlays the arrow's image over the mouse_buffer
 * Doesn't draw anything into the screen
 */
static void render_mouse_arrow(void)
{
	int x,y, reg0, reg1;
	unsigned char *mouse_ptr=mouse_buffer;
	unsigned int *arrow_ptr=arrow;

	for (y=arrow_height;y;y--){
		reg0=*arrow_ptr;
		reg1=arrow_ptr[1];
		arrow_ptr+=2;
		for (x=arrow_width;x;)
		{
			int mask=1<<(--x);

			if (reg0&mask)
				memcpy (mouse_ptr, &mouse_black, gu_data.virt_pixel_size);
			else if (reg1&mask)
				memcpy (mouse_ptr, &mouse_white, gu_data.virt_pixel_size);
			mouse_ptr+=gu_data.virt_pixel_size;
		}
	}
	s_bbDirty = truE;
}

static void place_mouse(void)
{
	struct bitmap bmp;

	bmp.x=arrow_width;
	bmp.y=arrow_height;
	bmp.skip=arrow_width*gu_data.virt_pixel_size;
	bmp.data=mouse_buffer;
	{
		struct graphics_device * current_graphics_device_backup;
		current_graphics_device_backup=current_virtual_device;
		current_virtual_device=mouse_graphics_device;
		pspgu_draw_bitmap_direct(mouse_graphics_device, &bmp, mouse_x, mouse_y);
		current_virtual_device=current_graphics_device_backup;
	}
	global_mouse_hidden=0;
}

/* Only when the old and the new mouse positions do not interfere. Using this routine
 * on interfering positions would cause a flicker.
 */
static void show_mouse(void)
{

	get_mouse_background(background_buffer);
	background_x=mouse_x;
	background_y=mouse_y;
	memcpy(mouse_buffer,background_buffer,gu_data.virt_pixel_size*arrow_area);
	render_mouse_arrow();
	place_mouse();
}

/* Doesn't draw anything into the screen
 */
static void put_and_clip_background_buffer_over_mouse_buffer(void)
{
	unsigned char *bbufptr=background_buffer, *mbufptr=mouse_buffer;
	int left=background_x-mouse_x;
	int top=background_y-mouse_y;
	int right,bottom;
	int bmpixelsizeL=gu_data.virt_pixel_size;
	int number_of_bytes;
	int byte_skip;

	right=left+arrow_width;
	bottom=top+arrow_height;

	if (left<0){
		bbufptr-=left*bmpixelsizeL;
		left=0;
	}
	if (right>arrow_width) right=arrow_width;
	if (top<0){
		bbufptr-=top*bmpixelsizeL*arrow_width;
		top=0;
	}
	if (bottom>arrow_height) bottom=arrow_height;
	mbufptr+=bmpixelsizeL*(left+arrow_width*top);
	byte_skip=arrow_width*bmpixelsizeL;
	number_of_bytes=bmpixelsizeL*(right-left);
	for (;top<bottom;top++){
		memcpy(mbufptr,bbufptr,number_of_bytes);
		mbufptr+=byte_skip;
		bbufptr+=byte_skip;
	}
}

/* This draws both the contents of background_buffer and mouse_buffer in a scan
 * way (left-right, top-bottom), so the flicker is reduced.
 */
static inline void place_mouse_composite(void)
{
	int mouse_left=mouse_x;
	int mouse_top=mouse_y;
	int background_left=background_x;
	int background_top=background_y;
	int mouse_right=mouse_left+arrow_width;
	int mouse_bottom=mouse_top+arrow_height;
	int background_right=background_left+arrow_width;
	int background_bottom=background_top+arrow_height;
	int skip=arrow_width*gu_data.virt_pixel_size;
	int background_length,mouse_length;
	unsigned char *mouse_ptr=mouse_buffer,*background_ptr=background_buffer;
	int yend;

	if (mouse_bottom>gu_data.virt_height) mouse_bottom=gu_data.virt_height;
	if (background_bottom>gu_data.virt_height) background_bottom=gu_data.virt_height;

	/* Let's do the top part */
	if (background_top<mouse_top){
		/* Draw the background */
		background_length=background_right>gu_data.virt_width?gu_data.virt_width-background_left
			:arrow_width;
		for (;background_top<mouse_top;background_top++){
			mouse_drawscansegment(background_ptr,background_left
				,background_top,background_length*gu_data.virt_pixel_size);
			background_ptr+=skip;
		}

	}else if (background_top>mouse_top){
		/* Draw the mouse */
		mouse_length=mouse_right>gu_data.virt_width
			?gu_data.virt_width-mouse_left:arrow_width;
		for (;mouse_top<background_top;mouse_top++){
			mouse_drawscansegment(mouse_ptr,mouse_left,mouse_top,mouse_length*gu_data.virt_pixel_size);
			mouse_ptr+=skip;
		}
	}

	/* Let's do the middle part */
	yend=mouse_bottom<background_bottom?mouse_bottom:background_bottom;
	if (background_left<mouse_left){
		/* Draw background, mouse */
		mouse_length=mouse_right>gu_data.virt_width?gu_data.virt_width-mouse_left:arrow_width;
		for (;mouse_top<yend;mouse_top++){
			mouse_drawscansegment(background_ptr,background_left,mouse_top
				,(mouse_left-background_left)*gu_data.virt_pixel_size);
			mouse_drawscansegment(mouse_ptr,mouse_left,mouse_top,mouse_length*gu_data.virt_pixel_size);
			mouse_ptr+=skip;
			background_ptr+=skip;
		}

	}else{
		int l1, l2, l3;

		/* Draw mouse, background */
		mouse_length=mouse_right>gu_data.virt_width?gu_data.virt_width-mouse_left:arrow_width;
		background_length=background_right-mouse_right;
		if (background_length+mouse_right>gu_data.virt_width)
			background_length=gu_data.virt_width-mouse_right;
		l1=mouse_length*gu_data.virt_pixel_size;
		l2=(mouse_right-background_left)*gu_data.virt_pixel_size;
		l3=background_length*gu_data.virt_pixel_size;
		for (;mouse_top<yend;mouse_top++){
			mouse_drawscansegment(mouse_ptr,mouse_left,mouse_top,l1);
			if (background_length>0)
				mouse_drawscansegment(
					background_ptr +l2,
				       	mouse_right,mouse_top ,l3);
			mouse_ptr+=skip;
			background_ptr+=skip;
		}
	}

	if (background_bottom<mouse_bottom){
		/* Count over bottoms! tops will be invalid! */
		/* Draw mouse */
		mouse_length=mouse_right>gu_data.virt_width?gu_data.virt_width-mouse_left
			:arrow_width;
		for (;background_bottom<mouse_bottom;background_bottom++){
			mouse_drawscansegment(mouse_ptr,mouse_left,background_bottom
				,mouse_length*gu_data.virt_pixel_size);
			mouse_ptr+=skip;
		}
	}else{
		/* Draw background */
		background_length=background_right>gu_data.virt_width?gu_data.virt_width-background_left
			:arrow_width;
		for (;mouse_bottom<background_bottom;mouse_bottom++){
			mouse_drawscansegment(background_ptr,background_left,mouse_bottom
				,background_length*gu_data.virt_pixel_size);
			background_ptr+=skip;
		}
	}
}

/* This moves the mouse a sophisticated way when the old and new position of the
 * cursor overlap.
 */
static inline void redraw_mouse_sophisticated(void)
{
	int new_background_x, new_background_y;

	get_mouse_background(mouse_buffer);
	put_and_clip_background_buffer_over_mouse_buffer();
	memcpy(new_background_buffer,mouse_buffer,gu_data.virt_pixel_size*arrow_area);
	new_background_x=mouse_x;
	new_background_y=mouse_y;
	render_mouse_arrow();
	place_mouse_composite();
	memcpy(background_buffer,new_background_buffer,gu_data.virt_pixel_size*arrow_area);
	background_x=new_background_x;
	background_y=new_background_y;
}

static void redraw_mouse_locked(void){

	if (!pspgu_active) return; /* We are not drawing */
	if (mouse_x!=background_x||mouse_y!=background_y){
		if (RECTANGLES_INTERSECT(
			background_x, background_x+arrow_width,
			mouse_x, mouse_x+arrow_width,
			background_y, background_y+arrow_height,
			mouse_y, mouse_y+arrow_height)){
			redraw_mouse_sophisticated();
		}else{
			/* Do a normal hide/show */
			get_mouse_background(mouse_buffer);
			memcpy(new_background_buffer,
				mouse_buffer,arrow_area*gu_data.virt_pixel_size);
			render_mouse_arrow();
			hide_mouse();
			place_mouse();
			memcpy(background_buffer,new_background_buffer
				,arrow_area*gu_data.virt_pixel_size);
			background_x=mouse_x;
			background_y=mouse_y;
		}
	}
}

static void redraw_mouse(void)
{
	PSP_PERF_M_ENTER(PERF_M_DRAW);
	gfx_lock();
	redraw_mouse_locked();
	gfx_unlock();
	PSP_PERF_M_LEAVE();
}

void pspSetMouse(int x, int y)
{
	int old_x = mouse_x, old_y = mouse_y;
	unsigned long started_us = psp_diag_time_us();
	mouse_x = x;
	mouse_y = y;

	redraw_mouse();

	s_bbDirty = truE;
	psp_diag_log("CURSOR_SET", "thread=%d caller=pspSetMouse before=(%d,%d) after=(%d,%d) elapsed_us=%lu",
		(int)sceKernelGetThreadId(), old_x, old_y, mouse_x, mouse_y,
		psp_diag_time_us() - started_us);
}

void pspInputThread(void *)
{
	static int oldButtonMask = 0;
	static unsigned long previous_sample_us = 0;
	static unsigned long last_active_report_us = 0;
	static unsigned long last_no_move_report_us = 0;
	static unsigned long last_suppressed_report_us = 0;
	static unsigned long last_viewport_report_us = 0;
	static unsigned long no_move_since_us = 0;
	static int previous_lx = -1, previous_ly = -1;
	static int previous_analog_active = 0;
	static int previous_input_enabled = -1;
	static int input_trace_started = 0;
	static unsigned int sample_count = 0;
	static unsigned int consecutive_no_move = 0;
	static int dpad_key = 0;
	static unsigned long dpad_next_us = 0;
	static float scroll_acc_x = 0.0f, scroll_acc_y = 0.0f;
	static int square_scrolled = 0;
	static int cross_route = 0;	/* 0 none, 1 left click, 2 right click, 3 Enter */
	static int l_used = 0;		/* L was used as a pan modifier */
	int modal;
	static unsigned long last_scroll_us = 0;
	int square_scroll_mode;
	int deltax = 0, deltay = 0;
	int analog_active = 0;
	int input_enabled = (g_PSPEnableInput == truE);
	int cursor_before_x = mouse_x, cursor_before_y = mouse_y;
	unsigned long sample_now_us = psp_diag_time_us();
	unsigned long sample_gap_us = previous_sample_us ? sample_now_us - previous_sample_us : 0;
	char callback_context[144];
	static int danzeff_x = PSP_SCREEN_WIDTH/2-(64*3/2), danzeff_y = PSP_SCREEN_HEIGHT/2-(64*3/2);
	SceCtrlData pad;
	SceCtrlLatch latch;
	unsigned short	fl	= 0;
	int pad_read_result = -1, latch_read_result = -1;

	PSP_PERF_M_ENTER(PERF_M_INPUT);
	sample_count++;
	if (!input_trace_started) {
		psp_diag_log("INPUT_START", "function=pspInputThread timer_rearm_ms=10 yield_us=1000 analog_center=128 speed_factor=%d thread=%d",
			g_PSPConfig.mouse_speed_factor, (int)sceKernelGetThreadId());
		input_trace_started = 1;
	}
	if (previous_input_enabled != input_enabled) {
		psp_diag_log("INPUT_STATE", "enabled=%d previous=%d thread=%d sample=%u",
			input_enabled, previous_input_enabled, (int)sceKernelGetThreadId(), sample_count);
		previous_input_enabled = input_enabled;
	}
	if (sample_gap_us > 20000UL) {
		psp_diag_context_get(callback_context, sizeof(callback_context));
		psp_diag_log("INPUT_GAP", "sample=%u gap_us=%lu thread=%d input_enabled=%d render_enabled=%d %s",
			sample_count, sample_gap_us, (int)sceKernelGetThreadId(),
			input_enabled, (int)g_PSPEnableRendering, callback_context);
	}
	previous_sample_us = sample_now_us;

	if ( g_PSPEnableInput == truE )
	{

		if (g_PSPEnableRendering == falsE)
		{
			g_PSPEnableRendering = truE;
			cls_redraw_all_terminals();
		}

		pad_read_result = sceCtrlPeekBufferPositive(&pad, 1);
		latch_read_result = sceCtrlReadLatch(&latch);
		analog_active = (pad.Lx != 128 || pad.Ly != 128);
		if (latch.uiMake || latch.uiBreak) {
			psp_diag_log("INPUT_BUTTON", "sample=%u make=0x%08x break=0x%08x press=0x%08x oldMask=0x%08x",
				sample_count, (unsigned int)latch.uiMake,
				(unsigned int)latch.uiBreak, (unsigned int)latch.uiPress,
				(unsigned int)oldButtonMask);
		}
		if (pad_read_result < 0 || latch_read_result < 0)
			psp_diag_log("INPUT_READ_ERROR", "sample=%u read_buffer=%d read_latch=%d",
				sample_count, pad_read_result, latch_read_result);
		if (analog_active && !previous_analog_active)
			psp_diag_log("INPUT_AXIS_START", "sample=%u axes=(%u,%u) buttons=0x%08x",
				sample_count, (unsigned int)pad.Lx, (unsigned int)pad.Ly,
				(unsigned int)pad.Buttons);
		else if (!analog_active && previous_analog_active)
			psp_diag_log("INPUT_AXIS_RELEASE", "sample=%u axes=(%u,%u) cursor=(%d,%d)",
				sample_count, (unsigned int)pad.Lx, (unsigned int)pad.Ly,
				mouse_x, mouse_y);
		previous_analog_active = analog_active;
		if (!analog_active) {
			consecutive_no_move = 0;
			no_move_since_us = 0;
		}

		if (sf_danzeffOn)
		{
			if (analog_active &&
			    (!last_suppressed_report_us || sample_now_us - last_suppressed_report_us >= 50000UL)) {
				psp_diag_context_get(callback_context, sizeof(callback_context));
				psp_diag_log("INPUT_CURSOR_SUPPRESSED",
					"thread=%d sample=%u mode=danzeff reason=onscreen_keyboard_mode axes=(%u,%u) raw_offset=(%d,%d) cursor=(%d,%d) %s",
					(int)sceKernelGetThreadId(), sample_count,
					(unsigned int)pad.Lx, (unsigned int)pad.Ly,
					(int)pad.Lx - 128, (int)pad.Ly - 128, mouse_x, mouse_y,
					callback_context);
				last_suppressed_report_us = sample_now_us;
			}

			if (latch.uiMake)
			{
				// Button Pressed
				oldButtonMask = latch.uiPress;
			}
			else if (latch.uiBreak) /** Button Released */
			{
				if (oldButtonMask & PSP_CTRL_START)
				{
					/* Enter input */
					sf_danzeffOn = 0;
					danzeff_free();
					s_bbDirty = truE;
				}
				oldButtonMask = 0;
			}

			if (pad.Buttons & PSP_CTRL_LEFT)
			{
				danzeff_x-=5;
				danzeff_moveTo(danzeff_x, danzeff_y);
			}
			else if (pad.Buttons & PSP_CTRL_RIGHT)
			{
				danzeff_x+=5;
				danzeff_moveTo(danzeff_x, danzeff_y);
			}
			else
			{
				int key = 0;
				key = danzeff_readInput(pad);
				if (key)
				{
					switch (key)
					{
						case '\n':
							key = KBD_ENTER;
							break;
						case 8:
							key = KBD_BS;
							break;
					}
					current_virtual_device->keyboard_handler(current_virtual_device, key, 0);
				}
			}
			if (sf_danzeffOn && danzeff_dirty())
			{
				s_bbDirty = truE;
			}
		}
		else
		{
			if  (pad.Lx < 128)
			{
				deltax = -(128 - pad.Lx)/g_PSPConfig.mouse_speed_factor;//30;
			}
			else
			{
				deltax = (pad.Lx - 128)/g_PSPConfig.mouse_speed_factor;
			}

			if  (pad.Ly < 128)
			{
				deltay = - (128 - pad.Ly)/g_PSPConfig.mouse_speed_factor;
			}
			else
			{
				deltay = (pad.Ly - 128)/g_PSPConfig.mouse_speed_factor;
			}

			if (analog_active &&
			    (sample_now_us - last_active_report_us >= 50000UL)) {
				psp_diag_context_get(callback_context, sizeof(callback_context));
				psp_diag_log("INPUT_SAMPLE",
					"thread=%d sample=%u axes=(%u,%u) axes_changed_since_report=%d raw_offset=(%d,%d) scaled_delta=(%d,%d) speed=%d buttons=0x%08x trigger=%d cursor=(%d,%d) %s",
					(int)sceKernelGetThreadId(), sample_count,
					(unsigned int)pad.Lx, (unsigned int)pad.Ly,
					(pad.Lx != previous_lx || pad.Ly != previous_ly),
					(int)pad.Lx - 128, (int)pad.Ly - 128, deltax, deltay,
					g_PSPConfig.mouse_speed_factor, (unsigned int)pad.Buttons,
					!!(pad.Buttons & PSP_CTRL_LTRIGGER), mouse_x, mouse_y,
					callback_context);
				last_active_report_us = sample_now_us;
				previous_lx = pad.Lx;
				previous_ly = pad.Ly;
			}
			modal = !psp_nf_page_has_focus();
			square_scroll_mode = (pad.Buttons & PSP_CTRL_SQUARE) && !(pad.Buttons & PSP_CTRL_SELECT);
			if (square_scroll_mode)
			{
				/* Square held: the analog stick scrolls the page in all four
				 * directions, wherever the cursor is.  Speed grows with the
				 * square of the deflection for fine control near the center. */
				float dt = sample_gap_us ? (float)sample_gap_us : 10000.0f;
				int ax = (int)pad.Lx - 128, ay = (int)pad.Ly - 128;
				float sx = 0.0f, sy = 0.0f, norm;
				int mag;
				if (dt > 50000.0f) dt = 50000.0f;
				mag = (ax < 0 ? -ax : ax) - PSP_SCROLL_DEADZONE;
				if (mag > 0) {
					norm = (float)mag / (float)(127 - PSP_SCROLL_DEADZONE);
					if (norm > 1.0f) norm = 1.0f;
					sx = PSP_SCROLL_MAX_PX_PER_SEC * (0.15f * norm + 0.85f * norm * norm);
					if (ax < 0) sx = -sx;
				}
				mag = (ay < 0 ? -ay : ay) - PSP_SCROLL_DEADZONE;
				if (mag > 0) {
					norm = (float)mag / (float)(127 - PSP_SCROLL_DEADZONE);
					if (norm > 1.0f) norm = 1.0f;
					sy = PSP_SCROLL_MAX_PX_PER_SEC * (0.15f * norm + 0.85f * norm * norm);
					if (ay < 0) sy = -sy;
				}
				if (sx == 0.0f) scroll_acc_x = 0.0f;
				if (sy == 0.0f) scroll_acc_y = 0.0f;
				scroll_acc_x += sx * dt / 1000000.0f;
				scroll_acc_y += sy * dt / 1000000.0f;
				{
					int ix = (int)scroll_acc_x, iy = (int)scroll_acc_y;
					/* Each step copies the whole viewport in uncached memory, so
					 * apply accumulated motion at most ~30 times per second;
					 * doing it every 10 ms tick starved the main loop. */
					if ((ix || iy) && sample_now_us - last_scroll_us >= PSP_SCROLL_MIN_INTERVAL_US) {
						last_scroll_us = sample_now_us;
						scroll_acc_x -= (float)ix;
						scroll_acc_y -= (float)iy;
						square_scrolled = 1;
						psp_scroll_page(ix, iy);
					}
				}
			}
			else if (pad.Buttons & PSP_CTRL_LTRIGGER)
			{
				int old_row_offset = s_BbRowOffset;
				int old_col_offset = s_BbColOffset;
				int pan_ax = (int)pad.Lx - 128, pan_ay = (int)pad.Ly - 128;
				/* The stick never rests at exactly 128, so only a deflection past the
				 * dead zone counts as panning; drift must neither pan the view nor
				 * cancel the L-tap back action. */
				if ((pan_ax < 0 ? -pan_ax : pan_ax) <= PSP_L_PAN_DEADZONE) deltax = 0;
				if ((pan_ay < 0 ? -pan_ay : pan_ay) <= PSP_L_PAN_DEADZONE) deltay = 0;
				if ((pan_ax < 0 ? -pan_ax : pan_ax) > PSP_L_PAN_DEADZONE ||
				    (pan_ay < 0 ? -pan_ay : pan_ay) > PSP_L_PAN_DEADZONE) l_used = 1;
				s_BbRowOffset += deltay;
				s_BbColOffset += deltax;

				if (s_BbRowOffset < 0) s_BbRowOffset = 0;
				if (s_BbColOffset < 0) s_BbColOffset = 0;
				if (s_BbColOffset > (gu_data.virt_width - gu_data.display_width))  
					s_BbColOffset = gu_data.virt_width - gu_data.display_width;
				if (s_BbRowOffset > (gu_data.virt_height - gu_data.display_height)) 
					s_BbRowOffset = gu_data.virt_height - gu_data.display_height;

				if (analog_active &&
				    (!last_suppressed_report_us || sample_now_us - last_suppressed_report_us >= 50000UL)) {
					psp_diag_context_get(callback_context, sizeof(callback_context));
					psp_diag_log("INPUT_CURSOR_SUPPRESSED",
						"thread=%d sample=%u mode=viewport_pan reason=L_trigger_routes_stick_to_viewport axes=(%u,%u) delta=(%d,%d) viewport_before=(%d,%d) viewport_after=(%d,%d) cursor=(%d,%d) %s",
						(int)sceKernelGetThreadId(), sample_count,
						(unsigned int)pad.Lx, (unsigned int)pad.Ly,
						deltax, deltay, old_col_offset, old_row_offset,
						s_BbColOffset, s_BbRowOffset, mouse_x, mouse_y,
						callback_context);
					last_suppressed_report_us = sample_now_us;
				}
				s_bbDirty = truE;
				if (analog_active &&
				    (old_row_offset != s_BbRowOffset || old_col_offset != s_BbColOffset) &&
				    (!last_viewport_report_us || sample_now_us - last_viewport_report_us >= 50000UL)) {
					psp_diag_log("INPUT_VIEWPORT_PAN", "sample=%u delta=(%d,%d) offset_before=(%d,%d) offset_after=(%d,%d) cursor=(%d,%d)",
						sample_count, deltax, deltay, old_col_offset, old_row_offset,
						s_BbColOffset, s_BbRowOffset, mouse_x, mouse_y);
					last_viewport_report_us = sample_now_us;
				}
			}
			else
			{
				int before_move_x = mouse_x, before_move_y = mouse_y;
				fl	= B_MOVE;
				if ((pad.Buttons & PSP_CTRL_CROSS) && cross_route == 1)
				{
					fl = B_DRAG | B_LEFT;
				}
				else if ((pad.Buttons & PSP_CTRL_CROSS) && cross_route == 2)
				{
					fl = B_DRAG | B_RIGHT;
				}
				/* Calls the cursor/device handler. Compare controller intent with the
				 * actual cursor coordinate change after the complete dispatch. */
				pspgu_mouse_move(deltax, deltay, fl);
				if (analog_active && mouse_x == before_move_x && mouse_y == before_move_y) {
					consecutive_no_move++;
					if (!no_move_since_us) no_move_since_us = sample_now_us;
					if (!last_no_move_report_us || sample_now_us - last_no_move_report_us >= 50000UL) {
						const char *reason = (deltax == 0 && deltay == 0) ? "scaled_delta_zero" :
							((before_move_x == 0 && deltax < 0) ||
							 (before_move_y == 0 && deltay < 0) ||
							 (before_move_x >= gu_data.virt_width - 1 && deltax > 0) ||
							 (before_move_y >= gu_data.virt_height - 1 && deltay > 0)) ? "cursor_at_boundary" :
							(!current_virtual_device || !current_virtual_device->mouse_handler) ? "missing_device_or_handler" :
							"cursor_coordinate_unchanged_check_dispatch";
						psp_diag_context_get(callback_context, sizeof(callback_context));
						psp_diag_log("INPUT_NO_CURSOR_MOVE",
							"thread=%d sample=%u axes=%u,%u raw=%d,%d d=%d,%d xy=%d,%d>%d,%d reason=%s n=%u no_move_us=%lu dev=%d handler=%d %s",
							(int)sceKernelGetThreadId(), sample_count,
							(unsigned int)pad.Lx, (unsigned int)pad.Ly,
							(int)pad.Lx - 128, (int)pad.Ly - 128, deltax, deltay,
							before_move_x, before_move_y, mouse_x, mouse_y, reason, consecutive_no_move,
							sample_now_us - no_move_since_us,
							current_virtual_device != NULL,
							current_virtual_device && current_virtual_device->mouse_handler != NULL,
							callback_context);
						last_no_move_report_us = sample_now_us;
					}
				} else if (analog_active) {
					consecutive_no_move = 0;
					no_move_since_us = 0;
				}
			}


			{
				/* D-pad: act on press and keep repeating while held, so scrolling
				 * does not require mashing the button. */
				int m = (int)(pad.Buttons & 0xFFFF);
				int rt = m & PSP_CTRL_RTRIGGER;
				int sq = m & PSP_CTRL_SQUARE;
				int dir = m & ~(PSP_CTRL_RTRIGGER | PSP_CTRL_SQUARE | PSP_CTRL_LTRIGGER);
				int key = 0;
				if (modal) {
					/* menus, tool bar and dialogs: plain cursor keys */
					if (dir == PSP_CTRL_UP) key = KBD_UP;
					else if (dir == PSP_CTRL_DOWN) key = KBD_DOWN;
					else if (dir == PSP_CTRL_LEFT) key = KBD_LEFT;
					else if (dir == PSP_CTRL_RIGHT) key = KBD_RIGHT;
				} else if (sq) {
					/* Square + D-pad: scroll by pages (NetFront) */
					if (dir == PSP_CTRL_UP) key = KBD_PAGE_UP;
					else if (dir == PSP_CTRL_DOWN) key = KBD_PAGE_DOWN;
					else if (dir == PSP_CTRL_LEFT) key = PSP_KEY_HSCROLL_L;
					else if (dir == PSP_CTRL_RIGHT) key = PSP_KEY_HSCROLL_R;
					if (key) square_scrolled = 1;
				} else {
					if (dir == PSP_CTRL_UP) key = rt ? KBD_PAGE_UP : KBD_UP;
					else if (dir == PSP_CTRL_DOWN) key = rt ? KBD_PAGE_DOWN : KBD_DOWN;
					else if (dir == PSP_CTRL_LEFT) key = rt ? KBD_LEFT : '[';
					else if (dir == PSP_CTRL_RIGHT) key = rt ? KBD_RIGHT : ']';
				}
#define PSP_DPAD_SEND(k) do { \
					if ((k) == PSP_KEY_HSCROLL_L) psp_scroll_page(-PSP_HPAGE_PX, 0); \
					else if ((k) == PSP_KEY_HSCROLL_R) psp_scroll_page(PSP_HPAGE_PX, 0); \
					else if (current_virtual_device) current_virtual_device->keyboard_handler(current_virtual_device, (k), 0); \
				} while (0)
				if (!key) {
					dpad_key = 0;
				} else if (key != dpad_key) {
					dpad_key = key;
					dpad_next_us = sample_now_us + PSP_DPAD_DELAY_US;
					PSP_DPAD_SEND(key);
				} else if ((long)(sample_now_us - dpad_next_us) >= 0) {
					dpad_next_us = sample_now_us + PSP_DPAD_REPEAT_US;
					PSP_DPAD_SEND(key);
				}
#undef PSP_DPAD_SEND
			}

			if (latch.uiMake)
			{
				// Button Pressed
				oldButtonMask = latch.uiPress;
				cross_route = 0;
				if (oldButtonMask & PSP_CTRL_CROSS)
				{
					if (modal)
					{
						/* Cross = Enter in menus, the tool bar and dialogs */
						cross_route = 3;
						if (current_virtual_device) current_virtual_device->keyboard_handler(current_virtual_device, KBD_ENTER, 0);
					}
					else if (oldButtonMask & PSP_CTRL_LTRIGGER)
					{
						/* L + Cross is the zoom toggle, not a click */
					}
					else if (oldButtonMask & PSP_CTRL_RTRIGGER)
					{
						/* R + Cross: right mouse button (link menu) */
						cross_route = 2;
						fl = B_DOWN | B_RIGHT;
						if (current_virtual_device) current_virtual_device->mouse_handler(current_virtual_device, mouse_x, mouse_y, fl);
					}
					else
					{
						cross_route = 1;
						fl = B_DOWN | B_LEFT;
						if (current_virtual_device) current_virtual_device->mouse_handler(current_virtual_device, mouse_x, mouse_y, fl);
					}
				}
			}
			else if (latch.uiBreak) /** Button Released */
			{
				if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_SELECT | PSP_CTRL_SQUARE))
				{
					cleanup_cookies();
					init_cookies();
				}
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_SELECT))
				{
					/* Select: address entry */
					if (!modal && current_virtual_device)
						current_virtual_device->keyboard_handler(current_virtual_device, KBD_F6, fl);
				}
				/* D-pad directions are handled on press with hold-to-repeat (see above). */
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_CROSS))
				{
					if (cross_route == 1)
					{
						fl = B_UP | B_LEFT;
						if (current_virtual_device) current_virtual_device->mouse_handler(current_virtual_device, mouse_x, mouse_y, fl);
					}
					cross_route = 0;
				}
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_RTRIGGER | PSP_CTRL_CROSS))
				{
					if (cross_route == 2)
					{
						fl = B_UP | B_RIGHT;
						if (current_virtual_device) current_virtual_device->mouse_handler(current_virtual_device, mouse_x, mouse_y, fl);
					}
					cross_route = 0;
				}
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_TRIANGLE))
				{
					/* Triangle: display menu (tool bar); Options inside lists */
					if (current_virtual_device) current_virtual_device->keyboard_handler(current_virtual_device, KBD_F9, fl);
				}
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_CIRCLE))
				{
					/* Circle never confirms: it cancels / stops loading / goes back in menus */
					if (current_virtual_device) current_virtual_device->keyboard_handler(current_virtual_device, KBD_ESC, fl);
				}
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_LTRIGGER))
				{
					/* L tap: back (not after panning the zoomed view) */
					if (!l_used && !modal && current_virtual_device) current_virtual_device->keyboard_handler(current_virtual_device, KBD_F4, fl);
				}
				else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_RTRIGGER))
				{
					/* R tap: forward */
					if (!modal && current_virtual_device) current_virtual_device->keyboard_handler(current_virtual_device, KBD_F7, fl);
				}
					else if (IS_BUTTON_PRESSED(oldButtonMask, PSP_CTRL_START))
					{
						if (!danzeff_isinitialized())
						{
							danzeff_load();
						}
						//current_virtual_device->keyboard_handler(current_virtual_device, 'g', fl);
						if (danzeff_isinitialized())
						{
							danzeff_moveTo(danzeff_x, danzeff_y);
							//danzeff_render();
							sf_danzeffOn = 1;
							s_bbDirty = truE;
						}
						else
						{
							//wait_for_triangle("Error loading danzeff OSK");
						}
					}

					if (s_Zoom == falsE)
					{
						if (oldButtonMask & PSP_CTRL_LTRIGGER)
						{
							if (oldButtonMask & PSP_CTRL_CROSS)
							{
								s_Zoom = truE;
							}
							s_bbDirty = truE;
						}
					}
					else
					{
						if (oldButtonMask & PSP_CTRL_LTRIGGER)
						{
							if (oldButtonMask & PSP_CTRL_CROSS)
							{
								s_Zoom = falsE;
							}
							s_bbDirty = truE;
						}
					}
				oldButtonMask = 0;
			}
			if (!(pad.Buttons & PSP_CTRL_LTRIGGER)) l_used = 0;
			if (!(pad.Buttons & PSP_CTRL_SQUARE)) {
				square_scrolled = 0;
				scroll_acc_x = scroll_acc_y = 0.0f;
			}
		}
	}
	{
		unsigned long callback_elapsed_us = psp_diag_time_us() - sample_now_us;
		if (callback_elapsed_us >= 4000UL) {
			psp_diag_context_get(callback_context, sizeof(callback_context));
			psp_diag_log("INPUT_CALLBACK_SLOW", "sample=%u duration_us=%lu enabled=%d axes_active=%d cursor_before=(%d,%d) cursor_after=(%d,%d) %s",
				sample_count, callback_elapsed_us, input_enabled, analog_active,
				cursor_before_x, cursor_before_y, mouse_x, mouse_y, callback_context);
		}
	}
	PSP_PERF_M_ENTER(PERF_M_SLEEP);
	sceKernelDelayThread(1000); /* yield for 1 ms */
	PSP_PERF_M_LEAVE();

	// Restart Input Timer
	install_timer(10, pspInputThread, NULL);
	PSP_PERF_M_LEAVE();
}

typedef struct {
	float s, t;
	unsigned int c;
	float x, y, z;
} VERT;


int psp_resolution_set(int x, int y)
{
	gu_data.virt_width  = x;
	gu_data.virt_height = y;

	gu_data.virt_sl_pixelpitch  = gu_data.virt_width;
	gu_data.virt_sl_bytepitch   = gu_data.virt_sl_pixelpitch * gu_data.virt_pixel_size;

	current_virtual_device->size.x2 = gu_data.virt_width;
	current_virtual_device->size.y2 = gu_data.virt_height;

	current_virtual_device->resize_handler(current_virtual_device);
	return 0;
}

int psp_resolution_get(int *x, int *y)
{
	*x = gu_data.virt_width;
	*y = gu_data.virt_height;
	return 0;
}
	
#if LINKS_PERF
static unsigned long s_perfFrameGeUs;	/* GE wait of the frame being built (render thread only) */
#endif

/* gScreen->EndList() (sceGuFinish + sceGuSync): the GE's execution of the list as seen by the CPU. */
static void render_end_list(void)
{
#if LINKS_PERF
	unsigned long t0 = psp_diag_time_us();
	PSP_PERF_R_ENTER(PERF_R_GE);
	gScreen->EndList();
	PSP_PERF_R_LEAVE();
	s_perfFrameGeUs += psp_diag_time_us() - t0;
#else
	gScreen->EndList();
#endif
}

int render_thread(SceSize args, void *argp)
{
	static unsigned long previous_frame_end_us = 0;
	static unsigned int rendered_frames = 0;
	psp_diag_log("GU_THREAD", "render start uid=%d", (int)sceKernelGetThreadId());
	PSP_PERF_REGISTER_RENDER();
	(void)args;
	(void)argp;
	unsigned int tex_color = 0xFFFFFFFF;
	float z = 10.0;


	while (g_render_thread_running)
	{
		int utility_mode = psp_utility_render_mode();
		if (utility_mode == 1) {
			/* The main/event thread is entering or leaving a firmware modal UI. */
			psp_utility_render_paused();
			sceKernelDelayThread(1000);
			continue;
		}
		if (utility_mode == 2) {
			/* The SDK samples draw a frame before each utility update.  Keep a
			 * neutral background while Sony's modal interface owns the display. */
			gScreen->StartList();
			sceGuClearColor(0xff202020);
			sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
			gScreen->EndList();
			psp_utility_render_update();
			sceDisplayWaitVblankStart();
			gScreen->SwapBuffers();
			sceKernelDelayThread(1000);
			continue;
		}
		if (g_PSPEnableRendering && s_bbDirty)
		{
			unsigned long frame_started_us = psp_diag_time_us();
			unsigned long frame_gap_us = previous_frame_end_us ? frame_started_us - previous_frame_end_us : 0;
			int frame_mouse_x = mouse_x, frame_mouse_y = mouse_y;
#if LINKS_PERF
			unsigned long frame_lock_us = 0, frame_hold_us = 0;
			s_perfFrameGeUs = 0;
#endif
			rendered_frames++;
			PSP_PERF_R_ENTER(PERF_R_BUILD);
			/* Clear the flag BEFORE sampling the buffer: a change made while this
			 * frame is built sets it again and gets its own frame.  Clearing it
			 * after the swap (old code) lost such updates and left stale areas
			 * on screen until something else made the buffer dirty. */
			s_bbDirty = falsE;
			gfx_lock();
			{ static int first_frames = 0; if (first_frames < 3) psp_diag_log("GFX_RENDER", "frame %d: fence before texture submit", ++first_frames); }
			me_draw_fence();
#if LINKS_PERF
			frame_lock_us = psp_diag_time_us();
#endif
			if (frame_gap_us >= 50000UL)
				psp_diag_log("GU_FRAME_GAP", "thread=%d frame=%u gap_us=%lu dirty=%d mouse=(%d,%d) virt=%dx%d",
					(int)sceKernelGetThreadId(), rendered_frames, frame_gap_us, (int)s_bbDirty,
					frame_mouse_x, frame_mouse_y, gu_data.virt_width, gu_data.virt_height);
			/* Controller input is handled by the input thread.  The old code
			 * sampled it again here and assigned viewport values that were
			 * never used by the renderer.  Avoid the redundant read. */
			{
				VERT* v;
				gScreen->StartList();
				/* One list for all four quads.  Vertex memory is taken after StartList():
				 * StartList rewinds the list pointer, so memory taken before it sits in
				 * the stale tail of the previous list and can be overwritten. */
				v = (VERT*)sceGuGetMemory(sizeof(VERT) * 2 * 1);
				sceGuEnable( GU_TEXTURE_2D );
				sceGuTexMode(gu_data.virt_pixel_mode, 0,0,0);

				/* The ME/CPU draw into a RAM buffer, but the GE samples RAM textures ~8x slower than VRAM.
				 * Copy it to VRAM sequentially first (cheap), then sample the VRAM copy. */
				if (gu_data.texbuffer != gu_data.virtbuffer)
				{
					sceGuCopyImage(gu_data.virt_pixel_mode, 0, 0, gu_data.virt_sl_pixelpitch, gu_data.virt_height,
						gu_data.virt_sl_pixelpitch, gu_data.virtbuffer, 0, 0, gu_data.virt_sl_pixelpitch, gu_data.texbuffer);
					sceGuTexSync();
					sceGuTexFlush();
				}

				//q1
				sceGuTexImage(0,  //mipmaplevel
					512, 512,  //width, height
					gu_data.virt_sl_pixelpitch, //buffer width
					gu_data.texbuffer);
				//topleft
				v[0].s = 0;//tex x
				v[0].t = 0;//tex y
				v[0].c = tex_color;
				v[0].x = 0; //scr x
				v[0].y = 0; //scr y
				v[0].z = 0.0f;
				//bottom right
				v[1].s = (gu_data.virt_width/2);
				v[1].t = (gu_data.virt_height/2);
				v[1].c = tex_color;
				v[1].x = 480/2;
				v[1].y = 272/2;
				v[1].z = z;
				sceGumDrawArray(GU_SPRITES, 
					GU_TEXTURE_32BITF | PSPVIRT_GU_TEXTURE_FORMAT | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
					1 * 2, 0, v);
				//q2
				v = (VERT *)sceGuGetMemory(sizeof(VERT) * 2 * 1);
				sceGuTexImage(0,  //mipmaplevel
					512, 512,  //width, height
					gu_data.virt_sl_pixelpitch, //buffer width
					(virt_pixel_type *)gu_data.texbuffer + (gu_data.virt_width/2));
				//topleft
				v[0].s = 0;//tex x
				v[0].t = 0;//tex y
				v[0].c = tex_color;
				v[0].x = 480/2; //scr x
				v[0].y = 0; //scr y
				v[0].z = 0.0f;
				//bottom right
				v[1].s = (gu_data.virt_width/2);
				v[1].t = (gu_data.virt_height/2);
				v[1].c = tex_color;
				v[1].x = 480;
				v[1].y = 272/2;
				v[1].z = z;
				sceGumDrawArray(GU_SPRITES, 
					GU_TEXTURE_32BITF | PSPVIRT_GU_TEXTURE_FORMAT | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
					1 * 2, 0, v);
				//q3
				v = (VERT *)sceGuGetMemory(sizeof(VERT) * 2 * 1);
				sceGuTexImage(0,  //mipmaplevel
					512, 512,  //width, height
					gu_data.virt_sl_pixelpitch, //buffer width
					(virt_pixel_type *)gu_data.texbuffer + (gu_data.virt_sl_pixelpitch * (gu_data.virt_height/2)));
				//topleft
				v[0].s = 0;//tex x
				v[0].t = 0;//tex y
				v[0].c = tex_color;
				v[0].x = 0; //scr x
				v[0].y = 272/2; //scr y
				v[0].z = 0.0f;
				//bottom right
				v[1].s = (gu_data.virt_width/2);
				v[1].t = (gu_data.virt_height/2);
				v[1].c = 0xFFFFFFFF;
				v[1].x = 480/2;
				v[1].y = 272;
				v[1].z = z;
				sceGumDrawArray(GU_SPRITES, 
					GU_TEXTURE_32BITF | PSPVIRT_GU_TEXTURE_FORMAT | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
					1 * 2, 0, v);
				//q4
				v = (VERT *)sceGuGetMemory(sizeof(VERT) * 2 * 1);
				sceGuTexImage(0,  //mipmaplevel
					512, 512,  //width, height
					gu_data.virt_sl_pixelpitch, //buffer width
					(virt_pixel_type *)gu_data.texbuffer + (gu_data.virt_sl_pixelpitch * (gu_data.virt_height/2)) + (gu_data.virt_width/2));
				//topleft
				v[0].s = 0;//tex x
				v[0].t = 0;//tex y
				v[0].c = 0xFFFFFFFF;
				v[0].x = 480/2; //scr x
				v[0].y = 272/2; //scr y
				v[0].z = 0.0f;
				//bottom right
				v[1].s = (gu_data.virt_width/2);
				v[1].t = (gu_data.virt_height/2);
				v[1].c = tex_color;
				v[1].x = 480;
				v[1].y = 272;
				v[1].z = z;
				sceGumDrawArray(GU_SPRITES, 
					GU_TEXTURE_32BITF | PSPVIRT_GU_TEXTURE_FORMAT | GU_VERTEX_32BITF | GU_TRANSFORM_2D,
					1 * 2, 0, v);
				//EndList();

			}

			if (sf_danzeffOn)
			{
				//StartList();
				danzeff_render();
			}
			render_end_list();
			gfx_unlock();
#if LINKS_PERF
			frame_hold_us = psp_diag_time_us() - frame_lock_us;
#endif

			/* flipping */
			PSP_PERF_R_ENTER(PERF_R_VSYNC);
			sceDisplayWaitVblankStart();
			PSP_PERF_R_LEAVE();
			PSP_PERF_R_ENTER(PERF_R_SWAP);
			gScreen->SwapBuffers();
			PSP_PERF_R_LEAVE();
			PSP_PERF_R_LEAVE();	/* PERF_R_BUILD */

			{
				unsigned long frame_elapsed_us = psp_diag_time_us() - frame_started_us;
#if LINKS_PERF
				PSP_PERF_RENDER_FRAME((unsigned)frame_elapsed_us, (unsigned)s_perfFrameGeUs, (unsigned)frame_hold_us);
#endif
				if (frame_elapsed_us >= 30000UL)
					psp_diag_log("GU_FRAME_SLOW", "thread=%d frame=%u duration_us=%lu mouse=(%d,%d) dirty_after=%d",
						(int)sceKernelGetThreadId(), rendered_frames, frame_elapsed_us, frame_mouse_x,
						frame_mouse_y, (int)s_bbDirty);
				previous_frame_end_us = psp_diag_time_us();
			}
		}

		PSP_PERF_R_ENTER(PERF_R_IDLE);
		sceKernelDelayThread(1000); /* yield for 1 ms; rendering is dirty-flag driven */
		PSP_PERF_R_LEAVE();
	}
	psp_diag_log("GU_THREAD", "render exit uid=%d", (int)sceKernelGetThreadId());
	return 0;
}

extern "C" void psp_reset_graphic_mode()
{
	/* (Re)set graphic mode */
	static int is_first_time = 1;
	uintptr_t CacheMask = (uintptr_t)0x44000000; /* uncached access */

	if (gu_data.guinitialized)
		sceGuTerm();

	gu_data.framesize = 
		gu_data.display_height * gu_data.display_sl_pixelpitch * gu_data.display_pixel_size;
	gu_data.virtframesize = 
		gu_data.virt_height * gu_data.virt_sl_pixelpitch * gu_data.virt_pixel_size;

	psp_diag_log("GFX_INIT", "reset_graphic_mode first=%d virt=%dx%d pitch=%d px=%d virtframesize=%d guinit=%d",
		is_first_time, gu_data.virt_width, gu_data.virt_height, gu_data.virt_sl_bytepitch,
		gu_data.virt_pixel_size, gu_data.virtframesize, gu_data.guinitialized);
	if (is_first_time)
	{
		/* GU Set up code: */
		psp_diag_log("GFX_INIT", "psp_init begin");
		psp_init();
		psp_diag_log("GFX_INIT", "psp_init done; creating gfx sema");
		if (s_gfxSema < 0) s_gfxSema = sceKernelCreateSema("Links2Gfx", 0, 1, 1, NULL);
		psp_diag_log("GFX_INIT", "sema=%08X; valloc(%d)", (unsigned)s_gfxSema, gu_data.virtframesize);
		gu_data.virtbuffer    = (unsigned char*)me_draw_alloc_fb(gu_data.virtframesize);
		gu_data.texbuffer     = (unsigned char*)(CacheMask | (uintptr_t)valloc(gu_data.virtframesize));
		if (!gu_data.virtbuffer)	/* no ME: draw straight into the VRAM buffer */
			gu_data.virtbuffer = gu_data.texbuffer;
		psp_diag_log("GFX_INIT", "virtbuffer=%p; starting ME draw", (void *)gu_data.virtbuffer);
		me_draw_start();
		psp_diag_log("GFX_INIT", "me_draw_start returned");
		is_first_time = 0;
	}
	me_draw_configure(gu_data.virtbuffer, gu_data.virt_sl_bytepitch, gu_data.virt_pixel_size);

	psp_diag_log("GFX_INIT", "ME configured; GU state setup begin");
	gScreen->StartList();
	sceGuEnable(GU_BLEND);
	sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
	sceGuEnable(GU_TEXTURE_2D);
	sceGuTexMode(gu_data.virt_pixel_mode, 0,0,0);
	sceGuTexImage(0,  //mipmaplevel
				 512, 512,  //width, height
				 gu_data.virt_sl_pixelpitch, //buffer width
				 gu_data.texbuffer);
	sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
	sceGuTexEnvColor(0x0);
	sceGuTexOffset(0.0f, 0.0f);
	sceGuTexScale(1.0f / 480.0f, 1.0f / 272.0f);
	sceGuTexWrap(GU_CLAMP, GU_CLAMP);
	sceGuTexFilter( GU_LINEAR, GU_LINEAR );
	gScreen->EndList();
	gu_data.guinitialized = 1;
	psp_diag_log("GFX_INIT", "reset_graphic_mode done");
}

static unsigned char *pspgu_init_driver(unsigned char *param, unsigned char *ignore)
{
	//struct stat st;
	pspgu_old_vd = NULL;
	ignore=ignore;
	pspgu_driver_param=NULL;
	if(param != NULL)
		pspgu_driver_param=stracpy(param);

	gu_data.virt_width  = 480;
	gu_data.virt_height = 272;
	gu_data.virt_sl_pixelpitch  = 512;
	gu_data.virt_pixel_mode = PSPVIRT_GU_PIXEL_FORMAT;
	gu_data.virt_pixel_size = PSPVIRT_PIXELSIZE;
	gu_data.virt_sl_bytepitch   = gu_data.virt_sl_pixelpitch * gu_data.virt_pixel_size;

	gu_data.display_width  = 480;
	gu_data.display_height = 272;
	gu_data.display_sl_pixelpitch  = 512;
	gu_data.display_pixel_mode = PSPSCR_GU_PIXEL_FORMAT;
	gu_data.display_pixel_size = PSPSCR_PIXELSIZE;
	gu_data.display_sl_bytepitch   = gu_data.display_sl_pixelpitch * gu_data.display_pixel_size;

	gu_data.guinitialized = 0;

	border_left = border_right = border_top = border_bottom = 0;

	//pspgu_console = st.st_rdev & 0xff;

	pspgu_driver.x=gu_data.virt_width;
	pspgu_driver.y=gu_data.virt_height;
	pspgu_colors=1<<(gu_data.virt_pixel_size*8);

	if (init_virtual_devices(&pspgu_driver, NUMBER_OF_DEVICES))
	{
		if(pspgu_driver_param) { mem_free(pspgu_driver_param); pspgu_driver_param=NULL; }
		return stracpy((unsigned char*)"Allocation of virtual devices failed.\n");
	}

	/* Initialize GU */
	psp_reset_graphic_mode();



#if (PSPVIRT_PIXEL_FORMAT_NUMBER==4444)/* 387 = ABGR 4444 */
	pspgu_driver.depth = 387;
#endif

#if (PSPVIRT_PIXEL_FORMAT_NUMBER==5650)/* 131 = BGR 565 */
	pspgu_driver.depth = 131;
#endif

#if (PSPVIRT_PIXEL_FORMAT_NUMBER==8888)/* 32bpp (ABGR 8888) */
	pspgu_driver.depth=gu_data.virt_pixel_size&7;
	pspgu_driver.depth|=(24/*pspgu_bits_pp*/&31)<<3;
	if (htons (0x1234) == 0x1234) pspgu_driver.depth |= 0x100;
#endif

	pspgu_driver.get_color=get_color_fn(pspgu_driver.depth);

	/* Pass info to Danzeff */
	danzeff_set_screen(PSPSCR_PIXELSIZE, PSPSCR_GU_PIXEL_FORMAT, PSPSCR_GU_TEXTURE_FORMAT);

	/* mouse */
	mouse_buffer=(unsigned char*)mem_alloc(gu_data.virt_pixel_size*arrow_area);
	background_buffer=(unsigned char*)mem_alloc(gu_data.virt_pixel_size*arrow_area);
	new_background_buffer=(unsigned char*)mem_alloc(gu_data.virt_pixel_size*arrow_area);
	background_x=mouse_x=gu_data.virt_width>>1;
	background_y=mouse_y=gu_data.virt_height>>1;
	mouse_black=pspgu_driver.get_color(0);
	mouse_white=pspgu_driver.get_color(0xffffff);
	mouse_graphics_device=pspgu_driver.init_device();
	virtual_devices[0] = NULL;
	global_mouse_hidden=1;

	/*if (border_left | border_top | border_right | border_bottom) */
	show_mouse();
	s_bbDirty = truE;

	/* Use one native PSP kernel thread for the GU worker. */
	{
		SceUID current_id = sceKernelGetThreadId();
		int start_result;
		g_render_thread_running = 1;
		g_render_thread_id = sceKernelCreateThread(
			"Links2Render", render_thread, 45, 32 * 1024,
			PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU, NULL);
		psp_diag_log("GU_THREAD", "CreateThread caller=%d result_uid=%d",
			(int)current_id, (int)g_render_thread_id);
		if (g_render_thread_id < 0) {
			g_render_thread_running = 0;
			return stracpy((unsigned char *)"Unable to create PSP render thread.\n");
		}
		start_result = sceKernelStartThread(g_render_thread_id, 0, NULL);
		psp_diag_log("GU_THREAD", "StartThread target=%d result=%08X",
			(int)g_render_thread_id, (unsigned int)start_result);
		if (start_result < 0) {
			int delete_result = -1;
			g_render_thread_running = 0;
			if (g_render_thread_id != current_id) {
				psp_diag_log("GU_THREAD", "attempt DeleteThread rollback caller=%d target=%d",
					(int)current_id, (int)g_render_thread_id);
				delete_result = sceKernelDeleteThread(g_render_thread_id);
			}
			psp_diag_log("GU_THREAD", "rollback caller=%d target=%d start=%08X delete=%08X",
				(int)current_id, (int)g_render_thread_id,
				(unsigned int)start_result, (unsigned int)delete_result);
			g_render_thread_id = -1;
			return stracpy((unsigned char *)"Unable to start PSP render thread.\n");
		}
	}

	/* Start Input Timer and expose the GU worker to the Sony utility dialogs. */
	install_timer(10, pspInputThread, NULL);
	psp_utility_renderer_started();
	{
		static int network_init_attempted = 0;
		if (!network_init_attempted) {
			int net_result;
			network_init_attempted = 1;
			net_result = psp_network_init();
			psp_diag_log("NET_INIT", "psp_network_init result=%d", net_result);
			psp_network_diag_start();
		}
	}

	return NULL;
}

static void pspgu_shutdown_driver(void)
{
	if (g_render_thread_id >= 0) {
		SceUID current_id = sceKernelGetThreadId();
		SceUID render_id = g_render_thread_id;
		int wait_result = 0;
		int delete_result = 0;
		psp_utility_renderer_stopped();
		g_render_thread_running = 0;
		psp_diag_log("GU_THREAD", "shutdown caller=%d render=%d",
			(int)current_id, (int)render_id);
		if (render_id == current_id) {
			/* Deleting the calling thread is invalid; the app is exiting. */
			psp_diag_log("GU_THREAD", "skip self-delete caller=%d target=%d",
				(int)current_id, (int)render_id);
		} else {
			wait_result = sceKernelWaitThreadEnd(render_id, NULL);
			psp_diag_log("GU_THREAD", "WaitThreadEnd caller=%d target=%d result=%08X",
				(int)sceKernelGetThreadId(), (int)render_id, (unsigned int)wait_result);
			if (wait_result >= 0) {
				SceUID delete_caller = sceKernelGetThreadId();
				if (delete_caller != render_id) {
					psp_diag_log("GU_THREAD", "attempt DeleteThread caller=%d target=%d",
						(int)delete_caller, (int)render_id);
					delete_result = sceKernelDeleteThread(render_id);
					psp_diag_log("GU_THREAD", "DeleteThread caller=%d target=%d result=%08X",
						(int)delete_caller, (int)render_id, (unsigned int)delete_result);
				}
			} else {
				/* Do not issue DeleteThread for a worker not proven dormant. */
			}
		}
		g_render_thread_id = -1;
	}
	mem_free(mouse_buffer);
	mem_free(background_buffer);
	mem_free(new_background_buffer);
	pspgu_driver.shutdown_device(mouse_graphics_device);

	shutdown_virtual_devices();
	if(pspgu_driver_param) mem_free(pspgu_driver_param);
}


static unsigned char *pspgu_get_driver_param(void)
{
    return pspgu_driver_param;
}


/* Return value:        0 alloced on heap
 *                      1 alloced in vidram
 *                      2 alloced in X server shm
 */
static int pspgu_get_empty_bitmap(struct bitmap *dest)
{
	if (dest->x && (unsigned)dest->x * (unsigned)dest->y / (unsigned)dest->x != (unsigned)dest->y) overalloc();
	if ((unsigned)dest->x * (unsigned)dest->y > (unsigned)MAXINT / gu_data.virt_pixel_size) overalloc();
	dest->data=mem_alloc(dest->x*dest->y*gu_data.virt_pixel_size);
	dest->skip=dest->x*gu_data.virt_pixel_size;
	dest->flags=0;
	return 0;
}

static void pspgu_register_bitmap(struct bitmap *bmp)
{
	s_bbDirty = truE;
}

static void pspgu_unregister_bitmap(struct bitmap *bmp)
{
	me_draw_fence();	/* queued blits may still read this bitmap */
	mem_free(bmp->data);
}

static void *pspgu_prepare_strip(struct bitmap *bmp, int top, int lines)
{
	me_draw_fence();	/* queued blits may still read this bitmap */
	return ((char *)bmp->data)+bmp->skip*top;
}

static void pspgu_commit_strip(struct bitmap *bmp, int top, int lines)
{
	s_bbDirty = truE;
	return;
}

void pspgu_draw_bitmap(struct graphics_device *dev,struct bitmap* hndl, int x, int y)
{
	CLIP_PREFACE

	PSP_PERF_COUNT(PERF_C_BLIT, 1);
	PSP_PERF_COUNT(PERF_C_BLIT_PX, xs*ys);
	me_draw_blit((unsigned)(y*gu_data.virt_sl_bytepitch+x*gu_data.virt_pixel_size), data,
		(unsigned)(xs*gu_data.virt_pixel_size), (unsigned)ys, (unsigned)hndl->skip);
	END_GR
	s_bbDirty = truE;
}

/* Immediate, synchronous blit for the software mouse cursor: its source buffers are reused at once,
 * so the ME must not hold references to them. Callers hold the framebuffer lock. */
static void pspgu_draw_bitmap_direct(struct graphics_device *dev,struct bitmap* hndl, int x, int y)
{
	unsigned char *scr_start;
	int xs=hndl->x,ys=hndl->y;
	char *data=(char*)hndl->data;

	TEST_INACTIVITY
	if (x>=dev->clip.x2||x+xs<=dev->clip.x1) return;
	if (y>=dev->clip.y2||y+ys<=dev->clip.y1) return;
	if (x+xs>dev->clip.x2) xs=dev->clip.x2-x;
	if (y+ys>dev->clip.y2) ys=dev->clip.y2-y;
	if (dev->clip.x1-x>0){
		xs-=(dev->clip.x1-x);
		data+=gu_data.virt_pixel_size*(dev->clip.x1-x);
		x=dev->clip.x1;
	}
	if (dev->clip.y1-y>0){
		ys-=(dev->clip.y1-y);
		data+=hndl->skip*(dev->clip.y1-y);
		y=dev->clip.y1;
	}
	me_draw_fence();
	scr_start=(unsigned char*)(gu_data.virtbuffer+y*gu_data.virt_sl_bytepitch+x*gu_data.virt_pixel_size);
	for(;ys;ys--){
		memcpy(scr_start,data,xs*gu_data.virt_pixel_size);
		data+=hndl->skip;
		scr_start+=gu_data.virt_sl_bytepitch;
	}
	s_bbDirty = truE;
}

static void pspgu_draw_bitmaps(struct graphics_device *dev, struct bitmap **hndls, int n, int x, int y)
{
	TEST_INACTIVITY

	if (x>=gu_data.virt_width||y>gu_data.virt_height) return;
	while(x+(*hndls)->x<=0&&n){
		x+=(*hndls)->x;
		n--;
		hndls++;
	}
	while(n&&x<=gu_data.virt_width){
		pspgu_draw_bitmap(dev, *hndls, x, y);
		x+=(*hndls)->x;
		n--;
		hndls++;
	}
}

static void pspgu_fill_area(struct graphics_device *dev, int left, int top, int right, int bottom, long color)
{

	FILL_CLIP_PREFACE

	PSP_PERF_COUNT(PERF_C_FILL, 1);
	PSP_PERF_COUNT(PERF_C_FILL_PX, (right-left)*(bottom-top));
	me_draw_fill((unsigned)(top*gu_data.virt_sl_bytepitch+left*gu_data.virt_pixel_size),
		(unsigned)((right-left)*gu_data.virt_pixel_size), (unsigned)(bottom-top), (unsigned)color);
	END_GR
	s_bbDirty = truE;
}

static void pspgu_draw_hline(struct graphics_device *dev, int left, int y, int right, long color)
{
	HLINE_CLIP_PREFACE

	PSP_PERF_COUNT(PERF_C_FILL, 1);
	PSP_PERF_COUNT(PERF_C_FILL_PX, right-left);
	me_draw_fill((unsigned)(y*gu_data.virt_sl_bytepitch+left*gu_data.virt_pixel_size),
		(unsigned)((right-left)*gu_data.virt_pixel_size), 1u, (unsigned)color);
	END_GR
	s_bbDirty = truE;
}

static void pspgu_draw_vline(struct graphics_device *dev, int x, int top, int bottom, long color)
{
	VLINE_CLIP_PREFACE

	PSP_PERF_COUNT(PERF_C_FILL, 1);
	PSP_PERF_COUNT(PERF_C_FILL_PX, bottom-top);
	me_draw_fill((unsigned)(top*gu_data.virt_sl_bytepitch+x*gu_data.virt_pixel_size),
		(unsigned)gu_data.virt_pixel_size, (unsigned)(bottom-top), (unsigned)color);
	END_GR
	s_bbDirty = truE;
}

static int pspgu_hscroll(struct graphics_device *dev, struct rect_set **ignore, int sc)
{
	unsigned char *dest, *src;
	int y;
	int len;
	HSCROLL_CLIP_PREFACE

	me_draw_fence();	/* scrolling reads the framebuffer */
	PSP_PERF_COUNT(PERF_C_SCROLL, 1);
	PSP_PERF_COUNT(PERF_C_SCROLL_PX, (dev->clip.x2-dev->clip.x1)*(dev->clip.y2-dev->clip.y1));
	ignore=NULL;
	if (sc>0){
		len=(dev->clip.x2-dev->clip.x1-sc)*gu_data.virt_pixel_size;
		src=gu_data.virtbuffer+gu_data.virt_sl_bytepitch*dev->clip.y1+dev->clip.x1*gu_data.virt_pixel_size;
		dest=src+sc*gu_data.virt_pixel_size;
		for (y=dev->clip.y2-dev->clip.y1;y;y--){
			memmove(dest,src,len);
			dest+=gu_data.virt_sl_bytepitch;
			src+=gu_data.virt_sl_bytepitch;
		}
	}else{
		len=(dev->clip.x2-dev->clip.x1+sc)*gu_data.virt_pixel_size;
		dest=gu_data.virtbuffer+gu_data.virt_sl_bytepitch*dev->clip.y1+dev->clip.x1*gu_data.virt_pixel_size;
		src=dest-sc*gu_data.virt_pixel_size;
		for (y=dev->clip.y2-dev->clip.y1;y;y--){
			memmove(dest,src,len);
			dest+=gu_data.virt_sl_bytepitch;
			src+=gu_data.virt_sl_bytepitch;
		}
	}
	END_GR
	s_bbDirty = truE;
	return 1;
}

static int pspgu_vscroll(struct graphics_device *dev, struct rect_set **ignore, int sc)
{
	unsigned char *dest, *src;
	int y;
	int len;

	VSCROLL_CLIP_PREFACE

	me_draw_fence();	/* scrolling reads the framebuffer */
	PSP_PERF_COUNT(PERF_C_SCROLL, 1);
	PSP_PERF_COUNT(PERF_C_SCROLL_PX, (dev->clip.x2-dev->clip.x1)*(dev->clip.y2-dev->clip.y1));
	ignore=NULL;
	len=(dev->clip.x2-dev->clip.x1)*gu_data.virt_pixel_size;
	if (sc>0){
		/* Down */
		dest=gu_data.virtbuffer+(dev->clip.y2-1)*gu_data.virt_sl_bytepitch+dev->clip.x1*gu_data.virt_pixel_size;
		src=dest-gu_data.virt_sl_bytepitch*sc;
		for (y=dev->clip.y2-dev->clip.y1-sc;y;y--){
			memcpy(dest,src,len);
			dest-=gu_data.virt_sl_bytepitch;
			src-=gu_data.virt_sl_bytepitch;
		}
	}else{
		/* Up */
		dest=gu_data.virtbuffer+dev->clip.y1*gu_data.virt_sl_bytepitch+dev->clip.x1*gu_data.virt_pixel_size;
		src=dest-gu_data.virt_sl_bytepitch*sc;
		for (y=dev->clip.y2-dev->clip.y1+sc;y;y--){
			memcpy(dest,src,len);
			dest+=gu_data.virt_sl_bytepitch;
			src+=gu_data.virt_sl_bytepitch;
		}
	}
	END_GR
	s_bbDirty = truE;
	return 1;
}

static void pspgu_set_clip_area(struct graphics_device *dev, struct rect *r)
{
	memcpy(&dev->clip, r, sizeof(struct rect));
	if (dev->clip.x1>=dev->clip.x2||dev->clip.y2<=dev->clip.y1||dev->clip.y2<=0||dev->clip.x2<=0||dev->clip.x1>=gu_data.virt_width
			||dev->clip.y1>=gu_data.virt_height){
		/* Empty region */
		dev->clip.x1=dev->clip.x2=dev->clip.y1=dev->clip.y2=0;
	}else{
		if (dev->clip.x1<0) dev->clip.x1=0;
		if (dev->clip.x2>gu_data.virt_width) dev->clip.x2=gu_data.virt_width;
		if (dev->clip.y1<0) dev->clip.y1=0;
		if (dev->clip.y2>gu_data.virt_height) dev->clip.y2=gu_data.virt_height;
	}
}

static int pspgu_block(struct graphics_device *dev)
{
	if (pspgu_old_vd) return 1;
	pspgu_old_vd = current_virtual_device;
	current_virtual_device=NULL;
	return 0;
}

static void pspgu_unblock(struct graphics_device *dev)
{
	current_virtual_device = pspgu_old_vd;
	pspgu_old_vd = NULL;
	//if (border_left | border_top | border_right | border_bottom) 
	//	memset(pspgu_mem,0,pspgu_mem_size);
	if (current_virtual_device) current_virtual_device->redraw_handler(current_virtual_device
			,&current_virtual_device->size);
}

 struct graphics_driver pspgu_driver={
	(unsigned char*)"pspgu",
	pspgu_init_driver,
	init_virtual_device,
	shutdown_virtual_device,
	pspgu_shutdown_driver,
	pspgu_get_driver_param,
	pspgu_get_empty_bitmap,
	/*pspgu_get_filled_bitmap,*/
	pspgu_register_bitmap,
	pspgu_prepare_strip,
	pspgu_commit_strip,
	pspgu_unregister_bitmap,
	pspgu_draw_bitmap,
	pspgu_draw_bitmaps,
	NULL,	/* pspgu_get_color */
	pspgu_fill_area,
	pspgu_draw_hline,
	pspgu_draw_vline,
	pspgu_hscroll,
	pspgu_vscroll,
	pspgu_set_clip_area,
	pspgu_block,
	pspgu_unblock,
	NULL,	/* set_title */
	NULL, /* exec */
	0,				/* depth (filled in pspgu_init_driver function) */
	0, 0,				/* size (in X is empty) */
	GD_DONT_USE_SCROLL|GD_NEED_CODEPAGE,		/* flags */
	0,				/* codepage */
	NULL,				/* shell */
};


#endif /* GRDRV_PSPGU */

extern "C" void psp_toggle_zoom(void)
{
	s_Zoom = (s_Zoom == falsE) ? truE : falsE;
	s_bbDirty = truE;
}
