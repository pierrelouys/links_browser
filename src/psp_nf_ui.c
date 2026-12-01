/*
 * psp_nf_ui.c - NetFront-style user interface for the Links PSP port.
 *
 * The whole interface (title/address rows, the 11-icon tool bar, the pop-up
 * menus, the dark list screens, message boxes, settings and the help page)
 * is drawn here.  The classic Links menu bar and dialogs are not used for any
 * of it.  Layout, icon order, menu entries and help text follow the Sony
 * Internet Browser (NetFront) as photographed on a PSP.
 *
 * Normal browsing: a title row on top and a thin status row at the bottom.
 * Triangle opens the tool bar: address row on top, caption + icon row at the
 * bottom.  Menus pop up from the icons; Bookmarks and History are full
 * screen lists.
 */

#include "links.h"
#include "psp_nf_ui.h"
#include "psp_diag.h"
#include "psp_nf_icons.h"
#include "psp.h"

#if defined(PSP) && defined(G)

#include <stdio.h>
#include <string.h>
#include "psp_memory.h"

#define S(x) ((unsigned char *)(x))

#ifndef HOMEPAGE_URL
#define HOMEPAGE_URL "https://lite.duckduckgo.com/lite/"
#endif

/* ------------------------------------------------------------------ */
/* geometry (480x272)                                                  */

#define NF_TITLE_H	18	/* title row                              */
#define NF_STAT_H	12	/* status row in normal view              */
#define NF_ADDR_H	22	/* address row (tool bar open)            */
#define NF_ICON_H	36	/* icon row                               */
#define NF_CAP_H	14	/* caption row above the icons            */
#define NF_BAR_H	(NF_CAP_H + NF_ICON_H)
#define NF_ROW_H	18	/* menu row pitch                         */
#define NF_FONT		12
#define NF_FONT_SMALL	11

static int nf_fullscreen = 0;
static int nf_phase = 0;

int psp_nf_top_h(void) { return nf_fullscreen ? 0 : NF_TITLE_H; }
int psp_nf_bottom_h(void) { return nf_fullscreen ? 0 : NF_STAT_H; }

/* ------------------------------------------------------------------ */
/* palette and styles                                                  */

enum {
	C_BAR, C_BAR_HI, C_BAR_LO, C_BOT, C_PILL, C_PILL_ACT, C_PANEL, C_SEL,
	C_LINE, C_DARK, C_DARK2, C_ICON, C_ICON_FOC, C_ICON_DIS, C_DISC,
	C_DISC_ARROW, C_LOCK, C_GLOBE, C_TRACK, C_FILL, C_HELP, C_MSG, C_WHITE,
	C_INK, C_SPIN0, C_SPIN1, C_SPIN2, C_SPIN3, C_N
};

static const int nf_rgb[C_N] = {
	0x7d8591, 0xa3aab4, 0x5d6570, 0x6a727e, 0xb7bcc5, 0xffffff, 0x9aa2ad, 0xc9ced6,
	0x6f7782, 0x3b4049, 0x4a505a, 0xd9dde3, 0xffffff, 0x8e96a1, 0xbfc4cc,
	0x58606b, 0xf0b830, 0xdfe9f7, 0x4c535d, 0x9fd0ff, 0xdde1e6, 0x8b939f, 0xffffff,
	0x20252d, 0xffffff, 0xd4d9e0, 0xaab1bc, 0x848c98
};
static long nf_dc[C_N];
static int nf_colors_done = 0;

enum {
	ST_TITLE, ST_STATUS, ST_PILL, ST_PILL_ACT, ST_MENU, ST_MENU_DIS, ST_SEL,
	ST_SEL_DIS, ST_DARK, ST_DARK_SEL, ST_DARK_DIM, ST_CAP, ST_HELP, ST_HELPT,
	ST_MSG, ST_MSG_SEL, ST_N
};
static struct style *nf_st[ST_N];

#define NF_MENU_FG	0xffffff
#define NF_MENU_BG	0x6a727e
#define NF_SCR_AREA	0x9aa2ad
#define NF_SCR_BAR	0xd9dde3
#define NF_SCR_FRAME	0x5d6570

void psp_nf_theme_apply(void)
{
	G_BFU_FG_COLOR = NF_MENU_FG;
	G_BFU_BG_COLOR = NF_MENU_BG;
	G_SCROLL_BAR_AREA_COLOR = NF_SCR_AREA;
	G_SCROLL_BAR_BAR_COLOR = NF_SCR_BAR;
	G_SCROLL_BAR_FRAME_COLOR = NF_SCR_FRAME;
}

static void nf_colors_ready(void)
{
	int i;
	if (nf_colors_done) return;
	for (i = 0; i < C_N; i++) nf_dc[i] = dip_get_color_sRGB(nf_rgb[i]);
	nf_colors_done = 1;
}

static void nf_mkstyle(int id, int fg, int bg, int size)
{
	nf_st[id] = g_get_style(fg, bg, size, G_BFU_DEFAULT_FONT, 0);
}

static void nf_icons_warm(void);

void psp_nf_init(void)
{
	nf_colors_done = 0;
	psp_nf_icons_load();
	nf_mkstyle(ST_TITLE, 0xffffff, nf_rgb[C_BAR], NF_FONT);
	nf_mkstyle(ST_STATUS, 0xeef1f5, nf_rgb[C_BOT], NF_FONT_SMALL);
	nf_mkstyle(ST_PILL, nf_rgb[C_INK], nf_rgb[C_PILL], NF_FONT);
	nf_mkstyle(ST_PILL_ACT, 0x000000, nf_rgb[C_PILL_ACT], NF_FONT);
	nf_mkstyle(ST_MENU, 0xffffff, nf_rgb[C_PANEL], NF_FONT);
	nf_mkstyle(ST_MENU_DIS, 0xc3c9d1, nf_rgb[C_PANEL], NF_FONT);
	nf_mkstyle(ST_SEL, 0xffffff, nf_rgb[C_SEL], NF_FONT);
	nf_mkstyle(ST_SEL_DIS, 0xe3e6ea, nf_rgb[C_SEL], NF_FONT);
	nf_mkstyle(ST_DARK, 0xffffff, nf_rgb[C_DARK], NF_FONT);
	nf_mkstyle(ST_DARK_SEL, nf_rgb[C_INK], 0xf0f2f6, NF_FONT);
	nf_mkstyle(ST_DARK_DIM, 0x9aa0aa, nf_rgb[C_DARK], NF_FONT);
	nf_mkstyle(ST_CAP, 0xffffff, nf_rgb[C_BOT], NF_FONT);
	nf_mkstyle(ST_HELP, 0x2b3038, nf_rgb[C_HELP], NF_FONT_SMALL);
	nf_mkstyle(ST_HELPT, 0xffffff, nf_rgb[C_BAR], 14);
	nf_mkstyle(ST_MSG, 0xffffff, nf_rgb[C_MSG], NF_FONT);
	nf_mkstyle(ST_MSG_SEL, nf_rgb[C_INK], 0xf0f2f6, NF_FONT);
	nf_icons_warm();
}

static void nf_icons_forget(void);

void psp_nf_shutdown(void)
{
	int i;
	for (i = 0; i < ST_N; i++) if (nf_st[i]) g_free_style(nf_st[i]), nf_st[i] = NULL;
	nf_icons_forget();
	psp_nf_icons_free();
	nf_colors_done = 0;
}

/* ------------------------------------------------------------------ */
/* pixel art: '#' primary colour, 'o' secondary colour, '.' empty      */

#define G12(n) static const char *const n[12]

G12(nf_g_file) = {
	".##########.", "############", "##o##ooooo##", "############",
	"##o#########", "############", "##o#########", "############",
	"##o#########", "############", "############", ".##########."
};
G12(nf_g_reload) = {
	"...#####....", "..##...###..", ".##.....###.", ".#.....#####",
	"##.......###", "#.........#.", "............", ".#.........#",
	"###.......##", "#####.....#.", ".###.....##.", "..###...##.."
};
G12(nf_g_stop) = {
	"............", ".##......##.", ".###....###.", "..###..###..",
	"...######...", "....####....", "....####....", "...######...",
	"..###..###..", ".###....###.", ".##......##.", "............"
};
G12(nf_g_home) = {
	".....##.....", "....####....", "...######...", "..########..",
	".##########.", "############", "..########..", "..########..",
	"..#####oo#..", "..#####oo#..", "..########..", "..########.."
};
G12(nf_g_heart) = {
	".####..####.", "############", "############", "############",
	".##########.", "..########..", "...######...", "....####....",
	".....##.....", "............", "............", "............"
};
G12(nf_g_hist) = {
	"....####....", "..##....##..", ".#...o....#.", ".#...o....#.",
	"#....o.....#", "#....o.....#", "#....ooooo.#", "#..........#",
	".#........#.", ".#........#.", "..##....##..", "....####...."
};
G12(nf_g_search) = {
	"..#####.....", ".##...##....", "##.....##...", "#.......#...",
	"#.......#...", "##.....##...", ".##...###...", "..#####.##..",
	"........###.", ".........###", "..........##", "............"
};
G12(nf_g_view) = {
	".##########.", "############", "#####oo#####", "####oooo####",
	"###oo##oo###", "###oo##oo###", "##oo####oo##", "##oooooooo##",
	"#oo######oo#", "############", "############", ".##########."
};
G12(nf_g_tools) = {
	"....####....", "....#..#....", "############", "############",
	"############", "############", "#####oo#####", "############",
	"############", "############", "############", ".##########."
};
G12(nf_g_help) = {
	"...######...", "..########..", ".###....###.", ".###....###.",
	"........###.", ".......###..", ".....####...", ".....###....",
	".....###....", "............", ".....###....", ".....###...."
};
G12(nf_g_globe) = {
	"...######...", "..#..##..#..", ".#...##...#.", ".#...##...#.",
	"############", "#....##....#", "#....##....#", "############",
	".#...##...#.", ".#...##...#.", "..#..##..#..", "...######..."
};
static const char *const nf_g_larr[8] = {
	"...#....", "..##....", ".#######", "########", "########", ".#######", "..##....", "...#...."
};
static const char *const nf_g_rarr[8] = {
	"....#...", "....##..", "#######.", "########", "########", "#######.", "....##..", "....#..."
};
static const char *const nf_g_lock[10] = {
	"..####..", ".#....#.", ".#....#.", "########", "########",
	"###..###", "###..###", "###..###", "########", "########"
};
/* 9x9 button symbols */
static const char *const nf_g_cross[9] = {
	"#.......#", ".#.....#.", "..#...#..", "...#.#...", "....#....",
	"...#.#...", "..#...#..", ".#.....#.", "#.......#"
};
static const char *const nf_g_circle[9] = {
	"..#####..", ".#.....#.", "#.......#", "#.......#", "#.......#",
	"#.......#", "#.......#", ".#.....#.", "..#####.."
};
static const char *const nf_g_tri[9] = {
	"....#....", "...#.#...", "...#.#...", "..#...#..", "..#...#..",
	".#.....#.", ".#.....#.", "#########", "........."
};
static const char *const nf_g_sq[9] = {
	"#########", "#.......#", "#.......#", "#.......#", "#.......#",
	"#.......#", "#.......#", "#.......#", "#########"
};

