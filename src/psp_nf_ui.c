/*
 * psp_nf_ui.c - NetFront-style browser chrome for the Links PSP port.
 *
 * Layout (480x272):
 *   title bar   : globe, page title, SSL lock, busy icon
 *   page area   : the Links document view
 *   status bar  : link / status text, progress bar, free memory
 * Triangle opens the tool box (address bar + 12 icons with a caption under
 * the focused icon).  Square hides/shows the bars (full screen).
 */

#include "links.h"
#include "psp_nf_ui.h"

#if defined(PSP) && defined(G)

#include <stdio.h>
#include <string.h>
#include "psp_memory.h"

#define S(x) ((unsigned char *)(x))

#ifndef HOMEPAGE_URL
#define HOMEPAGE_URL "https://lite.duckduckgo.com/lite/"
#endif

/* ------------------------------------------------------------------ */
/* geometry                                                            */

#define NF_TOP_H	22
#define NF_BOT_H	14
#define NF_ADDR_H	22		/* address row of the tool box */
#define NF_TB_H		70		/* whole tool box              */
#define NF_CELL_W	38
#define NF_ICON_PX	24
#define NF_FONT		12
#define NF_FONT_SMALL	11

static int nf_fullscreen = 0;
static int nf_phase = 0;

int psp_nf_top_h(void) { return nf_fullscreen ? 0 : NF_TOP_H; }
int psp_nf_bottom_h(void) { return nf_fullscreen ? 0 : NF_BOT_H; }

/* ------------------------------------------------------------------ */
/* palette                                                             */

enum {
	C_BAR, C_BAR_HI, C_BAR_LO, C_PANEL, C_PANEL_HI, C_TEXT, C_DIM,
	C_FIELD, C_FOCUS, C_FOCUS_HI, C_ACCENT, C_TRACK, C_FILL, C_LOCK,
	C_SPIN0, C_SPIN1, C_SPIN2, C_SPIN3, C_N
};

static const int nf_rgb[C_N] = {
	0x28324a, 0x46526e, 0x111826, 0x1b2336, 0x3a4967, 0xffffff, 0x8f9bb4,
	0xf3f6fb, 0x2f78e8, 0x8fc0ff, 0x8fc0ff, 0x0d121c, 0x3fa0ff, 0xf2c34b,
	0xffffff, 0xc2d4f0, 0x7d90b4, 0x4a5873
};
static long nf_dc[C_N];
static int nf_colors_done = 0;

static struct style *nf_st_title, *nf_st_status, *nf_st_desc, *nf_st_field, *nf_st_label;

#define NF_MENU_FG	0xf2f6ff
#define NF_MENU_BG	0x1b2336
#define NF_MENU_SEL	0x2f78e8
#define NF_SCR_AREA	0x2a3550
#define NF_SCR_BAR	0x8fb4e8
#define NF_SCR_FRAME	0x0d121c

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

void psp_nf_init(void)
{
	nf_colors_done = 0;
	nf_st_title = g_get_style(0xffffff, nf_rgb[C_BAR], NF_FONT, G_BFU_DEFAULT_FONT, 0);
	nf_st_status = g_get_style(0xdfe6f5, nf_rgb[C_BAR], NF_FONT_SMALL, G_BFU_DEFAULT_FONT, 0);
	nf_st_desc = g_get_style(0xffffff, nf_rgb[C_PANEL], NF_FONT, G_BFU_DEFAULT_FONT, 0);
	nf_st_label = g_get_style(0x8f9bb4, nf_rgb[C_BAR], NF_FONT, G_BFU_DEFAULT_FONT, 0);
	nf_st_field = g_get_style(0x141c2c, nf_rgb[C_FIELD], NF_FONT, G_BFU_DEFAULT_FONT, 0);
}