/* toolbar entries, left to right as on the PSP */
enum { NF_FILE, NF_BACK, NF_FWD, NF_RELOAD, NF_HOME, NF_FAV, NF_HIST,
       NF_SEARCH, NF_VIEW, NF_TOOLS, NF_HELP, NF_N };

static const char *const nf_label[NF_N] = {
	"File", "Back", "Forward", "Reload", "Home Page", "Bookmarks",
	"History", "Search", "View", "Tools", "Help"
};
/* icon centres (x) measured from the real screen */
static const short nf_icon_x[NF_N] = { 25, 86, 119, 151, 212, 244, 276, 307, 367, 399, 430 };

static void nf_draw_glyph(struct graphics_device *dev, const char *const *rows,
			  int w, int h, int x, int y, int s, long c1, long c2)
{
	int j, i, k;
	for (j = 0; j < h; j++) {
		const char *r = rows[j];
		for (i = 0; i < w; ) {
			char ch = r[i];
			if (ch != '#' && ch != 'o') { i++; continue; }
			k = i;
			while (k < w && r[k] == ch) k++;
			drv->fill_area(dev, x + i * s, y + j * s, x + k * s, y + (j + 1) * s, ch == '#' ? c1 : c2);
			i = k;
		}
	}
}

/* ------------------------------------------------------------------ */
/* firmware icons: blended once over the bar colour into native bitmaps */

#define NF_ICON_CACHE 128
static struct {
	short slot, bg;
	struct bitmap bm;
} nf_icache[NF_ICON_CACHE];
static int nf_icache_n = 0;

static void nf_icons_forget(void)
{
	int i;
	for (i = 0; i < nf_icache_n; i++) mem_free(nf_icache[i].bm.data);
	nf_icache_n = 0;
}

/* Returns the cache index of icon `slot` blended over colour C_* `bg`,
 * building it first when needed; -1 when the icon is not available.  Each
 * palette entry is blended and converted to the native pixel format at most
 * once (on first use), so a 32x32 icon costs a handful of colour conversions
 * plus table lookups instead of one conversion per pixel. */
static int nf_icon_build(int slot, int bg)
{
	const struct nf_pix *px = psp_nf_icons_get(slot);
	struct bitmap *bm;
	unsigned long tab[256];
	unsigned char have[256];
	int xx, yy, ps, i, br, bgc, bb;
	if (!px) return -1;
	for (i = 0; i < nf_icache_n; i++)
		if (nf_icache[i].slot == slot && nf_icache[i].bg == bg) return i;
	if (nf_icache_n >= NF_ICON_CACHE) return -1;
	bm = &nf_icache[nf_icache_n].bm;
	br = (nf_rgb[bg] >> 16) & 255; bgc = (nf_rgb[bg] >> 8) & 255; bb = nf_rgb[bg] & 255;
	bm->x = px->w;
	bm->y = px->h;
	if (drv->get_empty_bitmap(bm)) return -1;
	ps = PSPVIRT_PIXELSIZE;	/* bytes per pixel of get_empty_bitmap's buffer (depth & 7 is not that) */
	memset(have, 0, sizeof have);
	for (yy = 0; yy < px->h; yy++) {
		unsigned char *row = (unsigned char *)bm->data + (size_t)yy * bm->skip;
		const unsigned char *src = px->idx + (size_t)yy * px->w;
		for (xx = 0; xx < px->w; xx++) {
			int k = src[xx];
			if (!have[k]) {
				const unsigned char *c = px->pal + k * 4;
				int a = c[3];
				int r = (c[0] * a + br * (255 - a) + 127) / 255;
				int g = (c[1] * a + bgc * (255 - a) + 127) / 255;
				int b = (c[2] * a + bb * (255 - a) + 127) / 255;
				tab[k] = (unsigned long)dip_get_color_sRGB((r << 16) | (g << 8) | b);
				have[k] = 1;
			}
			memcpy(row + xx * ps, &tab[k], ps);
		}
	}
	drv->register_bitmap(bm);
	nf_icache[nf_icache_n].slot = (short)slot;
	nf_icache[nf_icache_n].bg = (short)bg;
	return nf_icache_n++;
}

/* Draws icon `slot` with its top left at x, y over colour C_* `bg`.
 * Returns 0 when the icon is not available (caller draws its own). */
static int nf_icon_draw(struct graphics_device *dev, int slot, int x, int y, int bg)
{
	int i = nf_icon_build(slot, bg);
	if (i < 0) return 0;
	drv->draw_bitmap(dev, &nf_icache[i].bm, x, y);
	return 1;
}

/* Builds every icon / background pair the tool bar and the button hints use
 * while the browser starts, so nothing is converted while the user is already
 * moving around the UI. */
static void nf_icons_warm(void)
{
	static const unsigned char plain[] = { NI_FILE, NI_BACK, NI_FWD, NI_RELOAD, NI_STOP, NI_HOME,
		NI_FAV, NI_HIST, NI_SEARCH, NI_VIEW, NI_TOOLS, NI_HELP };
	static const unsigned char focus[] = { NI_FILE_F, NI_BACK_F, NI_FWD_F, NI_RELOAD_F, NI_STOP_F,
		NI_HOME_F, NI_FAV_F, NI_HIST_F, NI_SEARCH_F, NI_VIEW_F, NI_TOOLS_F };
	static const unsigned char dim[] = { NI_BACK_D, NI_BACK_FD, NI_FWD_D, NI_FWD_FD, NI_FAV_D, NI_FAV_FD,
		NI_HIST_D, NI_HIST_FD, NI_SEARCH_D, NI_SEARCH_FD, NI_HELP_D };
	static const unsigned char hint[] = { NI_B_CROSS, NI_B_CIRCLE, NI_B_SQUARE, NI_B_TRIANGLE };
	unsigned i;
	if (!psp_nf_icons_get(NI_BACK)) return;
	for (i = 0; i < sizeof plain; i++) nf_icon_build(plain[i], C_BOT);
	for (i = 0; i < sizeof focus; i++) nf_icon_build(focus[i], C_BAR_LO);
	for (i = 0; i < sizeof dim; i++) nf_icon_build(dim[i], C_DARK2);
	for (i = 0; i < sizeof hint; i++) nf_icon_build(hint[i], C_DARK);
}

static int nf_icon_w(int slot)
{
	const struct nf_pix *px = psp_nf_icons_get(slot);
	return px ? px->w : 0;
}

static void nf_disc(struct graphics_device *dev, int cx, int cy, int r, long col)
{
	int y;
	for (y = -r; y <= r; y++) {
		int x = 0;
		while ((x + 1) * (x + 1) + y * y <= r * r + r) x++;
		drv->fill_area(dev, cx - x, cy + y, cx + x + 1, cy + y + 1, col);
	}
}

static void nf_round_rect(struct graphics_device *dev, int x1, int y1, int x2, int y2, long col)
{
	drv->fill_area(dev, x1 + 2, y1, x2 - 2, y2, col);
	drv->fill_area(dev, x1, y1 + 2, x2, y2 - 2, col);
	drv->fill_area(dev, x1 + 1, y1 + 1, x2 - 1, y2 - 1, col);
}

static int nf_text(struct graphics_device *dev, struct style *st, int x, int y, int maxx, unsigned char *s)
{
	struct rect r;
	int w = 0;
	if (!st || !s || !*s || maxx <= x) return 0;
	restrict_clip_area(dev, &r, x, y, maxx, y + st->height);
	g_print_text(drv, dev, x, y, st, s, &w);
	drv->set_clip_area(dev, &r);
	return w;
}

static int nf_tw(int style, unsigned char *s)
{
	return nf_st[style] && s ? g_text_width(nf_st[style], s) : 0;
}

/* vertically centred text in a row [y, y+h) */
static int nf_text_row(struct graphics_device *dev, int style, int x, int y, int h, int maxx, unsigned char *s)
{
	if (!nf_st[style]) return 0;
	return nf_text(dev, nf_st[style], x, y + (h - nf_st[style]->height) / 2, maxx, s);
}

static void nf_spinner(struct graphics_device *dev, int cx, int cy, int phase)
{
	static const signed char dx[8] = { 0, 3, 4, 3, 0, -3, -4, -3 };
	static const signed char dy[8] = { -4, -3, 0, 3, 4, 3, 0, -3 };
	int i;
	for (i = 0; i < 8; i++) {
		int age = (phase - i) & 7;
		long col = nf_dc[C_SPIN0 + (age > 3 ? 3 : age)];
		drv->fill_area(dev, cx + dx[i] - 1, cy + dy[i] - 1, cx + dx[i] + 1, cy + dy[i] + 1, col);
	}
}

/* ------------------------------------------------------------------ */
/* session state helpers                                               */

static struct status *nf_get_stat(struct session *ses)
{
	struct status *stat = NULL;
	struct f_data_c *fd;
	if (ses->rq) return &ses->rq->stat;
	fd = current_frame(ses);
	if (fd && fd->rq) stat = &fd->rq->stat;
	if (stat && stat->state == S_OK && fd->af) {
		struct additional_file *af;
		foreach(af, fd->af->af) if (af->rq && af->rq->stat.state >= 0) stat = &af->rq->stat;
	}
	return stat;
}

static int nf_is_loading(struct session *ses)
{
	struct status *stat = nf_get_stat(ses);
	return stat && (stat->state >= 0 || stat->state == S_WAIT_REDIR);
}

/* percentage 0..100, or -1 when unknown */
static int nf_progress(struct session *ses)
{
	struct status *stat = nf_get_stat(ses);
	if (stat && stat->prg && stat->prg->size > 0) {
		int p = (int)((longlong)stat->prg->pos * 100 / stat->prg->size);
		if (p < 0) p = 0;
		if (p > 100) p = 100;
		return p;
	}
	return -1;
}

/* allocated copy of the address of the shown page, or NULL */
static unsigned char *nf_cur_url(struct session *ses)
{
	unsigned char *u, *p;
	if (ses->rq && ses->rq->url) u = stracpy(ses->rq->url);
	else if (!list_empty(ses->history)) u = stracpy(cur_loc(ses)->url);
	else return NULL;
	if (!u) return NULL;
	if ((p = strchr(u, POST_CHAR))) *p = 0;
	return u;
}

static int nf_is_https(unsigned char *u)
{
	return u && (u[0] | 0x20) == 'h' && (u[1] | 0x20) == 't' && (u[2] | 0x20) == 't' &&
		(u[3] | 0x20) == 'p' && (u[4] | 0x20) == 's' && u[5] == ':';
}

static int nf_can_back(struct session *ses)
{
	if (ses->rq) return 1;
	return !(list_empty(ses->history) || ses->history.next == ses->history.prev);
}

static unsigned char *nf_page_title(struct session *ses)
{
	struct f_data_c *fd = ses->rq ? NULL : current_frame(ses);
	if (fd && fd->f_data && fd->f_data->title && fd->f_data->title[0]) return fd->f_data->title;
	return NULL;
}

/* ------------------------------------------------------------------ */
/* forward history                                                     */

#define NF_FWD_MAX 16
static unsigned char *nf_fwd[NF_FWD_MAX];
static int nf_fwd_n = 0;
static int nf_in_forward = 0;

void psp_nf_forward_clear(void)
{
	while (nf_fwd_n > 0) mem_free(nf_fwd[--nf_fwd_n]);
}

int psp_nf_forwarding(void) { return nf_in_forward; }

void psp_nf_forward_push(struct session *ses)
{
	unsigned char *u;
	if (list_empty(ses->history)) return;
	u = stracpy(cur_loc(ses)->url);
	if (!u) return;
	if (strchr(u, POST_CHAR)) { mem_free(u); return; }
	if (nf_fwd_n >= NF_FWD_MAX) {
		mem_free(nf_fwd[0]);
		memmove(nf_fwd, nf_fwd + 1, (NF_FWD_MAX - 1) * sizeof(nf_fwd[0]));
		nf_fwd_n--;
	}
	nf_fwd[nf_fwd_n++] = u;
}

static void nf_forward(struct session *ses)
{
	unsigned char *u;
	if (nf_fwd_n <= 0) return;
	u = nf_fwd[--nf_fwd_n];
	nf_in_forward = 1;
	goto_url(ses, u);
	nf_in_forward = 0;
	mem_free(u);
}

/* ------------------------------------------------------------------ */
/* normal-view title row and status row                                */

static void nf_bar_bg(struct graphics_device *dev, int x1, int y1, int x2, int y2, int c)
{
	drv->fill_area(dev, x1, y1, x2, y2, nf_dc[c]);
}

/* the title row, used both in normal view and above the address row */
static void nf_draw_title_row(struct terminal *term, struct session *ses, int loading)
{
	struct graphics_device *dev = term->dev;
	int W = term->x, right = W - 6;
	unsigned char *url = nf_cur_url(ses), *title = nf_page_title(ses);
	nf_bar_bg(dev, 0, 0, W, NF_TITLE_H - 1, C_BAR);
	drv->draw_hline(dev, 0, 0, W, nf_dc[C_BAR_HI]);
	drv->draw_hline(dev, 0, NF_TITLE_H - 1, W, nf_dc[C_BAR_LO]);
	nf_draw_glyph(dev, nf_g_globe, 12, 12, 4, (NF_TITLE_H - 12) / 2, 1, nf_dc[C_GLOBE], nf_dc[C_GLOBE]);
	if (loading) {
		nf_spinner(dev, W - 12, NF_TITLE_H / 2, nf_phase);
		right = W - 24;
	}
	if (nf_is_https(url)) {
		right -= 10;
		nf_draw_glyph(dev, nf_g_lock, 8, 10, right, (NF_TITLE_H - 10) / 2, 1, nf_dc[C_LOCK], nf_dc[C_LOCK]);
		right -= 4;
	}
	if (!title) title = url ? url : S("");
	nf_text_row(dev, ST_TITLE, 22, 0, NF_TITLE_H - 1, right, title);
	if (url) mem_free(url);
}

void psp_nf_draw_top_bar(struct terminal *term, struct session *ses)
{
	if (!psp_nf_top_h() || !nf_st[ST_TITLE]) return;
	nf_colors_ready();
	nf_draw_title_row(term, ses, nf_is_loading(ses));
}

void psp_nf_draw_bottom_bar(struct terminal *term, struct session *ses)
{
	struct graphics_device *dev = term->dev;
	int h = psp_nf_bottom_h();
	int W = term->x;
	int y, limit, loading, pct;
	unsigned int mem = 0;
	unsigned char buf[32];
	if (!h || !nf_st[ST_STATUS]) return;
	nf_colors_ready();
	y = term->y - h;
	loading = nf_is_loading(ses);
	nf_bar_bg(dev, 0, y + 1, W, term->y, C_BOT);
	drv->draw_hline(dev, 0, y, W, nf_dc[C_BAR_HI]);
	limit = W - 4;
	if (psp_memory_get_available(&mem) && mem) {
		int w;
		snprintf((char *)buf, sizeof buf, "%u.%u MB", mem >> 20, ((mem & 0xfffff) * 10) >> 20);
		w = nf_tw(ST_STATUS, buf);
		nf_text_row(dev, ST_STATUS, limit - w, y + 1, h - 1, limit, buf);
		limit -= w + 8;
	}
	if (loading) {
		int pw = 80, ph = 6, px = limit - pw, py = y + (h - ph) / 2 + 1;
		pct = nf_progress(ses);
		drv->fill_area(dev, px - 1, py - 1, px + pw + 1, py + ph + 1, nf_dc[C_BAR_LO]);
		drv->fill_area(dev, px, py, px + pw, py + ph, nf_dc[C_TRACK]);
		if (pct >= 0) {
			drv->fill_area(dev, px, py, px + pw * pct / 100, py + ph, nf_dc[C_FILL]);
		} else {
			int bw = 20, bx = (nf_phase * 5) % (pw + bw) - bw;
			int x1 = px + bx, x2 = px + bx + bw;
			if (x1 < px) x1 = px;
			if (x2 > px + pw) x2 = px + pw;
			if (x2 > x1) drv->fill_area(dev, x1, py, x2, py + ph, nf_dc[C_FILL]);
		}
		limit = px - 8;
	}
	nf_text_row(dev, ST_STATUS, 4, y + 1, h - 1, limit, ses->st ? ses->st : S(""));
}

static void nf_draw_both(struct terminal *term, void *data)
{
	struct session *ses = data;
	psp_nf_draw_top_bar(term, ses);
	psp_nf_draw_bottom_bar(term, ses);
}

static void nf_relayout(struct session *ses)
{
	struct event ev;
	ev.ev = EV_RESIZE;
	ev.x = ses->term->x;
	ev.y = ses->term->y;
	ev.b = 0;
	if (ses->st_old) { mem_free(ses->st_old); ses->st_old = NULL; }
	ses->win->handler(ses->win, &ev, 0);
}

static void nf_set_fullscreen(struct session *ses, int on)
{
	if (nf_fullscreen == on) return;
	nf_fullscreen = on;
	nf_relayout(ses);
}

/* busy icon / progress animation */
static void nf_tick(void *data)
{
	struct session *ses;
	int busy = 0;
	(void)data;
	foreach(ses, sessions) {
		if (ses->term && ses->term->dev && ses->win) {
			if (nf_is_loading(ses)) {
				busy = 1;
				nf_phase++;
			}
			/* Repaint the bars on every tick (not only while loading): page
			 * redraws can paint over them without redrawing them. */
			if (psp_nf_page_has_focus()) draw_to_window(ses->win, nf_draw_both, ses);
		}
	}
	install_timer(busy ? 120 : 400, nf_tick, NULL);
}

void psp_nf_timer_init(void)
{
	install_timer(400, nf_tick, NULL);
}

/* ------------------------------------------------------------------ */
/* Links internals used by the actions                                 */

extern void flush_caches(struct terminal *, void *, void *);
extern void send_download(struct terminal *, void *, struct session *);
extern void send_download_image(struct terminal *, void *, struct session *);
extern void search_for(struct session *, unsigned char *);
extern void cleanup_cookies(void);
extern void init_cookies(void);
extern void cleanup_auth(void);
extern int accept_cookies;
extern int ses_abort_1st_state_loading(struct session *);
extern void add_bookmark(unsigned char *, unsigned char *, int);

/* Mirror of struct bookmark_list in bookmarks.c (it is private there). */
struct nf_bm {
	struct nf_bm *next, *prev;
	unsigned char type;
	int depth;
	void *fotr;
	unsigned char *title;
	unsigned char *url;
};

/* ------------------------------------------------------------------ */
/* shared state                                                        */

enum {	/* pop-up menu / list kinds */
	K_NONE, K_FILE, K_VIEW, K_TOOLS, K_SEARCH, K_TEXTSIZE, K_ENCODING,
	K_DISPMODE, K_BM, K_HIST, K_BMOPT, K_HISTOPT
};

enum {	/* actions */
	A_NONE, A_ADDR, A_SAVE_LINK, A_SAVE_IMG, A_PAGEINFO, A_CERT, A_CLOSEBR,
	A_CLOSEBR_Y, A_TEXTSIZE, A_ENCODING, A_DISPMODE, A_SETTINGS, A_DEL_COOKIES,
	A_DEL_COOKIES_Y, A_DEL_CACHE, A_DEL_CACHE_Y, A_DEL_AUTH, A_DEL_AUTH_Y,
	A_DEL_INPUT, A_DEL_INPUT_Y, A_CONNSTAT, A_SEARCHWEB, A_FIND, A_FINDNEXT,
	A_BM_ADD, A_BM_DEL, A_HIST_BM, A_SAVE_PAGE, A_SAVE_FMT, A_DOWNLOADS, A_SIZE_BASE = 100, A_ENC_BASE = 200,
	A_MODE_BASE = 300
};

enum { EK_ADDR, EK_SEARCH, EK_FIND };

static struct session *nf_ses;
static struct window *nf_win_top, *nf_win_bar, *nf_win_pop, *nf_win_lst,
	*nf_win_msg, *nf_win_help, *nf_win_set;

static struct {		/* tool bar + address entry */
	int icon, addr_focus;
	int editing, ekind, fresh;
	unsigned char ebuf[400];
	int elen, ecur;
} nfb;

#define NF_POPMAX 48
static struct {		/* pop-up menu */
	int kind, n, sel, top, rows;
	int x, y, w, h;
	char buf[NF_POPMAX][44];
	unsigned char en[NF_POPMAX];
	short id[NF_POPMAX];
} nfp;

static struct {		/* bookmark / history list */
	int kind, n, sel, top;
	unsigned char **txt, **url;
	int *depth;
	unsigned char *skip;
	int own;
} nfl;

static struct {		/* message box */
	int yesno, sel, act, nl;
	unsigned char line[5][110];
	int x, y, w, h;
} nfm;

static int nfs_sel;	/* settings: selected row */

static void nf_top_func(struct window *, struct event *, int);
static void nf_bar_func(struct window *, struct event *, int);
static void nf_pop_func(struct window *, struct event *, int);
static void nf_lst_func(struct window *, struct event *, int);
static void nf_msg_func(struct window *, struct event *, int);
static void nf_help_func(struct window *, struct event *, int);
static void nf_set_func(struct window *, struct event *, int);

void downloads_menu(struct terminal *, void *, struct session *);
static void nf_do(int act);
static void nf_pop_open(int kind);
static void nf_list_open(int kind);
static void nf_msg_show(int yesno, int act, const char *text);

static int nf_is_ours(struct window *w)
{
	void (*h)(struct window *, struct event *, int) = w->handler;
	return h == nf_top_func || h == nf_bar_func || h == nf_pop_func || h == nf_lst_func ||
	       h == nf_msg_func || h == nf_help_func || h == nf_set_func;
}

static struct window *nf_top_window(struct terminal *term)
{
	return (struct window *)term->windows.next;
}

static struct window *nf_add(struct terminal *term, void (*h)(struct window *, struct event *, int))
{
	add_window(term, h, NULL);
	return nf_top_window(term);
}