void psp_nf_shutdown(void)
{
	if (nf_st_title) g_free_style(nf_st_title), nf_st_title = NULL;
	if (nf_st_status) g_free_style(nf_st_status), nf_st_status = NULL;
	if (nf_st_desc) g_free_style(nf_st_desc), nf_st_desc = NULL;
	if (nf_st_label) g_free_style(nf_st_label), nf_st_label = NULL;
	if (nf_st_field) g_free_style(nf_st_field), nf_st_field = NULL;
	nf_colors_done = 0;
}

/* ------------------------------------------------------------------ */
/* glyphs: '#' primary colour, 'o' accent colour                       */

static const char *const nf_g_file[12] = {
	".########...", ".#......##..", ".#......#.#.", ".#......####",
	".#.........#", ".#.oooooo..#", ".#.........#", ".#.oooooo..#",
	".#.........#", ".#.oooo....#", ".#.........#", ".###########"
};
static const char *const nf_g_back[12] = {
	"............", ".....#......", "....##......", "...###......",
	"..##########", ".###########", ".###########", "..##########",
	"...###......", "....##......", ".....#......", "............"
};
static const char *const nf_g_fwd[12] = {
	"............", "......#.....", "......##....", "......###...",
	"##########..", "###########.", "###########.", "##########..",
	"......###...", "......##....", "......#.....", "............"
};
static const char *const nf_g_stop[12] = {
	"............", ".##......##.", ".###....###.", "..###..###..",
	"...######...", "....####....", "....####....", "...######...",
	"..###..###..", ".###....###.", ".##......##.", "............"
};
static const char *const nf_g_reload[12] = {
	"....#####...", "..###...##..", ".##......#..", ".#.....#####",
	"##......###.", "#........#..", "#...........", "##.........#",
	".##.......##", "..###...###.", "....#####...", "............"
};
static const char *const nf_g_home[12] = {
	".....##.....", "....####....", "...######...", "..########..",
	".##########.", "############", "..##....##..", "..##....##..",
	"..##.oo.##..", "..##.oo.##..", "..##.oo.##..", "..########.."
};
static const char *const nf_g_fav[12] = {
	".....##.....", ".....##.....", "....####....", "############",
	".##########.", "..########..", "...######...", "...######...",
	"..###..###..", "..##....##..", ".#........#.", "............"
};
static const char *const nf_g_hist[12] = {
	"....####....", "..##....##..", ".#...o....#.", ".#...o....#.",
	"#....o.....#", "#....o.....#", "#....ooooo.#", "#..........#",
	".#........#.", ".#........#.", "..##....##..", "....####...."
};
static const char *const nf_g_search[12] = {
	"..#####.....", ".##...##....", "##.....##...", "#.......#...",
	"#.......#...", "##.....##...", ".##...###...", "..#####.##..",
	"........###.", ".........###", "..........##", "............"
};
static const char *const nf_g_screen[12] = {
	"............", ".##########.", ".#........#.", ".#.oooooo.#.",
	".#.o....o.#.", ".#.o....o.#.", ".#.oooooo.#.", ".#........#.",
	".##########.", ".....##.....", "...######...", "............"
};
static const char *const nf_g_set[12] = {
	".....##.....", "..#.####.#..", "..########..", "..###..###..",
	".###....###.", "####....####", "####....####", ".###....###.",
	"..###..###..", "..########..", "..#.####.#..", ".....##....."
};
static const char *const nf_g_help[12] = {
	"...######...", "..########..", ".###....###.", ".##......##.",
	"........###.", ".......###..", "......###...", "......##....",
	"............", "......##....", "......##....", "............"
};
static const char *const nf_g_globe[12] = {
	"...######...", "..#..##..#..", ".#...##...#.", ".#...##...#.",
	"############", "#....##....#", "#....##....#", "############",
	".#...##...#.", ".#...##...#.", "..#..##..#..", "...######..."
};
static const char *const nf_g_lock[10] = {
	"..####..", ".#....#.", ".#....#.", "########", "########",
	"###..###", "###..###", "###..###", "########", "########"
};