static void nf_forget(void)
{
	struct terminal *term = nf_ses ? nf_ses->term : NULL;
	struct window *w;
	int ok;
	/* Clear the pointers that no longer name a live window. */
#define CHK(p) do { ok = 0; if (p && term) for (w = nf_top_window(term); (void *)w != (void *)&term->windows; w = w->next) if (w == p) { ok = 1; break; } if (!ok) p = NULL; } while (0)
	CHK(nf_win_top); CHK(nf_win_bar); CHK(nf_win_pop); CHK(nf_win_lst);
	CHK(nf_win_msg); CHK(nf_win_help); CHK(nf_win_set);
#undef CHK
}

static void nf_close_all(void)
{
	struct terminal *term = nf_ses ? nf_ses->term : NULL;
	struct window *w;
	int again;
	if (!term) return;
	do {
		again = 0;
		for (w = nf_top_window(term); (void *)w != (void *)&term->windows; w = w->next) {
			if (nf_is_ours(w)) {
				delete_window(w);
				again = 1;
				break;
			}
		}
	} while (again);
	nf_win_top = nf_win_bar = nf_win_pop = nf_win_lst = nf_win_msg = nf_win_help = nf_win_set = NULL;
	nfb.editing = 0;
}

static void nf_close_win(struct window **slot)
{
	struct window *w = *slot;
	*slot = NULL;
	if (w) delete_window(w);
	nf_forget();
}

/* ------------------------------------------------------------------ */
/* drawing: address row and icon row                                   */

static const char *nf_elabel(void)
{
	if (nfb.editing && nfb.ekind == EK_SEARCH) return "Search";
	if (nfb.editing && nfb.ekind == EK_FIND) return "Find";
	return "Address";
}

static void nf_top_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	struct session *ses = nf_ses;
	int W = term->x, y = NF_TITLE_H, x1 = 70, x2 = W - 12, y1 = y + 4, y2 = y + NF_ADDR_H - 4;
	int style, avail, off = 0;
	unsigned char *url = NULL, *txt;
	(void)data;
	if (!ses || !nf_st[ST_TITLE]) return;
	nf_colors_ready();
	nf_draw_title_row(term, ses, nf_is_loading(ses));
	nf_bar_bg(dev, 0, y, W, y + NF_ADDR_H, C_BAR);
	drv->draw_hline(dev, 0, y + NF_ADDR_H - 1, W, nf_dc[C_BAR_LO]);
	nf_text_row(dev, ST_TITLE, 12, y, NF_ADDR_H, x1 - 2, S(nf_elabel()));
	if (nfb.addr_focus && !nfb.editing) {
		nf_round_rect(dev, x1 - 2, y1 - 2, x2 + 2, y2 + 2, nf_dc[C_WHITE]);
	}
	nf_round_rect(dev, x1, y1, x2, y2, nf_dc[nfb.editing ? C_PILL_ACT : C_PILL]);
	style = nfb.editing ? ST_PILL_ACT : ST_PILL;
	if (nfb.editing) txt = nfb.ebuf;
	else { url = nf_cur_url(ses); txt = url ? url : S(""); }
	avail = x2 - x1 - 10;
	if (nfb.editing) {
		/* keep the end of a long entry visible */
		while (txt[off] && nf_tw(style, txt + off) > avail - 2) off++;
	}
	nf_text_row(dev, style, x1 + 5, y1, y2 - y1, x2 - 3, txt + off);
	if (nfb.editing) {
		unsigned char tmp[400];
		int n = nfb.ecur - off, cx;
		if (n < 0) n = 0;
		memcpy(tmp, txt + off, n);
		tmp[n] = 0;
		cx = x1 + 5 + nf_tw(style, tmp);
		drv->fill_area(dev, cx, y1 + 2, cx + 1, y2 - 2, nf_dc[C_INK]);
	}
	if (url) mem_free(url);
}

static int nf_item_enabled(struct session *ses, int i)
{
	switch (i) {
		case NF_BACK: return nf_can_back(ses);
		case NF_FWD: return nf_fwd_n > 0;
	}
	return 1;
}

static void nf_draw_icon(struct graphics_device *dev, int i, int cx, int cy, int foc, int en, int dim, int loading)
{
	long c1, c2;
	const char *const *g = NULL;
	{
		int s = -1, glow = 1;
		int f = foc && !dim, d = !en;
		switch (i) {
			case NF_FILE: s = f ? NI_FILE_F : NI_FILE; break;
			case NF_BACK: s = d ? (f ? NI_BACK_FD : NI_BACK_D) : (f ? NI_BACK_F : NI_BACK); break;
			case NF_FWD: s = d ? (f ? NI_FWD_FD : NI_FWD_D) : (f ? NI_FWD_F : NI_FWD); break;
			case NF_RELOAD:
				if (loading) s = f ? NI_STOP_F : NI_STOP;
				else s = f ? NI_RELOAD_F : NI_RELOAD;
				break;
			case NF_HOME: s = f ? NI_HOME_F : NI_HOME; break;
			case NF_FAV: s = d ? (f ? NI_FAV_FD : NI_FAV_D) : (f ? NI_FAV_F : NI_FAV); break;
			case NF_HIST: s = d ? (f ? NI_HIST_FD : NI_HIST_D) : (f ? NI_HIST_F : NI_HIST); break;
			case NF_SEARCH: s = d ? (f ? NI_SEARCH_FD : NI_SEARCH_D) : (f ? NI_SEARCH_F : NI_SEARCH); break;
			case NF_VIEW: s = f ? NI_VIEW_F : NI_VIEW; break;
			case NF_TOOLS: s = f ? NI_TOOLS_F : NI_TOOLS; break;
			case NF_HELP: s = d ? NI_HELP_D : NI_HELP; glow = 0; break;
		}
		if (s >= 0 && psp_nf_icons_get(s)) {
			int w = nf_icon_w(s), h = psp_nf_icons_get(s)->h;
			if (f && !glow) nf_round_rect(dev, cx - 16, cy - 16, cx + 16, cy + 16, nf_dc[C_BAR_LO]);
			if (nf_icon_draw(dev, s, cx - w / 2, cy - h / 2, dim ? C_DARK2 : (f && !glow ? C_BAR_LO : C_BOT))) return;
		}
	}
	if (dim) c1 = nf_dc[C_ICON_DIS];
	else if (!en) c1 = nf_dc[C_ICON_DIS];
	else c1 = nf_dc[foc ? C_ICON_FOC : C_ICON];
	c2 = nf_dc[dim ? C_DARK2 : C_BOT];
	if (foc && !dim) nf_round_rect(dev, cx - 16, cy - 16, cx + 16, cy + 16, nf_dc[C_BAR_LO]);
	if (i == NF_BACK || i == NF_FWD) {
		nf_disc(dev, cx, cy, 11, dim || !en ? nf_dc[C_ICON_DIS] : nf_dc[foc ? C_ICON_FOC : C_DISC]);
		nf_draw_glyph(dev, i == NF_BACK ? nf_g_larr : nf_g_rarr, 8, 8, cx - 8, cy - 8, 2,
			      (dim || !en) ? c2 : nf_dc[C_DISC_ARROW], nf_dc[C_DISC_ARROW]);
		return;
	}
	switch (i) {
		case NF_FILE: g = nf_g_file; break;
		case NF_RELOAD: g = loading ? nf_g_stop : nf_g_reload; break;
		case NF_HOME: g = nf_g_home; break;
		case NF_FAV: g = nf_g_heart; break;
		case NF_HIST: g = nf_g_hist; c2 = c1; break;
		case NF_SEARCH: g = nf_g_search; break;
		case NF_VIEW: g = nf_g_view; break;
		case NF_TOOLS: g = nf_g_tools; break;
		case NF_HELP: g = nf_g_help; break;
	}
	if (g) nf_draw_glyph(dev, g, 12, 12, cx - 12, cy - 12, 2, c1, c2);
}

static void nf_draw_icons(struct terminal *term, int y0, int sel, int dim)
{
	struct graphics_device *dev = term->dev;
	int i, W = term->x, loading = nf_ses ? nf_is_loading(nf_ses) : 0;
	nf_bar_bg(dev, 0, y0, W, y0 + NF_ICON_H, dim ? C_DARK2 : C_BOT);
	for (i = 0; i < NF_N; i++)
		nf_draw_icon(dev, i, nf_icon_x[i], y0 + NF_ICON_H / 2, i == sel, nf_ses ? nf_item_enabled(nf_ses, i) : 1, dim, loading);
}

static void nf_bar_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	int W = term->x, H = term->y, y0 = H - NF_BAR_H;
	unsigned char *cap;
	int tw;
	(void)data;
	if (!nf_ses || !nf_st[ST_CAP]) return;
	nf_colors_ready();
	nf_bar_bg(dev, 0, y0, W, y0 + NF_CAP_H, C_BOT);
	drv->draw_hline(dev, 0, y0, W, nf_dc[C_BAR_HI]);
	cap = S(nfb.addr_focus ? "Address" : nf_label[nfb.icon]);
	if (nfb.addr_focus && nfb.editing) cap = S(nf_elabel());
	tw = nf_tw(ST_CAP, cap);
	nf_text_row(dev, ST_CAP, (W - tw) / 2, y0, NF_CAP_H, W, cap);
	nf_draw_icons(term, y0 + NF_CAP_H, nfb.addr_focus ? -1 : nfb.icon, 0);
}

/* ------------------------------------------------------------------ */
/* the tool bar windows                                                */

static void nf_redraw_top(void)
{
	if (nf_win_top) draw_to_window(nf_win_top, nf_top_draw, NULL);
}

static void nf_redraw_bar(void)
{
	if (nf_win_bar) draw_to_window(nf_win_bar, nf_bar_draw, NULL);
}

static void nf_top_func(struct window *win, struct event *ev, int fwd)
{
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, 0, 0, win->term->x, NF_TITLE_H + NF_ADDR_H);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_top_draw, NULL);
			break;
		default:
			break;
	}
}

static void nf_edit_begin(int kind)
{
	nfb.editing = 1;
	nfb.ekind = kind;
	nfb.addr_focus = 1;
	nfb.fresh = 0;
	nfb.elen = nfb.ecur = 0;
	nfb.ebuf[0] = 0;
	if (kind == EK_ADDR) {
		unsigned char *u = nf_cur_url(nf_ses);
		if (u) {
			strncpy((char *)nfb.ebuf, (char *)u, sizeof(nfb.ebuf) - 1);
			nfb.ebuf[sizeof(nfb.ebuf) - 1] = 0;
			mem_free(u);
		}
		nfb.elen = nfb.ecur = (int)strlen((char *)nfb.ebuf);
		nfb.fresh = 1;
	}
	nf_redraw_top();
	nf_redraw_bar();
}

static void nf_edit_commit(void)
{
	unsigned char text[400];
	struct session *ses = nf_ses;
	int kind = nfb.ekind;
	strncpy((char *)text, (char *)nfb.ebuf, sizeof(text) - 1);
	text[sizeof(text) - 1] = 0;
	nf_close_all();
	if (!text[0]) return;
	if (kind == EK_ADDR) {
		goto_url(ses, text);
	} else if (kind == EK_SEARCH) {
		static const char base[] = "https://lite.duckduckgo.com/lite/?q=";
		unsigned char *url, *p, *t;
		url = mem_alloc(sizeof base + strlen((char *)text) * 3 + 1);
		strcpy((char *)url, base);
		p = url + strlen((char *)url);
		for (t = text; *t; t++) {
			unsigned char c = *t;
			if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
			    c == '-' || c == '_' || c == '.' || c == '~') *p++ = c;
			else if (c == ' ') *p++ = '+';
			else { snprintf((char *)p, 4, "%%%02X", c); p += 3; }
		}
		*p = 0;
		goto_url(ses, url);
		mem_free(url);
	} else {
		search_for(ses, text);
	}
}

static void nf_edit_key(int key)
{
	if (key == KBD_ENTER) { nf_edit_commit(); return; }
	if (key == KBD_ESC || key == PSP_NF_KEY_TOOLBOX) {
		nfb.editing = 0;
		nf_redraw_top();
		nf_redraw_bar();
		return;
	}
	if (key == KBD_LEFT) { if (nfb.ecur > 0) nfb.ecur--; nfb.fresh = 0; }
	else if (key == KBD_RIGHT) { if (nfb.ecur < nfb.elen) nfb.ecur++; nfb.fresh = 0; }
	else if (key == KBD_HOME) { nfb.ecur = 0; nfb.fresh = 0; }
	else if (key == KBD_END) { nfb.ecur = nfb.elen; nfb.fresh = 0; }
	else if (key == KBD_BS || key == KBD_DEL) {
		if (nfb.fresh) { nfb.elen = nfb.ecur = 0; nfb.ebuf[0] = 0; nfb.fresh = 0; }
		else if (key == KBD_BS && nfb.ecur > 0) {
			memmove(nfb.ebuf + nfb.ecur - 1, nfb.ebuf + nfb.ecur, nfb.elen - nfb.ecur + 1);
			nfb.ecur--; nfb.elen--;
		} else if (key == KBD_DEL && nfb.ecur < nfb.elen) {
			memmove(nfb.ebuf + nfb.ecur, nfb.ebuf + nfb.ecur + 1, nfb.elen - nfb.ecur);
			nfb.elen--;
		}
	} else if (key >= 0x20 && key < 0x7f) {
		if (nfb.fresh) { nfb.elen = nfb.ecur = 0; nfb.ebuf[0] = 0; nfb.fresh = 0; }
		if (nfb.elen < (int)sizeof(nfb.ebuf) - 2) {
			memmove(nfb.ebuf + nfb.ecur + 1, nfb.ebuf + nfb.ecur, nfb.elen - nfb.ecur + 1);
			nfb.ebuf[nfb.ecur++] = (unsigned char)key;
			nfb.elen++;
		}
	} else return;
	nf_redraw_top();
}

static void nf_bar_activate(void)
{
	struct session *ses = nf_ses;
	struct terminal *term = ses->term;
	switch (nfb.icon) {
		case NF_FILE: nf_pop_open(K_FILE); break;
		case NF_BACK:
			if (!nf_can_back(ses)) break;
			nf_close_all(); go_back(ses); break;
		case NF_FWD:
			if (nf_fwd_n <= 0) break;
			nf_close_all(); nf_forward(ses); break;
		case NF_RELOAD:
			nf_close_all();
			if (nf_is_loading(ses)) { abort_all_connections(); ses_abort_1st_state_loading(ses); }
			else reload(ses, -1);
			break;
		case NF_HOME: nf_close_all(); goto_url(ses, S(HOMEPAGE_URL)); break;
		case NF_FAV: nf_list_open(K_BM); break;
		case NF_HIST: nf_list_open(K_HIST); break;
		case NF_SEARCH: nf_pop_open(K_SEARCH); break;
		case NF_VIEW: nf_pop_open(K_VIEW); break;
		case NF_TOOLS: nf_pop_open(K_TOOLS); break;
		case NF_HELP:
			nf_win_help = nf_add(term, nf_help_func);
			break;
	}
}

static void nf_bar_func(struct window *win, struct event *ev, int fwd)
{
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, 0, win->term->y - NF_BAR_H, win->term->x, win->term->y);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_bar_draw, NULL);
			break;
		case EV_KBD:
			if (nfb.editing) { nf_edit_key(ev->x); break; }
			switch (ev->x) {
				case KBD_LEFT:
					nfb.addr_focus = 0;
					nfb.icon = (nfb.icon + NF_N - 1) % NF_N;
					break;
				case KBD_RIGHT:
					nfb.addr_focus = 0;
					nfb.icon = (nfb.icon + 1) % NF_N;
					break;
				case KBD_UP: nfb.addr_focus = 1; break;
				case KBD_DOWN: nfb.addr_focus = 0; break;
				case KBD_ENTER:
					if (nfb.addr_focus) { nf_edit_begin(EK_ADDR); return; }
					nf_bar_activate();
					return;
				case KBD_ESC:
				case PSP_NF_KEY_TOOLBOX:
					nf_close_all();
					return;
				default:
					return;
			}
			nf_redraw_top();
			nf_redraw_bar();
			break;
		default:
			break;
	}
}

void psp_nf_toolbox_open(struct session *ses)
{
	struct terminal *term;
	if (!ses || !ses->term || !F) return;
	term = ses->term;
	nf_ses = ses;
	nf_forget();
	if (nf_win_bar) { nf_close_all(); return; }
	memset(&nfb, 0, sizeof nfb);
	nfb.icon = nf_can_back(ses) ? NF_BACK : NF_HOME;
	nf_win_top = nf_add(term, nf_top_func);
	nf_win_bar = nf_add(term, nf_bar_func);
}

/* ------------------------------------------------------------------ */
/* pop-up menus                                                        */

static void nf_pop_add(const char *text, int id, int en)
{
	if (nfp.n >= NF_POPMAX) return;
	snprintf(nfp.buf[nfp.n], sizeof nfp.buf[0], "%s", text);
	nfp.id[nfp.n] = (short)id;
	nfp.en[nfp.n] = (unsigned char)en;
	nfp.n++;
}

static int nf_link_info(struct session *ses, int *is_link, int *has_img)
{
	struct f_data_c *fd = current_frame(ses);
	struct link *l;
	*is_link = *has_img = 0;
	if (!fd || !fd->vs || !fd->f_data) return 0;
	if (fd->vs->current_link < 0 || fd->vs->current_link >= fd->f_data->nlinks) return 0;
	l = &fd->f_data->links[fd->vs->current_link];
	*is_link = (l->type == L_LINK) && (l->where || l->where_img);
	*has_img = (l->type == L_LINK || l->type == L_BUTTON) && l->where_img != NULL;
	return 1;
}

static const int nf_sizes[3] = { 14, 18, 24 };
static const char *const nf_size_names[3] = { "Small", "Normal", "Large" };

static void nf_pop_build(int kind)
{
	struct session *ses = nf_ses;
	unsigned char *u;
	int is_link, has_img, https, i;
	memset(&nfp, 0, sizeof nfp);
	nfp.kind = kind;
	switch (kind) {
		case K_FILE:
			nf_link_info(ses, &is_link, &has_img);
			u = nf_cur_url(ses);
			https = nf_is_https(u);
			if (u) mem_free(u);
			nf_pop_add("Address Entry", A_ADDR, 1);
			nf_pop_add("Save Page", A_SAVE_PAGE, 1);
			nf_pop_add("Save Formatted Page", A_SAVE_FMT, 1);
			nf_pop_add("Downloads", A_DOWNLOADS, 1);
			nf_pop_add("Save Link Target", A_SAVE_LINK, is_link);
			nf_pop_add("Save Image", A_SAVE_IMG, has_img);
			nf_pop_add("Page Information", A_PAGEINFO, 1);
			nf_pop_add("Display Certificate", A_CERT, https);
			nf_pop_add("Close Internet Browser", A_CLOSEBR, 1);
			break;
		case K_VIEW:
			nf_pop_add("Text Size", A_TEXTSIZE, 1);
			nf_pop_add("Encoding", A_ENCODING, 1);
			nf_pop_add("Display Mode", A_DISPMODE, 1);
			break;
		case K_TOOLS:
			nf_pop_add("Settings", A_SETTINGS, 1);
			nf_pop_add("Delete Cookies", A_DEL_COOKIES, 1);
			nf_pop_add("Delete Cache", A_DEL_CACHE, 1);
			nf_pop_add("Delete Authentication Information", A_DEL_AUTH, 1);
			nf_pop_add("Delete Input History", A_DEL_INPUT, 1);
			nf_pop_add("Display Connection Status", A_CONNSTAT, nf_is_loading(ses));
			break;
		case K_SEARCH:
			nf_pop_add("Search the Web", A_SEARCHWEB, 1);
			nf_pop_add("Find on Page", A_FIND, 1);
			nf_pop_add("Find Next", A_FINDNEXT, 1);
			break;
		case K_TEXTSIZE:
			for (i = 0; i < 3; i++) {
				char t[40];
				snprintf(t, sizeof t, "%s%s", ses->ds.font_size == nf_sizes[i] ? "> " : "   ", nf_size_names[i]);
				nf_pop_add(t, A_SIZE_BASE + i, 1);
				if (ses->ds.font_size == nf_sizes[i]) nfp.sel = i;
			}
			break;
		case K_ENCODING: {
			char t[44];
			snprintf(t, sizeof t, "%sAuto", !ses->ds.hard_assume ? "> " : "   ");
			nf_pop_add(t, A_ENC_BASE, 1);
			for (i = 0; i < N_CODEPAGES; i++) {
				unsigned char *nm;
				if (is_cp_special(i)) continue;
				nm = get_cp_name(i);
				if (!nm) continue;
				snprintf(t, sizeof t, "%s%s", (ses->ds.hard_assume && ses->ds.assume_cp == i) ? "> " : "   ", nm);
				nf_pop_add(t, A_ENC_BASE + 1 + i, 1);
				if (ses->ds.hard_assume && ses->ds.assume_cp == i) nfp.sel = nfp.n - 1;
			}
			break;
		}
		case K_DISPMODE:
			nf_pop_add(nf_fullscreen ? "   Normal" : "> Normal", A_MODE_BASE, 1);
			nf_pop_add(nf_fullscreen ? "> Full Screen" : "   Full Screen", A_MODE_BASE + 1, 1);
			nfp.sel = nf_fullscreen;
			break;
		case K_BMOPT:
			nf_pop_add("Add Current Page", A_BM_ADD, 1);
			nf_pop_add("Delete Bookmark", A_BM_DEL, nfl.n > 0 && !nfl.skip[nfl.sel]);
			break;
		case K_HISTOPT:
			nf_pop_add("Add to Bookmarks", A_HIST_BM, nfl.n > 0);
			break;
	}
}