enum { NF_FILE, NF_BACK, NF_FWD, NF_STOP, NF_RELOAD, NF_HOME, NF_FAV,
       NF_HIST, NF_SEARCH, NF_SCREEN, NF_SET, NF_HELP, NF_N };

static const char *const nf_label[NF_N] = {
	"File", "Back", "Forward", "Stop", "Reload", "Home Page",
	"Bookmarks", "History", "Search", "Screen", "Settings", "Help"
};
static const char *const *const nf_glyph[NF_N] = {
	nf_g_file, nf_g_back, nf_g_fwd, nf_g_stop, nf_g_reload, nf_g_home,
	nf_g_fav, nf_g_hist, nf_g_search, nf_g_screen, nf_g_set, nf_g_help
};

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
	if (!s || !*s || maxx <= x) return 0;
	restrict_clip_area(dev, &r, x, y, maxx, y + st->height);
	g_print_text(drv, dev, x, y, st, s, &w);
	drv->set_clip_area(dev, &r);
	return w;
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

/* allocated copy of the address shown in the address bar, or NULL */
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
/* title bar and status bar                                            */

void psp_nf_draw_top_bar(struct terminal *term, struct session *ses)
{
	struct graphics_device *dev = term->dev;
	int h = psp_nf_top_h();
	int W = term->x;
	int right, loading;
	unsigned char *url, *title = NULL;
	struct f_data_c *fd;
	if (!h || !nf_st_title) return;
	nf_colors_ready();
	loading = nf_is_loading(ses);
	url = nf_cur_url(ses);
	drv->fill_area(dev, 0, 0, W, h - 1, nf_dc[C_BAR]);
	drv->draw_hline(dev, 0, 0, W, nf_dc[C_BAR_HI]);
	drv->draw_hline(dev, 0, h - 1, W, nf_dc[C_BAR_LO]);
	nf_draw_glyph(dev, nf_g_globe, 12, 12, 5, (h - 12) / 2, 1, nf_dc[C_ACCENT], nf_dc[C_ACCENT]);
	right = W - 6;
	if (loading) {
		nf_spinner(dev, W - 13, h / 2, nf_phase);
		right = W - 26;
	}
	if (nf_is_https(url)) {
		right -= 12;
		nf_draw_glyph(dev, nf_g_lock, 8, 10, right, (h - 10) / 2, 1, nf_dc[C_LOCK], nf_dc[C_LOCK]);
		right -= 4;
	}
	fd = ses->rq ? NULL : current_frame(ses);
	if (fd && fd->f_data && fd->f_data->title && fd->f_data->title[0]) title = fd->f_data->title;
	if (!title) title = url ? url : S("");
	nf_text(dev, nf_st_title, 22, (h - 1 - nf_st_title->height) / 2, right, title);
	if (url) mem_free(url);
}