static void nf_pop_geom(struct terminal *term)
{
	int W = term->x, H = term->y, i, w = 0, tw, avail, rows, yb;
	for (i = 0; i < nfp.n; i++) {
		tw = nf_tw(ST_MENU, S(nfp.buf[i]));
		if (tw > w) w = tw;
	}
	w += 28;
	if (w < 110) w = 110;
	yb = H - NF_BAR_H;
	if (nfp.kind == K_BMOPT || nfp.kind == K_HISTOPT) yb = H - NF_ICON_H;
	avail = yb - (NF_TITLE_H + NF_ADDR_H) - 4;
	rows = nfp.n;
	if (rows * NF_ROW_H > avail) rows = avail / NF_ROW_H;
	nfp.rows = rows;
	nfp.h = rows * NF_ROW_H + 4;
	{
		if (nfp.kind == K_FILE) nfp.x = 4;
		else if (nfp.kind == K_TOOLS) nfp.x = 134;
		else if (nfp.kind == K_SEARCH) nfp.x = nf_icon_x[NF_SEARCH] - w / 2;
		else nfp.x = W - w - 6;
		if (nfp.x + w > W - 4) nfp.x = W - 4 - w;
		if (nfp.x < 4) nfp.x = 4;
		nfp.y = yb - nfp.h;
	}
	nfp.w = w;
	if (nfp.sel < nfp.top) nfp.top = nfp.sel;
	if (nfp.sel >= nfp.top + nfp.rows) nfp.top = nfp.sel - nfp.rows + 1;
	if (nfp.top < 0) nfp.top = 0;
}

static void nf_pop_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	int i, x = nfp.x, y = nfp.y, w = nfp.w;
	(void)data;
	if (!nf_st[ST_MENU]) return;
	nf_colors_ready();
	nf_bar_bg(dev, x, y, x + w, y + nfp.h, C_PANEL);
	drv->draw_hline(dev, x, y, x + w, nf_dc[C_LINE]);
	drv->draw_hline(dev, x, y + nfp.h - 1, x + w, nf_dc[C_LINE]);
	for (i = 0; i < nfp.rows; i++) {
		int idx = nfp.top + i, ry = y + 2 + i * NF_ROW_H, sel = idx == nfp.sel, en;
		if (idx >= nfp.n) break;
		en = nfp.en[idx];
		if (sel) nf_bar_bg(dev, x + 1, ry, x + w - 1, ry + NF_ROW_H, C_SEL);
		nf_text_row(dev, sel ? (en ? ST_SEL : ST_SEL_DIS) : (en ? ST_MENU : ST_MENU_DIS),
			x + 10, ry, NF_ROW_H, x + w - 14, S(nfp.buf[idx]));
	}
	if (nfp.top > 0) drv->fill_area(dev, x + w - 10, y + 5, x + w - 5, y + 7, nf_dc[C_WHITE]);
	if (nfp.top + nfp.rows < nfp.n) drv->fill_area(dev, x + w - 10, y + nfp.h - 7, x + w - 5, y + nfp.h - 5, nf_dc[C_WHITE]);
}

static void nf_pop_move(int dir)
{
	int i = nfp.sel + dir;
	while (i >= 0 && i < nfp.n && !nfp.en[i]) i += dir;
	if (i < 0 || i >= nfp.n) return;
	nfp.sel = i;
	if (nfp.sel < nfp.top) nfp.top = nfp.sel;
	if (nfp.sel >= nfp.top + nfp.rows) nfp.top = nfp.sel - nfp.rows + 1;
}

static void nf_pop_func(struct window *win, struct event *ev, int fwd)
{
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			nf_pop_geom(win->term);
			set_window_pos(win, nfp.x, nfp.y, nfp.x + nfp.w, nfp.y + nfp.h);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_pop_draw, NULL);
			break;
		case EV_KBD:
			switch (ev->x) {
				case KBD_UP: nf_pop_move(-1); break;
				case KBD_DOWN: nf_pop_move(1); break;
				case KBD_ENTER: {
					int act = nfp.id[nfp.sel];
					if (!nfp.en[nfp.sel]) return;
					nf_close_win(&nf_win_pop);
					nf_do(act);
					return;
				}
				case KBD_ESC:
					nf_close_win(&nf_win_pop);
					return;
				case PSP_NF_KEY_TOOLBOX:
					nf_close_all();
					return;
				default:
					return;
			}
			draw_to_window(win, nf_pop_draw, NULL);
			break;
		default:
			break;
	}
}

static void nf_pop_open(int kind)
{
	struct terminal *term = nf_ses->term;
	nf_close_win(&nf_win_pop);
	nf_pop_build(kind);
	if (nfp.sel < 0 || nfp.sel >= nfp.n || !nfp.en[nfp.sel]) {
		nfp.sel = 0;
		while (nfp.sel < nfp.n - 1 && !nfp.en[nfp.sel]) nfp.sel++;
	}
	nf_win_pop = nf_add(term, nf_pop_func);
}

/* ------------------------------------------------------------------ */
/* small shared pieces of the full screen pages                        */

static void nf_hint(struct graphics_device *dev, int x, int cy, const char *const *g, const char *label)
{
	int slot = g == nf_g_cross ? NI_B_CROSS : g == nf_g_circle ? NI_B_CIRCLE :
		   g == nf_g_sq ? NI_B_SQUARE : g == nf_g_tri ? NI_B_TRIANGLE : -1;
	int w = slot >= 0 ? nf_icon_w(slot) : 0;
	if (w && nf_icon_draw(dev, slot, x, cy - psp_nf_icons_get(slot)->h / 2, C_DARK)) {
		nf_text_row(dev, ST_DARK, x + w + 4, cy - 8, 16, x + 120, S(label));
		return;
	}
	nf_draw_glyph(dev, g, 9, 9, x, cy - 4, 1, nf_dc[C_WHITE], nf_dc[C_WHITE]);
	nf_text_row(dev, ST_DARK, x + 13, cy - 8, 16, x + 120, S(label));
}

static void nf_dark_frame(struct terminal *term, const char *caption)
{
	struct graphics_device *dev = term->dev;
	int W = term->x, H = term->y, tw;
	nf_top_draw(term, NULL);
	nf_bar_bg(dev, 0, NF_TITLE_H + NF_ADDR_H, W, H - NF_ICON_H, C_DARK);
	nf_bar_bg(dev, 0, H - NF_ICON_H, W, H, C_DARK);
	drv->draw_hline(dev, 0, H - NF_ICON_H, W, nf_dc[C_BAR_LO]);
	tw = nf_tw(ST_DARK_DIM, S(caption));
	nf_text_row(dev, ST_DARK_DIM, (W - tw) / 2, H - NF_ICON_H - 20, 16, W, S(caption));
}

/* ------------------------------------------------------------------ */
/* bookmark / history list                                             */

#define NF_LROW_Y0	50
#define NF_LROW_H	22

static int nf_list_rows(struct terminal *term)
{
	return (term->y - NF_ICON_H - 22 - NF_LROW_Y0) / NF_LROW_H;
}

static void nf_list_free(void)
{
	int i;
	if (nfl.own && nfl.txt) for (i = 0; i < nfl.n; i++) if (nfl.txt[i]) mem_free(nfl.txt[i]);
	if (nfl.own && nfl.url) for (i = 0; i < nfl.n; i++) if (nfl.url[i]) mem_free(nfl.url[i]);
	if (nfl.txt) mem_free(nfl.txt);
	if (nfl.url) mem_free(nfl.url);
	if (nfl.depth) mem_free(nfl.depth);
	if (nfl.skip) mem_free(nfl.skip);
	nfl.txt = nfl.url = NULL;
	nfl.depth = NULL;
	nfl.skip = NULL;
	nfl.n = 0;
}

static void nf_list_build(int kind)
{
	struct session *ses = nf_ses;
	int n = 0, i = 0;
	nf_list_free();
	nfl.kind = kind;
	nfl.own = (kind == K_HIST);
	if (kind == K_BM) {
		struct nf_bm *b;
		for (b = (struct nf_bm *)bookmarks.next; (void *)b != (void *)&bookmarks; b = b->next) n++;
		nfl.txt = mem_alloc((n + 1) * sizeof(unsigned char *));
		nfl.url = mem_alloc((n + 1) * sizeof(unsigned char *));
		nfl.depth = mem_alloc((n + 1) * sizeof(int));
		nfl.skip = mem_alloc(n + 1);
		for (b = (struct nf_bm *)bookmarks.next; (void *)b != (void *)&bookmarks && i < n; b = b->next, i++) {
			nfl.txt[i] = b->title ? b->title : S("");
			nfl.url[i] = b->url;
			nfl.depth[i] = b->depth;
			nfl.skip[i] = b->type != 0 || !b->url || !*b->url;
		}
	} else {
		struct location *loc;
		foreach(loc, ses->history) n++;
		nfl.txt = mem_alloc((n + 1) * sizeof(unsigned char *));
		nfl.url = mem_alloc((n + 1) * sizeof(unsigned char *));
		nfl.depth = mem_alloc((n + 1) * sizeof(int));
		nfl.skip = mem_alloc(n + 1);
		foreach(loc, ses->history) {
			unsigned char *c, *p;
			if (i >= n) break;
			c = stracpy(loc->url ? loc->url : S(""));
			if (c && (p = strchr(c, POST_CHAR))) *p = 0;
			nfl.txt[i] = c;
			nfl.url[i] = c ? stracpy(c) : NULL;
			nfl.depth[i] = 0;
			nfl.skip[i] = 0;
			i++;
		}
		n = i;
	}
	nfl.n = n;
	nfl.top = 0;
	nfl.sel = 0;
	while (nfl.sel < nfl.n && nfl.skip[nfl.sel]) nfl.sel++;
	if (nfl.sel >= nfl.n) nfl.sel = 0;
}

static void nf_lst_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	int W = term->x, H = term->y, rows = nf_list_rows(term), i, cy;
	(void)data;
	if (!nf_st[ST_DARK]) return;
	nf_colors_ready();
	nf_dark_frame(term, nfl.kind == K_BM ? "Bookmarks" : "History");
	if (nfl.n == 0) {
		nf_text_row(dev, ST_DARK_DIM, 54, NF_LROW_Y0, NF_LROW_H, W - 20,
			S(nfl.kind == K_BM ? "No bookmarks" : "No history"));
	}
	for (i = 0; i < rows; i++) {
		int idx = nfl.top + i, ry = NF_LROW_Y0 + i * NF_LROW_H, x = 54 + nfl.depth[idx < nfl.n ? idx : 0] * 12;
		int sel;
		if (idx >= nfl.n) break;
		sel = idx == nfl.sel;
		if (sel) nf_round_rect(dev, 46, ry, W - 22, ry + NF_LROW_H - 2, nf_dc[C_WHITE]);
		nf_text_row(dev, sel ? ST_DARK_SEL : (nfl.skip[idx] ? ST_DARK_DIM : ST_DARK), x, ry, NF_LROW_H - 2, W - 26, nfl.txt[idx]);
	}
	/* scroll bar on the left with a down arrow, as on the PSP */
	if (nfl.n > rows) {
		int ty1 = NF_LROW_Y0, ty2 = NF_LROW_Y0 + rows * NF_LROW_H - 14;
		int th = (ty2 - ty1) * rows / nfl.n, tp;
		if (th < 8) th = 8;
		tp = ty1 + (ty2 - ty1 - th) * nfl.top / (nfl.n - rows);
		drv->fill_area(dev, 22, tp, 27, tp + th, nf_dc[C_WHITE]);
		drv->fill_area(dev, 20, ty2 + 3, 29, ty2 + 4, nf_dc[C_WHITE]);
		drv->fill_area(dev, 21, ty2 + 5, 28, ty2 + 6, nf_dc[C_WHITE]);
		drv->fill_area(dev, 23, ty2 + 7, 26, ty2 + 8, nf_dc[C_WHITE]);
	}
	cy = H - NF_ICON_H / 2;
	nf_hint(dev, 160, cy, nf_g_cross, "Enter");
	nf_hint(dev, 262, cy, nf_g_circle, "Back");
	nf_hint(dev, 400, cy, nf_g_tri, "Options");
}

static void nf_lst_func(struct window *win, struct event *ev, int fwd)
{
	int rows = nf_list_rows(win->term);
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, 0, 0, win->term->x, win->term->y);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_lst_draw, NULL);
			break;
		case EV_KBD:
			switch (ev->x) {
				case KBD_UP: {
					int i = nfl.sel - 1;
					while (i >= 0 && nfl.skip[i]) i--;
					if (i >= 0) nfl.sel = i;
					break;
				}
				case KBD_DOWN: {
					int i = nfl.sel + 1;
					while (i < nfl.n && nfl.skip[i]) i++;
					if (i < nfl.n) nfl.sel = i;
					break;
				}
				case KBD_ENTER:
					if (nfl.n > 0 && !nfl.skip[nfl.sel] && nfl.url[nfl.sel]) {
						struct session *ses = nf_ses;
						unsigned char *u = stracpy(nfl.url[nfl.sel]);
						nf_close_all();
						if (u) { goto_url(ses, u); mem_free(u); }
					}
					return;
				case KBD_ESC:
					nf_close_win(&nf_win_lst);
					return;
				case PSP_NF_KEY_TOOLBOX:
					nf_pop_open(nfl.kind == K_BM ? K_BMOPT : K_HISTOPT);
					return;
				default:
					return;
			}
			if (nfl.sel < nfl.top) nfl.top = nfl.sel;
			if (nfl.sel >= nfl.top + rows) nfl.top = nfl.sel - rows + 1;
			draw_to_window(win, nf_lst_draw, NULL);
			break;
		case EV_ABORT:
			nf_list_free();
			break;
		default:
			break;
	}
}

static void nf_list_open(int kind)
{
	nf_list_build(kind);
	nf_win_lst = nf_add(nf_ses->term, nf_lst_func);
}

/* ------------------------------------------------------------------ */
/* message box                                                         */

static void nf_msg_show(int yesno, int act, const char *text)
{
	struct terminal *term = nf_ses->term;
	const char *p = text;
	int i, maxw = 0, tw;
	memset(&nfm, 0, sizeof nfm);
	nfm.yesno = yesno;
	nfm.act = act;
	while (*p && nfm.nl < 5) {
		const char *e = strchr(p, '\n');
		size_t len = e ? (size_t)(e - p) : strlen(p);
		if (len > sizeof nfm.line[0] - 1) len = sizeof nfm.line[0] - 1;
		memcpy(nfm.line[nfm.nl], p, len);
		nfm.line[nfm.nl][len] = 0;
		nfm.nl++;
		if (!e) break;
		p = e + 1;
	}
	for (i = 0; i < nfm.nl; i++) {
		tw = nf_tw(ST_MSG, nfm.line[i]);
		if (tw > maxw) maxw = tw;
	}
	nfm.w = maxw + 40;
	if (nfm.w < 240) nfm.w = 240;
	if (nfm.w > term->x - 20) nfm.w = term->x - 20;
	nfm.h = 28 + nfm.nl * 17 + 44;
	nfm.x = (term->x - nfm.w) / 2;
	nfm.y = (term->y - nfm.h) / 2;
	nf_close_win(&nf_win_msg);
	nf_win_msg = nf_add(term, nf_msg_func);
}

static void nf_msg_button(struct graphics_device *dev, int x, int y, int w, int sel, const char *t)
{
	int tw = nf_tw(sel ? ST_MSG_SEL : ST_MSG, S(t));
	if (sel) nf_round_rect(dev, x, y, x + w, y + 20, nf_dc[C_WHITE]);
	else {
		nf_round_rect(dev, x, y, x + w, y + 20, nf_dc[C_BAR_HI]);
		nf_round_rect(dev, x + 1, y + 1, x + w - 1, y + 19, nf_dc[C_MSG]);
	}
	nf_text_row(dev, sel ? ST_MSG_SEL : ST_MSG, x + (w - tw) / 2, y, 20, x + w, S(t));
}

static void nf_msg_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	int i, by = nfm.y + nfm.h - 32;
	(void)data;
	if (!nf_st[ST_MSG]) return;
	nf_colors_ready();
	nf_round_rect(dev, nfm.x, nfm.y, nfm.x + nfm.w, nfm.y + nfm.h, nf_dc[C_BAR_HI]);
	nf_round_rect(dev, nfm.x + 2, nfm.y + 2, nfm.x + nfm.w - 2, nfm.y + nfm.h - 2, nf_dc[C_MSG]);
	for (i = 0; i < nfm.nl; i++)
		nf_text_row(dev, ST_MSG, nfm.x + 18, nfm.y + 14 + i * 17, 17, nfm.x + nfm.w - 14, nfm.line[i]);
	if (nfm.yesno) {
		nf_msg_button(dev, nfm.x + nfm.w / 2 - 90, by, 80, nfm.sel == 0, "Yes");
		nf_msg_button(dev, nfm.x + nfm.w / 2 + 10, by, 80, nfm.sel == 1, "No");
	} else {
		nf_msg_button(dev, nfm.x + nfm.w / 2 - 40, by, 80, 1, "OK");
	}
}

static void nf_msg_func(struct window *win, struct event *ev, int fwd)
{
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, nfm.x, nfm.y, nfm.x + nfm.w, nfm.y + nfm.h);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_msg_draw, NULL);
			break;
		case EV_KBD:
			switch (ev->x) {
				case KBD_LEFT: nfm.sel = 0; break;
				case KBD_RIGHT: if (nfm.yesno) nfm.sel = 1; break;
				case KBD_ENTER: {
					int yes = nfm.yesno && nfm.sel == 0, act = nfm.act;
					nf_close_win(&nf_win_msg);
					if (yes) nf_do(act);
					return;
				}
				case KBD_ESC:
				case PSP_NF_KEY_TOOLBOX:
					nf_close_win(&nf_win_msg);
					return;
				default:
					return;
			}
			draw_to_window(win, nf_msg_draw, NULL);
			break;
		default:
			break;
	}
}

/* ------------------------------------------------------------------ */
/* help page                                                           */

static void nf_help_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	int W = term->x, H = term->y, y, i;
	long ink, white;
	(void)data;
	if (!nf_st[ST_HELP]) return;
	nf_colors_ready();
	ink = nf_dc[C_INK];
	white = nf_dc[C_WHITE];
	nf_bar_bg(dev, 0, 0, W, 26, C_BAR);
	nf_bar_bg(dev, 0, 26, W, H, C_HELP);
	nf_draw_glyph(dev, nf_g_help, 12, 12, 10, 7, 1, white, white);
	nf_text_row(dev, ST_HELPT, 28, 0, 26, W - 130, S("Internet Browser Help"));
	/* pad drawing */
	nf_round_rect(dev, 24, 32, 62, 40, ink);			/* L */
	nf_round_rect(dev, 150, 32, 188, 40, ink);			/* R */
	drv->fill_area(dev, 62, 35, 250, 36, ink);
	drv->fill_area(dev, 188, 35, 250, 36, ink);
	nf_text_row(dev, ST_HELP, 258, 28, 14, W, S("L : Back"));
	/* R shares the label column, one row lower */
	drv->fill_area(dev, 188, 51, 250, 52, ink);
	nf_text_row(dev, ST_HELP, 258, 44, 14, W, S("R : Forward"));
	/* d-pad */
	drv->fill_area(dev, 50, 62, 66, 78, ink);
	drv->fill_area(dev, 34, 78, 50, 94, ink);
	drv->fill_area(dev, 66, 78, 82, 94, ink);
	drv->fill_area(dev, 50, 94, 66, 110, ink);
	drv->fill_area(dev, 50, 78, 66, 94, ink);
	/* face buttons */
	nf_disc(dev, 160, 68, 8, ink); nf_draw_glyph(dev, nf_g_tri, 9, 9, 156, 64, 1, white, white);
	nf_disc(dev, 140, 86, 8, ink); nf_draw_glyph(dev, nf_g_sq, 9, 9, 136, 82, 1, white, white);
	nf_disc(dev, 180, 86, 8, ink); nf_draw_glyph(dev, nf_g_circle, 9, 9, 176, 82, 1, white, white);
	nf_disc(dev, 160, 104, 8, ink); nf_draw_glyph(dev, nf_g_cross, 9, 9, 156, 100, 1, white, white);
	drv->fill_area(dev, 170, 68, 250, 69, ink);
	drv->fill_area(dev, 190, 86, 250, 87, ink);
	drv->fill_area(dev, 170, 104, 250, 105, ink);
	nf_text_row(dev, ST_HELP, 258, 61, 14, W, S("Display Menu"));
	nf_text_row(dev, ST_HELP, 258, 79, 14, W, S("Stop loading / Back in menus"));
	nf_text_row(dev, ST_HELP, 258, 97, 14, W, S("Click / Open Links"));
	/* combos */
	y = 122;
	{
		static const char *const lines[] = {
			"Square + Analog Stick :  Scroll",
			"Square + D-pad :  Scroll Page",
			"Select :  Address Entry",
			"Start :  On-Screen Keyboard",
			"R + Cross :  Link Menu",
			"L + Analog Stick :  Pan Zoomed View",
			"L + Cross :  Zoom In / Out",
			"L / R :  Back / Forward",
			"Circle :  Stop / Cancel / Back"
		};
		for (i = 0; i < 9; i++) {
			nf_text_row(dev, ST_HELP, 40, y + i * 14, 14, W - 20, S(lines[i]));
		}
	}
	nf_draw_glyph(dev, nf_g_circle, 9, 9, W / 2 - 22, H - 18, 1, ink, ink);
	nf_text_row(dev, ST_HELP, W / 2 - 8, H - 22, 16, W, S("Back"));
}

static void nf_help_func(struct window *win, struct event *ev, int fwd)
{
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, 0, 0, win->term->x, win->term->y);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_help_draw, NULL);
			break;
		case EV_KBD:
			if (ev->x == KBD_ESC || ev->x == KBD_ENTER || ev->x == PSP_NF_KEY_TOOLBOX)
				nf_close_win(&nf_win_help);
			break;
		default:
			break;
	}
}

/* ------------------------------------------------------------------ */
/* settings                                                            */

enum { NS_IMAGES, NS_TABLES, NS_FRAMES, NS_JS, NS_COOKIES, NS_LOGGING, NS_N };

static const char *nfs_name(int i)
{
	switch (i) {
		case NS_IMAGES: return "Display Images";
		case NS_TABLES: return "Tables";
		case NS_FRAMES: return "Frames";
		case NS_JS: return "JavaScript";
		case NS_COOKIES: return "Cookies";
		case NS_LOGGING: return "Logging";
	}
	return "";
}