void psp_nf_draw_bottom_bar(struct terminal *term, struct session *ses)
{
	struct graphics_device *dev = term->dev;
	int h = psp_nf_bottom_h();
	int W = term->x;
	int y, limit, loading, pct, ty;
	unsigned int mem = 0;
	unsigned char buf[32];
	if (!h || !nf_st_status) return;
	nf_colors_ready();
	y = term->y - h;
	loading = nf_is_loading(ses);
	drv->fill_area(dev, 0, y + 1, W, term->y, nf_dc[C_BAR]);
	drv->draw_hline(dev, 0, y, W, nf_dc[C_BAR_HI]);
	limit = W - 4;
	if (psp_memory_get_available(&mem) && mem) {
		int w;
		snprintf((char *)buf, sizeof buf, "%u.%u MB", mem >> 20, ((mem & 0xfffff) * 10) >> 20);
		w = g_text_width(nf_st_status, buf);
		ty = y + 1 + (h - 1 - nf_st_status->height) / 2;
		nf_text(dev, nf_st_status, limit - w, ty, limit, buf);
		limit -= w + 8;
	}
	if (loading) {
		int pw = 80, ph = 6, px = limit - pw, py = y + (h - ph) / 2 + 1;
		pct = nf_progress(ses);
		drv->fill_area(dev, px - 1, py - 1, px + pw + 1, py + ph + 1, nf_dc[C_BAR_HI]);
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
	ty = y + 1 + (h - 1 - nf_st_status->height) / 2;
	nf_text(dev, nf_st_status, 4, ty, limit, ses->st ? ses->st : S(""));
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

static void nf_toggle_fullscreen(struct session *ses)
{
	nf_fullscreen = !nf_fullscreen;
	nf_relayout(ses);
}

/* busy icon / progress animation */
static void nf_tick(void *data)
{
	struct session *ses;
	int busy = 0;
	(void)data;
	foreach(ses, sessions) {
		if (ses->term && ses->term->dev && ses->win && nf_is_loading(ses)) {
			busy = 1;
			nf_phase++;
			draw_to_window(ses->win, nf_draw_both, ses);
		}
	}
	install_timer(busy ? 120 : 400, nf_tick, NULL);
}

void psp_nf_timer_init(void)
{
	install_timer(400, nf_tick, NULL);
}

/* ------------------------------------------------------------------ */
/* actions and popup menus                                             */

extern void menu_doc_info(struct terminal *, void *, struct session *);
extern void history_menu(struct terminal *, void *, struct session *);
extern void menu_save_url_as(struct terminal *, void *, struct session *);
extern void downloads_menu(struct terminal *, void *, struct session *);
extern void menu_for_frame(struct terminal *, void (*)(struct session *, struct f_data_c *, int), struct session *);
extern void menu_about(struct terminal *, void *, struct session *);
extern void menu_keys(struct terminal *, void *, struct session *);
extern void flush_caches(struct terminal *, void *, void *);
extern void javascript_options(struct terminal *, void *, struct session *);
extern void video_options(struct terminal *, void *, struct session *);
extern void net_options(struct terminal *, void *, void *);
extern void cache_opt(struct terminal *, void *, void *);
extern void miscelaneous_options(struct terminal *, void *, struct session *);
extern void menu_html_options(struct terminal *, void *, struct session *);

extern void psp_toggle_zoom(void);
extern int ses_abort_1st_state_loading(struct session *);

static void nf_toolbox_func(struct window *win, struct event *ev, int fwd);

static void nf_close_toolboxes(struct terminal *term)
{
	struct window *w, *n;
	for (w = (struct window *)term->windows.next; (void *)w != (void *)&term->windows; w = n) {
		n = w->next;
		if (w->handler == nf_toolbox_func) delete_window(w);
	}
}

static void nf_do_goto(struct session *ses)
{
	unsigned char *u = nf_cur_url(ses);
	dialog_goto_url(ses, u ? (char *)u : (char *)"");
	if (u) mem_free(u);
}

static struct history nf_search_history = { 0, { &nf_search_history.items, &nf_search_history.items } };

static void nf_search_go(struct session *ses, unsigned char *text)
{
	static const char base[] = "https://lite.duckduckgo.com/lite/?q=";
	unsigned char *url, *p;
	size_t n;
	if (!text || !*text) return;
	n = sizeof base + strlen((char *)text) * 3 + 1;
	url = mem_alloc(n);
	strcpy((char *)url, base);
	p = url + strlen((char *)url);
	for (; *text; text++) {
		unsigned char c = *text;
		if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    c == '-' || c == '_' || c == '.' || c == '~') *p++ = c;
		else if (c == ' ') *p++ = '+';
		else { sprintf((char *)p, "%%%02X", c); p += 3; }
	}
	*p = 0;
	goto_url(ses, url);
	mem_free(url);
}

static void nf_do_search_web(struct session *ses)
{
	input_field(ses->term, NULL, S("Search"), S("Search the web"), ses, &nf_search_history,
		MAX_INPUT_URL_LEN, S(""), 0, 0, NULL,
		TEXT(T_OK), (void (*)(void *, unsigned char *)) nf_search_go,
		TEXT(T_CANCEL), NULL, NULL);
}

static void nf_do_help_controls(struct session *ses)
{
	msg_box(ses->term, NULL, S("Controls"), AL_LEFT,
		S("Analog stick: move pointer\n"
		  "D-pad: scroll page\n"
		  "Cross: click / select\n"
		  "Circle: stop loading, else back (cancel in menus)\n"
		  "Triangle: tool box\n"
		  "Square: full screen on/off\n"
		  "L / R: back / forward\n"
		  "Select: address bar\n"
		  "Start: on-screen keyboard\n"
		  "Square + stick: scroll page\n"
		  "L + stick: pan zoomed view\n"
		  "L + Cross: zoom\n"
		  "R + Up/Down: page up / down\n"
		  "R + Cross: link menu"),
		NULL, 1, TEXT(T_OK), NULL, B_ENTER | B_ESC);
}

#define NF_ACT(name, stmt) \
	static void name(struct terminal *term, void *d, struct session *ses) \
	{ (void)d; nf_close_toolboxes(term); stmt; }

NF_ACT(nf_a_goto, nf_do_goto(ses))
NF_ACT(nf_a_save, menu_save_url_as(term, NULL, ses))
NF_ACT(nf_a_info, menu_doc_info(term, NULL, ses))
NF_ACT(nf_a_downloads, downloads_menu(term, NULL, ses))
NF_ACT(nf_a_classic, activate_bfu_technology(ses, -1))
NF_ACT(nf_a_exit, exit_prog(term, (void *)0, ses))
NF_ACT(nf_a_find, menu_for_frame(term, search_dlg, ses))
NF_ACT(nf_a_findnext, menu_for_frame(term, find_next, ses))
NF_ACT(nf_a_searchweb, nf_do_search_web(ses))
NF_ACT(nf_a_fullscreen, nf_toggle_fullscreen(ses))
NF_ACT(nf_a_zoom, psp_toggle_zoom())
NF_ACT(nf_a_display, video_options(term, NULL, ses))
NF_ACT(nf_a_page, menu_html_options(term, NULL, ses))
#ifdef JS
NF_ACT(nf_a_js, javascript_options(term, NULL, ses))
#endif
NF_ACT(nf_a_net, net_options(term, NULL, NULL))
NF_ACT(nf_a_cache, cache_opt(term, NULL, NULL))
NF_ACT(nf_a_misc, miscelaneous_options(term, NULL, ses))
NF_ACT(nf_a_cookies, { cleanup_cookies(); init_cookies(); })
NF_ACT(nf_a_flush, flush_caches(term, NULL, NULL))
NF_ACT(nf_a_save_cfg, write_config(term))
NF_ACT(nf_a_controls, nf_do_help_controls(ses))
NF_ACT(nf_a_about, menu_about(term, NULL, ses))
NF_ACT(nf_a_keys, menu_keys(term, NULL, ses))

#define MI(t, r, f) { S(t), S(r), S(""), MENU_FUNC f, NULL, 0, 0 }
#define MBAR { S(""), S(""), M_BAR, NULL, NULL, 0, 0 }
#define MEND { NULL, NULL, 0, NULL, NULL, 0, 0 }

static struct menu_item nf_file_menu[] = {
	MI("Open Location...", "Select", nf_a_goto),
	MI("Save Page As...", "", nf_a_save),
	MI("Page Information", "", nf_a_info),
	MI("Downloads", "", nf_a_downloads),
	MBAR,
	MI("Links Menu (classic)", "", nf_a_classic),
	MI("Exit Browser", "", nf_a_exit),
	MEND
};

static struct menu_item nf_search_menu[] = {
	MI("Search the Web...", "", nf_a_searchweb),
	MI("Find on Page...", "", nf_a_find),
	MI("Find Next", "", nf_a_findnext),
	MEND
};

static struct menu_item nf_screen_menu[] = {
	MI("Full Screen", "Square", nf_a_fullscreen),
	MI("Zoom 2x", "L+Cross", nf_a_zoom),
	MI("Display Settings...", "", nf_a_display),
	MI("Page Options...", "", nf_a_page),
	MEND
};

static struct menu_item nf_settings_menu[] = {
	MI("Display and Fonts...", "", nf_a_display),
	MI("Page Options...", "", nf_a_page),
#ifdef JS
	MI("JavaScript...", "", nf_a_js),
#endif
	MI("Connection...", "", nf_a_net),
	MI("Cache...", "", nf_a_cache),
	MI("Interface...", "", nf_a_misc),
	MBAR,
	MI("Clear Cookies", "", nf_a_cookies),
	MI("Clear Cache", "", nf_a_flush),
	MBAR,
	MI("Save Settings", "", nf_a_save_cfg),
	MEND
};

static struct menu_item nf_help_menu[] = {
	MI("Controls", "", nf_a_controls),
	MI("Links Keys", "", nf_a_keys),
	MI("About", "", nf_a_about),
	MEND
};

/* ------------------------------------------------------------------ */
/* tool box window                                                     */

struct nf_toolbox {
	struct session *ses;
	int row;	/* 0 address bar, 1 icon row */
	int sel;
};

static int nf_item_enabled(struct session *ses, int i)
{
	switch (i) {
		case NF_BACK: return nf_can_back(ses);
		case NF_FWD: return nf_fwd_n > 0;
		case NF_STOP: return nf_is_loading(ses);
		default: return 1;
	}
}

static int nf_cell_x(struct terminal *term, int i)
{
	return (term->x - NF_N * NF_CELL_W) / 2 + i * NF_CELL_W;
}

static void nf_toolbox_draw(struct terminal *term, void *data)
{
	struct nf_toolbox *tb = data;
	struct graphics_device *dev = term->dev;
	struct session *ses = tb->ses;
	int W = term->x, i, fx1, fx2, w;
	unsigned char *url;
	nf_colors_ready();
	if (!nf_st_title) return;
	/* address row */
	drv->fill_area(dev, 0, 0, W, NF_ADDR_H, nf_dc[C_BAR]);
	drv->draw_hline(dev, 0, 0, W, nf_dc[C_BAR_HI]);
	nf_draw_glyph(dev, nf_g_globe, 12, 12, 5, (NF_ADDR_H - 12) / 2, 1, nf_dc[C_ACCENT], nf_dc[C_ACCENT]);
	w = nf_text(dev, nf_st_label, 22, (NF_ADDR_H - nf_st_label->height) / 2, 78, S("Address"));
	fx1 = 22 + w + 8;
	fx2 = W - 6;
	if (tb->row == 0) nf_round_rect(dev, fx1 - 2, 2, fx2 + 2, NF_ADDR_H - 2, nf_dc[C_FOCUS]);
	nf_round_rect(dev, fx1, 4, fx2, NF_ADDR_H - 4, nf_dc[C_FIELD]);
	url = nf_cur_url(ses);
	if (nf_is_https(url)) {
		fx2 -= 14;
		nf_draw_glyph(dev, nf_g_lock, 8, 10, fx2 + 3, (NF_ADDR_H - 10) / 2, 1, nf_dc[C_LOCK], nf_dc[C_LOCK]);
	}
	nf_text(dev, nf_st_field, fx1 + 4, (NF_ADDR_H - nf_st_field->height) / 2, fx2 - 2, url ? url : S(""));
	if (url) mem_free(url);
	/* icon panel */
	drv->fill_area(dev, 0, NF_ADDR_H, W, NF_TB_H - 1, nf_dc[C_PANEL]);
	drv->draw_hline(dev, 0, NF_ADDR_H, W, nf_dc[C_PANEL_HI]);
	drv->draw_hline(dev, 0, NF_TB_H - 1, W, nf_dc[C_BAR_LO]);
	for (i = 0; i < NF_N; i++) {
		int cx = nf_cell_x(term, i);
		int ix = cx + (NF_CELL_W - NF_ICON_PX) / 2, iy = NF_ADDR_H + 3;
		int en = nf_item_enabled(ses, i);
		int selected = (tb->row == 1 && tb->sel == i);
		long c1, c2;
		if (selected) {
			nf_round_rect(dev, cx, NF_ADDR_H + 1, cx + NF_CELL_W, NF_ADDR_H + 33, nf_dc[C_FOCUS_HI]);
			nf_round_rect(dev, cx + 1, NF_ADDR_H + 2, cx + NF_CELL_W - 1, NF_ADDR_H + 32, nf_dc[C_FOCUS]);
		}
		c1 = en ? nf_dc[C_TEXT] : nf_dc[C_DIM];
		c2 = en ? nf_dc[C_ACCENT] : nf_dc[C_DIM];
		nf_draw_glyph(dev, nf_glyph[i], 12, 12, ix, iy, NF_ICON_PX / 12, c1, c2);
	}
	/* caption of the focused icon */
	{
		int cap = (tb->row == 1) ? tb->sel : -1;
		if (cap >= 0) {
			unsigned char *t = S(nf_label[cap]);
			int tw = g_text_width(nf_st_desc, t);
			nf_text(dev, nf_st_desc, (W - tw) / 2, NF_ADDR_H + 34, W, t);
		}
	}
}

static void nf_open_popup(struct window *win, struct nf_toolbox *tb, int idx)
{
	struct terminal *term = win->term;
	struct session *ses = tb->ses;
	struct menu_item *m = NULL;
	switch (idx) {
		case NF_FILE: m = nf_file_menu; break;
		case NF_SEARCH: m = nf_search_menu; break;
		case NF_SCREEN: m = nf_screen_menu; break;
		case NF_SET: m = nf_settings_menu; break;
		case NF_HELP: m = nf_help_menu; break;
	}
	set_window_ptr(win, nf_cell_x(term, idx), NF_TB_H);
	do_menu(term, m, ses);
}

static void nf_activate(struct window *win, struct nf_toolbox *tb)
{
	struct terminal *term = win->term;
	struct session *ses = tb->ses;
	int idx = tb->sel;
	if (tb->row == 0) {
		delete_window(win);
		nf_do_goto(ses);
		return;
	}
	switch (idx) {
		case NF_FILE: case NF_SEARCH: case NF_SCREEN: case NF_SET: case NF_HELP:
			nf_open_popup(win, tb, idx);
			return;
	}
	if (!nf_item_enabled(ses, idx)) return;
	delete_window(win);
	switch (idx) {
		case NF_BACK: go_back(ses); break;
		case NF_FWD: nf_forward(ses); break;
		case NF_STOP: abort_all_connections(); ses_abort_1st_state_loading(ses); break;
		case NF_RELOAD: reload(ses, -1); break;
		case NF_HOME: goto_url(ses, S(HOMEPAGE_URL)); break;
		case NF_FAV: menu_bookmark_manager(term, NULL, ses); break;
		case NF_HIST: history_menu(term, NULL, ses); break;
	}
}

static void nf_toolbox_func(struct window *win, struct event *ev, int fwd)
{
	struct nf_toolbox *tb = win->data;
	switch (ev->ev) {
		case EV_INIT:
		case EV_RESIZE:
			set_window_pos(win, 0, 0, win->term->x, NF_TB_H);
			set_window_ptr(win, nf_cell_x(win->term, tb->sel), NF_TB_H);
			/* fall through */
		case EV_REDRAW:
			draw_to_window(win, nf_toolbox_draw, tb);
			break;
		case EV_MOUSE:
			if ((ev->b & BM_ACT) == B_DOWN && ev->y >= NF_TB_H) {
				delete_window_ev(win, ev);
				return;
			}
			if (ev->y < NF_TB_H && ((ev->b & BM_ACT) == B_DOWN || (ev->b & BM_ACT) == B_UP)) {
				int old_row = tb->row, old_sel = tb->sel;
				if (ev->y < NF_ADDR_H) tb->row = 0;
				else {
					int i = (ev->x - nf_cell_x(win->term, 0)) / NF_CELL_W;
					if (ev->x >= nf_cell_x(win->term, 0) && i >= 0 && i < NF_N) tb->row = 1, tb->sel = i;
				}
				if ((ev->b & BM_ACT) == B_UP) {
					nf_activate(win, tb);
					return;
				}
				if (old_row != tb->row || old_sel != tb->sel) {
					set_window_ptr(win, nf_cell_x(win->term, tb->sel), NF_TB_H);
					draw_to_window(win, nf_toolbox_draw, tb);
				}
			}
			break;
		case EV_KBD:
			if (ev->x == KBD_ESC || ev->x == PSP_NF_KEY_TOOLBOX) {
				delete_window(win);
				return;
			}
			if (ev->x == KBD_LEFT) {
				tb->row = 1;
				tb->sel = (tb->sel + NF_N - 1) % NF_N;
			} else if (ev->x == KBD_RIGHT) {
				tb->row = 1;
				tb->sel = (tb->sel + 1) % NF_N;
			} else if (ev->x == KBD_UP) {
				tb->row = 0;
			} else if (ev->x == KBD_DOWN) {
				tb->row = 1;
			} else if (ev->x == KBD_ENTER) {
				nf_activate(win, tb);
				return;
			} else {
				break;
			}
			set_window_ptr(win, nf_cell_x(win->term, tb->sel), NF_TB_H);
			draw_to_window(win, nf_toolbox_draw, tb);
			break;
		case EV_ABORT:
			break;
	}
}

void psp_nf_toolbox_open(struct session *ses)
{
	struct nf_toolbox *tb;
	struct window *w;
	if (!ses || !ses->term || !F) return;
	/* already open? close it (Triangle toggles) */
	for (w = (struct window *)ses->term->windows.next; (void *)w != (void *)&ses->term->windows; w = w->next)
		if (w->handler == nf_toolbox_func) { delete_window(w); return; }
	tb = mem_alloc(sizeof *tb);
	tb->ses = ses;
	tb->row = 1;
	tb->sel = nf_can_back(ses) ? NF_BACK : NF_HOME;
	add_window(ses->term, nf_toolbox_func, tb);
}

/* ------------------------------------------------------------------ */
/* keys sent by the PSP input code                                     */

int psp_nf_handle_key(struct session *ses, struct event *ev)
{
	if (ev->ev != EV_KBD) return 0;
	switch (ev->x) {
		case PSP_NF_KEY_TOOLBOX:
		case KBD_ESC:
			psp_nf_toolbox_open(ses);
			return 1;
		case PSP_NF_KEY_BACKSTOP:
			if (nf_is_loading(ses)) {
				abort_all_connections();
				ses_abort_1st_state_loading(ses);
			} else if (nf_can_back(ses)) {
				go_back(ses);
			}
			return 1;
		case PSP_NF_KEY_BACK:
			if (nf_can_back(ses)) go_back(ses);
			return 1;
		case PSP_NF_KEY_FORWARD:
			nf_forward(ses);
			return 1;
		case PSP_NF_KEY_ADDRESS:
			nf_do_goto(ses);
			return 1;
		case PSP_NF_KEY_FULLSCREEN:
			nf_toggle_fullscreen(ses);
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