static const char *nfs_value(struct session *ses, int i)
{
	switch (i) {
		case NS_IMAGES: return ses->ds.display_images ? "On" : "Off";
		case NS_TABLES: return ses->ds.tables ? "On" : "Off";
		case NS_FRAMES: return ses->ds.frames ? "On" : "Off";
		case NS_JS:
#ifdef JS
			return js_enable ? "On" : "Off";
#else
			return "Unavailable";
#endif
		case NS_COOKIES: return accept_cookies == 2 ? "Accept All" : accept_cookies == 1 ? "Ask" : "Reject";
		case NS_LOGGING: return psp_logging ? "On" : "Off";
	}
	return "";
}

static void nfs_change(struct session *ses, int i)
{
	switch (i) {
		case NS_IMAGES: ses->ds.display_images = !ses->ds.display_images; break;
		case NS_TABLES: ses->ds.tables = !ses->ds.tables; break;
		case NS_FRAMES: ses->ds.frames = !ses->ds.frames; break;
		case NS_JS:
#ifdef JS
			js_enable = !js_enable;
#endif
			break;
		case NS_COOKIES: accept_cookies = accept_cookies == 2 ? 1 : accept_cookies == 1 ? 0 : 2; break;
		case NS_LOGGING: psp_logging = !psp_logging; psp_diag_apply_setting(); break;
	}
	memcpy(&dds, &ses->ds, sizeof(struct document_setup));
	write_html_config(ses->term);
	write_config(ses->term);
}

static void nf_set_draw(struct terminal *term, void *data)
{
	struct graphics_device *dev = term->dev;
	int W = term->x, H = term->y, i, cy;
	(void)data;
	if (!nf_st[ST_DARK]) return;
	nf_colors_ready();
	nf_dark_frame(term, "Settings");
	for (i = 0; i < NS_N; i++) {
		int ry = NF_LROW_Y0 + i * NF_LROW_H, sel = i == nfs_sel;
		const char *v = nfs_value(nf_ses, i);
		int vw = nf_tw(sel ? ST_DARK_SEL : ST_DARK, S(v));
		if (sel) nf_round_rect(dev, 46, ry, W - 22, ry + NF_LROW_H - 2, nf_dc[C_WHITE]);
		nf_text_row(dev, sel ? ST_DARK_SEL : ST_DARK, 54, ry, NF_LROW_H - 2, W / 2, S(nfs_name(i)));
		nf_text_row(dev, sel ? ST_DARK_SEL : ST_DARK, W - 36 - vw, ry, NF_LROW_H - 2, W - 26, S(v));
	}
	cy = H - NF_ICON_H / 2;
	nf_hint(dev, 160, cy, nf_g_cross, "Change");
	nf_hint(dev, 262, cy, nf_g_circle, "Back");
}

static void nf_set_func(struct window *win, struct event *ev, int fwd)
{
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, 0, 0, win->term->x, win->term->y);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_set_draw, NULL);
			break;
		case EV_KBD:
			switch (ev->x) {
				case KBD_UP: if (nfs_sel > 0) nfs_sel--; break;
				case KBD_DOWN: if (nfs_sel < NS_N - 1) nfs_sel++; break;
				case KBD_LEFT:
				case KBD_RIGHT:
				case KBD_ENTER: nfs_change(nf_ses, nfs_sel); break;
				case KBD_ESC:
				case PSP_NF_KEY_TOOLBOX:
					nf_close_win(&nf_win_set);
					return;
				default:
					return;
			}
			draw_to_window(win, nf_set_draw, NULL);
			break;
		default:
			break;
	}
}

/* ------------------------------------------------------------------ */
/* actions                                                             */

static void nf_apply_ds(struct session *ses)
{
	memcpy(&dds, &ses->ds, sizeof(struct document_setup));
	html_interpret_recursive(ses->screen);
	draw_formatted(ses);
	write_html_config(ses->term);
}

static void nf_do(int act)
{
	struct session *ses = nf_ses;
	struct terminal *term;
	unsigned char *u;
	char text[400];
	if (!ses) return;
	term = ses->term;
	if (act >= A_MODE_BASE) {
		nf_close_all();
		nf_set_fullscreen(ses, act - A_MODE_BASE);
		return;
	}
	if (act >= A_ENC_BASE) {
		int k = act - A_ENC_BASE;
		nf_close_all();
		if (k == 0) ses->ds.hard_assume = 0;
		else { ses->ds.hard_assume = 1; ses->ds.assume_cp = k - 1; }
		nf_apply_ds(ses);
		return;
	}
	if (act >= A_SIZE_BASE) {
		nf_close_all();
		ses->ds.font_size = nf_sizes[act - A_SIZE_BASE];
		nf_apply_ds(ses);
		return;
	}
	switch (act) {
		case A_ADDR: if (nf_win_bar) nf_edit_begin(EK_ADDR); break;
		case A_SAVE_PAGE: nf_close_all(); save_as(term, NULL, ses); break;
		case A_SAVE_FMT: nf_close_all(); menu_save_formatted(term, NULL, ses); break;
		case A_DOWNLOADS: nf_close_all(); downloads_menu(term, NULL, ses); break;
		case A_SAVE_LINK: nf_close_all(); send_download(term, NULL, ses); break;
		case A_SAVE_IMG: nf_close_all(); send_download_image(term, NULL, ses); break;
		case A_PAGEINFO: {
			unsigned char *t = nf_page_title(ses);
			u = nf_cur_url(ses);
			snprintf(text, sizeof text, "Title:  %s\nAddress:  %s\nSecurity:  %s",
				t ? (char *)t : "(none)", u ? (char *)u : "(none)",
				nf_is_https(u) ? "Encrypted connection (TLS)" : "Not encrypted");
			if (u) mem_free(u);
			nf_msg_show(0, 0, text);
			break;
		}
		case A_CERT:
			nf_msg_show(0, 0, "This page was loaded over an encrypted (TLS) connection.\nThe server certificate was verified against the\nbuilt-in root certificate bundle.");
			break;
		case A_CLOSEBR: nf_msg_show(1, A_CLOSEBR_Y, "Close Internet Browser?"); break;
		case A_CLOSEBR_Y: nf_close_all(); really_exit_prog(ses); break;
		case A_TEXTSIZE: nf_pop_open(K_TEXTSIZE); break;
		case A_ENCODING: nf_pop_open(K_ENCODING); break;
		case A_DISPMODE: nf_pop_open(K_DISPMODE); break;
		case A_SETTINGS:
			nfs_sel = 0;
			nf_win_set = nf_add(term, nf_set_func);
			break;
		case A_DEL_COOKIES: nf_msg_show(1, A_DEL_COOKIES_Y, "Delete all cookies?"); break;
		case A_DEL_COOKIES_Y: cleanup_cookies(); init_cookies(); nf_msg_show(0, 0, "Cookies deleted."); break;
		case A_DEL_CACHE: nf_msg_show(1, A_DEL_CACHE_Y, "Delete the cache?"); break;
		case A_DEL_CACHE_Y: flush_caches(term, NULL, NULL); nf_msg_show(0, 0, "Cache deleted."); break;
		case A_DEL_AUTH: nf_msg_show(1, A_DEL_AUTH_Y, "Delete authentication information?"); break;
		case A_DEL_AUTH_Y: cleanup_auth(); nf_msg_show(0, 0, "Authentication information deleted."); break;
		case A_DEL_INPUT: nf_msg_show(1, A_DEL_INPUT_Y, "Delete input history?"); break;
		case A_DEL_INPUT_Y:
			while (!list_empty(goto_url_history.items)) {
				struct history_item *h = (struct history_item *)goto_url_history.items.next;
				del_from_list(h);
				mem_free(h);
			}
			goto_url_history.n = 0;
			nf_msg_show(0, 0, "Input history deleted.");
			break;
		case A_CONNSTAT:
			u = nf_cur_url(ses);
			snprintf(text, sizeof text, "Status:  %s\nAddress:  %s",
				ses->st ? (char *)ses->st : "Connecting", u ? (char *)u : "");
			if (u) mem_free(u);
			nf_msg_show(0, 0, text);
			break;
		case A_SEARCHWEB: if (nf_win_bar) nf_edit_begin(EK_SEARCH); break;
		case A_FIND: if (nf_win_bar) nf_edit_begin(EK_FIND); break;
		case A_FINDNEXT: {
			struct f_data_c *fd = current_frame(ses);
			nf_close_all();
			if (fd) find_next(ses, fd, 1);
			break;
		}
		case A_BM_ADD:
		case A_HIST_BM: {
			unsigned char *url = NULL, *title = NULL;
			if (act == A_HIST_BM && nfl.n > 0 && nfl.url[nfl.sel]) {
				url = stracpy(nfl.url[nfl.sel]);
				title = url;
			} else {
				url = nf_cur_url(ses);
				title = nf_page_title(ses);
				if (!title) title = url;
			}
			if (url && title) add_bookmark(title, url, 0);
			if (url) mem_free(url);
			if (nf_win_lst && nfl.kind == K_BM) {
				nf_list_build(K_BM);
				draw_to_window(nf_win_lst, nf_lst_draw, NULL);
			}
			break;
		}
		case A_BM_DEL:
			if (nfl.n > 0 && !nfl.skip[nfl.sel]) {
				struct nf_bm *b;
				int i = 0;
				for (b = (struct nf_bm *)bookmarks.next; (void *)b != (void *)&bookmarks; b = b->next, i++) {
					if (i == nfl.sel) {
						del_from_list(b);
						if (b->title) mem_free(b->title);
						if (b->url) mem_free(b->url);
						mem_free(b);
						break;
					}
				}
				save_bookmarks();
				nf_list_build(K_BM);
				if (nf_win_lst) draw_to_window(nf_win_lst, nf_lst_draw, NULL);
			}
			break;
	}
}

/* ------------------------------------------------------------------ */
/* keys sent by the PSP input code to the page                         */

int psp_nf_handle_key(struct session *ses, struct event *ev)
{
	if (ev->ev != EV_KBD) return 0;
	switch (ev->x) {
		case PSP_NF_KEY_TOOLBOX:
			psp_nf_toolbox_open(ses);
			return 1;
		case PSP_NF_KEY_BACK:
			if (nf_is_loading(ses)) { abort_all_connections(); ses_abort_1st_state_loading(ses); }
			else if (nf_can_back(ses)) go_back(ses);
			return 1;
		case PSP_NF_KEY_FORWARD:
			nf_forward(ses);
			return 1;
		case PSP_NF_KEY_ADDRESS:	/* Select: address entry */
			nf_ses = ses;
			nf_forget();
			if (!nf_win_bar) psp_nf_toolbox_open(ses);
			if (nf_win_bar) nf_edit_begin(EK_ADDR);
			return 1;
		case KBD_ESC:		/* Circle on the page: stop loading (never open the classic Links menu) */
			if (nf_is_loading(ses)) { abort_all_connections(); ses_abort_1st_state_loading(ses); }
			return 1;
		case KBD_F10:
		case PSP_NF_KEY_FULLSCREEN:
			return 1;
	}
	return 0;
}

int psp_nf_page_has_focus(void)
{
	struct session *ses;
	if (!F || list_empty(sessions)) return 1;
	ses = (struct session *)sessions.next;
	if (!ses->term || !ses->win) return 1;
	return (struct window *)ses->term->windows.next == ses->win;
}

#endif /* PSP && G */
